#pragma once
#include <stdbool.h>
#include <stdint.h>

/* OOM: учёт пользовательской памяти и убийца процессов
 * Весь механизм живёт в oom.c, тут только то, что нужно снаружи
 */

struct process;

/* Считает резерв ядра от объёма RAM и ставит водяные знаки pmm
 * Звать один раз после pmm и slab, до первого процесса
 */
void oom_init(void);

/* Сколько страниц держим только для ядра, юзерспейсу их не отдаём
 * Нужно свапу, чтобы понять, сколько выгонять
 */
uint64_t oom_kernel_reserve_pages(void);

/* Можно ли сейчас выдать юзерспейсу page_count страниц
 * Смотрит на давление: при нехватке разрешаем только мелочь
 */
bool oom_user_can_alloc(uint64_t page_count);

/* Одна физическая страница для юзерспейса, 0 если нельзя */
uint64_t oom_alloc_user_page(void);

/* Хватит ли ядру памяти на новый процесс (fork/spawn/exec) */
bool oom_can_spawn(void);

/* Записать на процесс ещё pages страниц
 * Если памяти нет: шринкеры, потом свап, потом убийство жертвы
 * false означает, что страницы брать нельзя
 */
bool oom_charge(struct process *process, uint64_t pages);

/* То же, но без шринкеров, свапа и убийства
 * Для первой попытки в page fault, дальше уже oom_charge
 */
bool oom_charge_quiet(struct process *process, uint64_t pages);

/* Вернуть pages страниц, больше чем записано не снимет */
void oom_uncharge(struct process *process, uint64_t pages);

/* Обнулить учёт процесса: адресное пространство снесли */
void oom_forget(struct process *process);

/* Шринкер: подсистема, которая умеет отдать память по требованию
 * Возвращает, сколько страниц реально освободила
 */
typedef uint64_t (*oom_shrinker_fn)(uint64_t want_pages, void *ctx);
int oom_shrinker_register(oom_shrinker_fn fn, void *ctx);

/* Кандидат в жертвы, его заполняет process.c при обходе списка */
struct oom_candidate {
  uint32_t pid;
  uint64_t pages;
  uint64_t runtime_ms;
  bool is_system;
};

/* Сравнить кандидата с текущим лучшим и заменить, если он хуже живёт
 * best.pid == 0 значит, что жертвы пока нет
 */
void oom_consider(struct oom_candidate *best, const struct oom_candidate *candidate);
