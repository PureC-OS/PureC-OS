#include "oom.h"
#include "pmm.h"
#include "slab.h"
#include "vmm.h"
#include "../drivers/interrupts/timer.h"
#include "../io/swap.h"
#include "../kernel/diagnostics/klog.h"
#include "../kernel/process/process.h"
#include "../kernel/sync/spinlock.h"

/* Сколько держим под ядро: 1/32 от RAM, но не меньше 8 МиБ и не больше 64 МиБ
 * Меньше 8 и ядру на fork/page tables не хватает, больше 64 и жалко памяти
 */
#define OOM_PAGE_SIZE 4096ULL
#define OOM_RESERVE_MIN_PAGES (8ULL * 1024ULL * 1024ULL / OOM_PAGE_SIZE)
#define OOM_RESERVE_MAX_PAGES (64ULL * 1024ULL * 1024ULL / OOM_PAGE_SIZE)

/* Сколько страниц ядру нужно на новый процесс */
#define OOM_SPAWN_PAGES 8ULL

/* При низкой памяти юзерспейсу дают только вот столько страниц за раз
 * Чтоб page fault по одной странице жил, а большой malloc получил отказ
 */
#define OOM_LOW_MAX_PAGES 4ULL

/* Свап за один раз выгоняет не больше 64 МиБ, иначе зависнем на диске */
#define OOM_SWAP_BATCH_MAX 16384ULL

/* После убийства ждём полторы секунды: жертва ещё освобождает память
 * Без паузы убийца перебьёт полсистемы, пока первая жертва умирает
 */
#define OOM_KILL_COOLDOWN_MS 1500

/* Шринкеров немного: slab, кэш ext2 и т.п., 16 хватит с запасом */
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

/* Slab ядра тоже шринкер: пустые слабы возвращаем в pmm */
static uint64_t oom_slab_shrinker(uint64_t want_pages, void *ctx)
{
  (void)want_pages;
  (void)ctx;
  return kmem_reclaim();
}

void oom_init(void)
{
  /* Считаем резерв ядра
   * Всё, что сверху резерва, может забрать один процесс целиком
   */
  uint64_t total_pages = pmm_total_bytes() / OOM_PAGE_SIZE;
  uint64_t reserve = total_pages / 32;
  if (reserve < OOM_RESERVE_MIN_PAGES)
    reserve = OOM_RESERVE_MIN_PAGES;
  if (reserve > OOM_RESERVE_MAX_PAGES)
    reserve = OOM_RESERVE_MAX_PAGES;

  uint64_t usable = total_pages > reserve ? total_pages - reserve : 0;
  oom_reserve_pages = reserve;
  oom_proc_limit_pages = usable < OOM_RESERVE_MIN_PAGES ? OOM_RESERVE_MIN_PAGES : usable;

  /* pmm будит своих по тем же порогам: min = резерв, low = 1.5x, high = 2x */
  pmm_set_watermarks(reserve, reserve + reserve / 2, reserve * 2);
  oom_shrinker_register(oom_slab_shrinker, NULL);
  oom_ready = true;
}

uint64_t oom_kernel_reserve_pages(void)
{
  return oom_reserve_pages;
}

/* Хватит ли свободной памяти, чтобы после выдачи резерв ядра остался целым
 * До oom_init резерва ещё нет, просто сравниваем со свободным
 */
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

  /* Давление памяти
   * свободно <= резерв     это критично, юзеру ничего
   * свободно <= 2x резерв  это мало, юзеру только мелочь
   */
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
    return 0;
  return pmm_allocate_page();
}

bool oom_can_spawn(void)
{
  /* Тут проверяем просто наличие, резерв как раз для этого и держим */
  return oom_free_pages() >= OOM_SPAWN_PAGES;
}

int oom_shrinker_register(oom_shrinker_fn fn, void *ctx)
{
  if (!fn)
    return -1;
  /* Модули ФС грузятся с разных CPU, поэтому слот ищем под замком
   * fn публикуем последним: обходчик без замка увидит либо NULL, либо готовый слот
   */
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

/* Шаг 1: просим шринкеры отдать память, пока не наберём want_pages */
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

/* Шаг 2: выгоняем страницы в свап, если он есть и не забит
 * Целимся в 2x резерва плюс сам запрос, чтоб сразу не упасть обратно
 */
static void oom_swap_out(uint64_t pages)
{
  struct swap_info info;
  swap_info_get(&info);
  if (!info.enabled || info.used_pages >= info.total_pages)
    return;

  uint64_t free_pages = oom_free_pages();
  uint64_t target = oom_reserve_pages * 2 + pages;
  if (free_pages >= target)
    return;
  uint64_t want = target - free_pages;
  if (want > OOM_SWAP_BATCH_MAX)
    want = OOM_SWAP_BATCH_MAX;
  (void)vmm_swap_reclaim((uint32_t)want);
}

void oom_consider(struct oom_candidate *best, const struct oom_candidate *candidate)
{
  /* Кого убивать нельзя: init, ядерные процессы, те кто уже умирают,
   * и те у кого ноль страниц, с них ничего не взять
   */
  if (!candidate->pid || candidate->pid == 1 || candidate->is_system || !candidate->pages)
    return;

  /* Убиваем самого жирного, при равенстве самого молодого
   * Молодой меньше успел сделать, его не так жалко
   */
  if (!best->pid || candidate->pages > best->pages ||
      (candidate->pages == best->pages && candidate->runtime_ms < best->runtime_ms))
    *best = *candidate;
}

/* Шаг 3: шринкеры и свап не помогли, значит кого-то убиваем
 * Сам запрос requester всё равно получит отказ, память освободится позже
 */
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

/* Сама запись страниц на процесс
 * Лимит на процесс это вся память без резерва ядра
 * Счётчик меняем через CAS: потоки одного процесса ловят page fault параллельно
 */
static bool oom_account(struct process *process, uint64_t pages)
{
  if (!oom_fits(pages))
    return false;
  uint64_t cur = __atomic_load_n(&process->oom_pages, __ATOMIC_RELAXED);
  do
  {
    if (pages > oom_proc_limit_pages || cur > oom_proc_limit_pages - pages)
      return false;
  } while (!__atomic_compare_exchange_n(&process->oom_pages, &cur, cur + pages, true,
                                        __ATOMIC_RELAXED, __ATOMIC_RELAXED));
  return true;
}

bool oom_charge(struct process *process, uint64_t pages)
{
  if (!process)
    return false;
  if (!pages)
    return true;

  /* Памяти мало: чистим кэши, потом свап, потом убиваем
   * После каждого шага проверяем заново, вдруг уже хватает
   */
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
  /* Снимаем не больше, чем записано: двойной free не уведёт счётчик в минус */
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
