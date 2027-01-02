#pragma once
#include <stdbool.h>
#include <stdint.h>

/* OOM киллер
 * Раньше эта хуйня была на 15 файлов, теперь вся в oom.c
 * Тут только то что реально кто-то зовёт
 */

struct process;

/* Ну тут инитуем, звать после pmm и slab до первого процесса */
void oom_init(void);

// свапу надо знать сколько мы держим под ядро
uint64_t oom_kernel_reserve_pages(void);

/* Можно ли дать юзеру столько страниц
 * Если памяти мало то только мелочь
 */
bool oom_user_can_alloc(uint64_t page_count);

// одна страница юзеру, 0 если обломись
uint64_t oom_alloc_user_page(void);

// хватит ли ядру родить процесс
bool oom_can_spawn(void);

/* Записываем страницы на процесс
 * Если памяти нет то кэши, свап, а потом кого-то валим
 * false значит нихуя не брать
 */
bool oom_charge(struct process *process, uint64_t pages);

bool oom_charge_shared(struct process *process, uint64_t pages);

// то же самое но тихо, без убийств, для page fault
bool oom_charge_quiet(struct process *process, uint64_t pages);

// отдаём страницы обратно
void oom_uncharge(struct process *process, uint64_t pages);

// процесс снёс память, обнуляем
void oom_forget(struct process *process);

/* Шринкер это кто умеет отдать память если попросить, slab там, кэш ext2
 * Возвращает сколько реально отдал
 */
typedef uint64_t (*oom_shrinker_fn)(uint64_t want_pages, void *ctx);
int oom_shrinker_register(oom_shrinker_fn fn, void *ctx);

// кандидат на убой, его process.c заполняет
struct oom_candidate {
  uint32_t pid;
  uint64_t pages;
  uint64_t runtime_ms;
  bool is_system;
};

/* Сравниваем с текущим лучшим, жирнее значит он новая жертва
 * best.pid == 0 это жертвы пока нет
 */
void oom_consider(struct oom_candidate *best, const struct oom_candidate *candidate);
