#include "oom.h"
#include "pmm.h"
#include "slab.h"
#include "vmm.h"
#include "../drivers/interrupts/timer.h"
#include "../io/swap.h"
#include "../kernel/diagnostics/klog.h"
#include "../kernel/process/process.h"
#include "../kernel/sync/spinlock.h"

/* Так ну тут резерв под ядро
 * 1/32 от оперативы но не меньше 8 метров и не больше 64
 * Меньше 8 и ядро само сдохнет, больше 64 ну жалко бля
 */
#define OOM_PAGE_SIZE 4096ULL
#define OOM_RESERVE_MIN_PAGES (8ULL * 1024ULL * 1024ULL / OOM_PAGE_SIZE)
#define OOM_RESERVE_MAX_PAGES (64ULL * 1024ULL * 1024ULL / OOM_PAGE_SIZE)

// столько ядру надо чтоб родить процесс, 8 вроде хватает
#define OOM_SPAWN_PAGES 8ULL

/* Когда памяти мало юзеру даём по 4 страницы не больше
 * page fault пусть живёт а жирный malloc идёт нахуй
 */
#define OOM_LOW_MAX_PAGES 4ULL

// больше 64 метров за раз в свап не гоним а то повиснем нахуй
#define OOM_SWAP_BATCH_MAX 16384ULL

// метр сверху чтоб следующий page fault сразу опять не упёрся
#define OOM_SWAP_SLACK_PAGES 256ULL

/* Ну после убийства ждём полторы секунды
 * Труп ещё память не отдал, без паузы эта хуйня перебьёт полсистемы
 */
#define OOM_KILL_COOLDOWN_MS 1500

// шринкеров у нас кот наплакал, 16 за глаза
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

// slab тоже умеет память отдавать, ну пусть отдаёт
static uint64_t oom_slab_shrinker(uint64_t want_pages, void *ctx)
{
  (void)want_pages;
  (void)ctx;
  return kmem_reclaim();
}

void oom_init(void)
{
  /* Ну тут считаем резерв
   * А всё что сверху один процесс может сожрать целиком, похуй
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

  /* Говорим pmm пороги
   * Чтоб он тоже знал когда пиздец близко
   */
  pmm_set_watermarks(reserve, reserve + reserve / 2, reserve * 2);
  oom_shrinker_register(oom_slab_shrinker, NULL); // slab первый на чистку
  oom_ready = true;
}

uint64_t oom_kernel_reserve_pages(void)
{
  return oom_reserve_pages;
}

/* Влезет ли так чтоб резерв ядра не тронуть
 * До oom_init резерва нету, там просто смотрим есть ли столько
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

  /* Так ну тут смотрим насколько всё хуёво
   * свободно меньше резерва это всё, юзеру нихуя
   * меньше двух резервов даём только мелочь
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
    return 0; // юзер обломался
  return pmm_allocate_page();
}

bool oom_can_spawn(void)
{
  // ну резерв как раз для этого и лежит
  return oom_free_pages() >= OOM_SPAWN_PAGES;
}

int oom_shrinker_register(oom_shrinker_fn fn, void *ctx)
{
  if (!fn)
    return -1;
  /* Модули ФС грузятся с разных ядер, поэтому под замком
   * fn пишем последним чтоб без замка не увидеть его с мусорным ctx
   * вот такая хуйня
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

/* Шаг 1
 * Бегаем по шринкерам и клянчим память
 */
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

/* Шаг 2
 * Кэши не помогли, гоним в свап если он вообще есть
 * Берём с запасом чтоб через секунду опять не упереться
 */
static void oom_swap_out(uint64_t pages)
{
  struct swap_info info;
  swap_info_get(&info);
  if (!info.enabled || info.used_pages >= info.total_pages)
    return;

  uint64_t free_pages = oom_free_pages();
  /* Мелочи хватает одного резерва, жирному куску нужно два
   * Гнать всегда по максимуму нельзя, page fault повиснет на секунды
   */
  uint64_t reserve = pages > OOM_LOW_MAX_PAGES ? oom_reserve_pages * 2
                                               : oom_reserve_pages;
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
  /* Кого трогать нельзя
   * init, ядро, тех кто и так дохнет, и у кого нихуя нет
   */
  if (!candidate->pid || candidate->pid == 1 || candidate->is_system || !candidate->pages)
    return;

  /* Валим самого жирного
   * Если одинаковые то молодого, его не так жалко
   */
  if (!best->pid || candidate->pages > best->pages ||
      (candidate->pages == best->pages && candidate->runtime_ms < best->runtime_ms))
    *best = *candidate;
}

/* Шаг 3
 * Ну всё ни кэши ни свап не спасли, значит кого-то валим
 * Сам requester всё равно получит отказ, память будет когда труп остынет
 */
static void oom_kill_for(uint32_t requester)
{
  uint64_t now = timer_ticks();
  if (oom_last_victim && now - oom_last_kill_tick < OOM_KILL_COOLDOWN_MS)
    return; // прошлый ещё не остыл

  struct oom_candidate victim = {0};
  process_oom_select(&victim); // process.c бежит по всем и зовёт oom_consider
  if (!victim.pid)
  {
    klogf(KLOG_WARN, "oom: pid=%u starved, no killable victim", requester);
    return;
  }

  uint32_t killed = process_oom_kill(victim.pid); // SIGKILL и до свидания
  oom_last_victim = killed ? victim.pid : 0;
  oom_last_kill_tick = now;
  klogf(KLOG_WARN, "oom: pid=%u starved, kill victim pid=%u pages=%llu %s",
        requester, victim.pid, (unsigned long long)victim.pages,
        killed ? "SIGKILL sent" : "kill failed");
}

/* Ну тут записываем страницы на процесс
 * CAS потому что потоки одного процесса ловят page fault на разных ядрах
 * Я рил хз как оно без этого раньше жило
 */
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

  /* Если мало то по очереди кэши, свап, убийство
   * После каждого смотрим вдруг уже заебись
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

/* Тихая версия без чистки и убийств
 * Это для page fault первой попытки, дальше он сам зовёт нормальную
 */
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
  /* Снимаем не больше чем записано
   * Если где-то освободят дважды то хоть в минус не уйдёт
   */
  uint64_t cur = __atomic_load_n(&process->oom_pages, __ATOMIC_RELAXED);
  uint64_t next;
  do
    next = pages > cur ? 0 : cur - pages;
  while (!__atomic_compare_exchange_n(&process->oom_pages, &cur, next, true,
                                      __ATOMIC_RELAXED, __ATOMIC_RELAXED));
}

// адресное пространство снесли, ну и считать нечего
void oom_forget(struct process *process)
{
  if (process)
    __atomic_store_n(&process->oom_pages, 0, __ATOMIC_RELAXED);
}
