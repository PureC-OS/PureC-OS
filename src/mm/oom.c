#include "oom.h"
#include "pmm.h"
#include "slab.h"
#include "vmm.h"
#include "../drivers/interrupts/timer.h"
#include "../io/swap.h"
#include "../kernel/diagnostics/klog.h"
#include "../kernel/process/process.h"
#include "../kernel/sync/spinlock.h"


#define OOM_PAGE_SIZE 4096ULL
#define OOM_RESERVE_MIN_PAGES (8ULL * 1024ULL * 1024ULL / OOM_PAGE_SIZE)
#define OOM_RESERVE_MAX_PAGES (64ULL * 1024ULL * 1024ULL / OOM_PAGE_SIZE)
#define OOM_SPAWN_PAGES 8ULL
#define OOM_LOW_MAX_PAGES 4ULL
#define OOM_SWAP_BATCH_MAX 16384ULL
#define OOM_SWAP_SLACK_PAGES 256ULL
#define OOM_KILL_COOLDOWN_MS 1500
#define OOM_SHRINKER_MAX 16

static bool oom_ready;
static uint64_t oom_reserve_pages;
static uint64_t oom_proc_limit_pages;

struct oom_shrinker {
  oom_shrinker_fn fn;
  void *ctx;
};
static struct oom_shrinker oom_shrinkers[OOM_SHRINKER_MAX];
static spinlock_t oom_shrinker_lock = SPINLOCK_INIT;

static uint32_t oom_last_victim;
static uint64_t oom_last_kill_tick;

static uint64_t oom_free_pages(void)
{
  return pmm_available_bytes() / OOM_PAGE_SIZE;
}

static uint64_t oom_slab_shrinker(uint64_t want_pages, void *ctx)
{
  (void)want_pages;
  (void)ctx;
  return kmem_reclaim();
}

void oom_init(void)
{
  uint64_t total_pages = pmm_total_bytes() / OOM_PAGE_SIZE;
  uint64_t reserve = total_pages / 32;
  if (reserve < OOM_RESERVE_MIN_PAGES)
    reserve = OOM_RESERVE_MIN_PAGES;
  if (reserve > OOM_RESERVE_MAX_PAGES)
    reserve = OOM_RESERVE_MAX_PAGES;

  uint64_t usable = total_pages > reserve ? total_pages - reserve : 0;
  oom_reserve_pages = reserve;
  oom_proc_limit_pages = usable < OOM_RESERVE_MIN_PAGES ? OOM_RESERVE_MIN_PAGES : usable;
  pmm_set_watermarks(reserve, reserve + reserve / 2, reserve * 2);
  oom_shrinker_register(oom_slab_shrinker, NULL);
  oom_ready = true;
}

uint64_t oom_kernel_reserve_pages(void)
{
  return oom_reserve_pages;
}

static bool oom_fits(uint64_t page_count)
{
  uint64_t free_pages = oom_free_pages();
  if (page_count > free_pages)
    return false;
  if (!oom_ready)
    return true;
  return free_pages - page_count >= oom_reserve_pages;
}

bool oom_user_can_alloc(uint64_t page_count)
{
  if (!page_count)
    return true;
  uint64_t free_pages = oom_free_pages();
  if (free_pages <= oom_reserve_pages)
    return false;
  if (free_pages <= oom_reserve_pages * 2 && page_count > OOM_LOW_MAX_PAGES)
    return false;
  return oom_fits(page_count);
}

uint64_t oom_alloc_user_page(void)
{
  if (!oom_fits(1))
    return 0; // юзер обломался
  return pmm_allocate_page();
}

bool oom_can_spawn(void)
{
  return oom_free_pages() >= OOM_SPAWN_PAGES;
}

int oom_shrinker_register(oom_shrinker_fn fn, void *ctx)
{
  if (!fn)
    return -1;
  int id = -1;
  uint64_t flags = spin_lock_irqsave(&oom_shrinker_lock);
  for (int i = 0; i < OOM_SHRINKER_MAX; i++)
  {
    if (oom_shrinkers[i].fn)
      continue;
    oom_shrinkers[i].ctx = ctx;
    __atomic_store_n(&oom_shrinkers[i].fn, fn, __ATOMIC_RELEASE);
    id = i;
    break;
  }
  spin_unlock_irqrestore(&oom_shrinker_lock, flags);
  return id;
}

static void oom_shrink(uint64_t want_pages)
{
  uint64_t done = 0;
  for (int i = 0; i < OOM_SHRINKER_MAX && done < want_pages; i++)
  {
    oom_shrinker_fn fn = __atomic_load_n(&oom_shrinkers[i].fn, __ATOMIC_ACQUIRE);
    if (!fn)
      continue;
    done += fn(want_pages - done, oom_shrinkers[i].ctx);
  }
}

static void oom_swap_out(uint64_t pages)
{
  struct swap_info info;
  swap_info_get(&info);
  if (!info.enabled || info.used_pages >= info.total_pages)
    return;

  uint64_t free_pages = oom_free_pages();
  uint64_t reserve = pages > OOM_LOW_MAX_PAGES ? oom_reserve_pages * 2 : oom_reserve_pages;
  uint64_t target = reserve + pages + OOM_SWAP_SLACK_PAGES;
  if (free_pages >= target)
    return;
  uint64_t want = target - free_pages;
  if (want > OOM_SWAP_BATCH_MAX)
    want = OOM_SWAP_BATCH_MAX;
  (void)vmm_swap_reclaim((uint32_t)want);
}

void oom_consider(struct oom_candidate *best, const struct oom_candidate *candidate)
{
  if (!candidate->pid || candidate->pid == 1 || candidate->is_system || !candidate->pages)
    return;

  if (!best->pid || candidate->pages > best->pages ||
      (candidate->pages == best->pages && candidate->runtime_ms < best->runtime_ms))
    *best = *candidate;
}

static void oom_kill_for(uint32_t requester)
{
  uint64_t now = timer_ticks();
  if (oom_last_victim && now - oom_last_kill_tick < OOM_KILL_COOLDOWN_MS)
    return;

  struct oom_candidate victim = {0};
  process_oom_select(&victim);
  if (!victim.pid)
  {
    klogf(KLOG_WARN, "oom: pid=%u starved, no killable victim", requester);
    return;
  }

  uint32_t killed = process_oom_kill(victim.pid);
  oom_last_victim = killed ? victim.pid : 0;
  oom_last_kill_tick = now;
  klogf(KLOG_WARN, "oom: pid=%u starved, kill victim pid=%u pages=%llu %s",
        requester, victim.pid, (unsigned long long)victim.pages,
        killed ? "SIGKILL sent" : "kill failed");
}

static bool oom_account_pages(struct process *process, uint64_t pages)
{
  uint64_t cur = __atomic_load_n(&process->oom_pages, __ATOMIC_RELAXED);
  do
  {
    if (pages > oom_proc_limit_pages || cur > oom_proc_limit_pages - pages)
      return false;
  } while (!__atomic_compare_exchange_n(&process->oom_pages, &cur, cur + pages, true,
                                        __ATOMIC_RELAXED, __ATOMIC_RELAXED));
  return true;
}

static bool oom_account(struct process *process, uint64_t pages)
{
  return oom_fits(pages) && oom_account_pages(process, pages);
}

bool oom_charge_shared(struct process *process, uint64_t pages)
{
  return process && oom_account_pages(process, pages);
}

bool oom_charge(struct process *process, uint64_t pages)
{
  if (!process)
    return false;
  if (!pages)
    return true;

  if (!oom_user_can_alloc(pages))
  {
    oom_shrink(pages);
    if (!oom_user_can_alloc(pages))
      oom_swap_out(pages);
    if (!oom_user_can_alloc(pages))
    {
      oom_kill_for(process->pid);
      return false;
    }
  }
  return oom_account(process, pages);
}

bool oom_charge_quiet(struct process *process, uint64_t pages)
{
  if (!process)
    return false;
  if (!pages)
    return true;
  if (!oom_user_can_alloc(pages))
    return false;
  return oom_account(process, pages);
}

void oom_uncharge(struct process *process, uint64_t pages)
{
  if (!process || !pages)
    return;
  uint64_t cur = __atomic_load_n(&process->oom_pages, __ATOMIC_RELAXED);
  uint64_t next;
  do
    next = pages > cur ? 0 : cur - pages;
  while (!__atomic_compare_exchange_n(&process->oom_pages, &cur, next, true,
                                      __ATOMIC_RELAXED, __ATOMIC_RELAXED));
}

void oom_forget(struct process *process)
{
  if (process)
    __atomic_store_n(&process->oom_pages, 0, __ATOMIC_RELAXED);
}
