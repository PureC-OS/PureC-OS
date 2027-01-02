#include <arch/arch.h>
#include "waitqueue.h"
#include "../../drivers/interrupts/timer.h"
#include "../../mm/kmalloc.h"
#include "../process/scheduler.h"

#define WAIT_SET_RETRY_MS 10

void wait_queue_init(struct wait_queue *queue)
{
  queue->lock = (spinlock_t)SPINLOCK_INIT;
  queue->head = 0;
  queue->tail = 0;
  queue->homes = 0;
  __atomic_add_fetch(&queue->wakes, 1, __ATOMIC_RELEASE);
}

uint64_t wait_queue_wakes(const struct wait_queue *queue)
{
  return __atomic_load_n(&queue->wakes, __ATOMIC_ACQUIRE);
}

void wait_entry_init(struct wait_entry *entry)
{
  entry->prev = 0;
  entry->next = 0;
  entry->queue = 0;
  entry->home = 0;
  entry->owner = entry;
  entry->chain = 0;
  entry->tid = scheduler_current_tid();
  entry->woken = false;
  scheduler_prepare_wait();
}

static void unlink_locked(struct wait_queue *queue, struct wait_entry *entry)
{
  if (entry->prev)
    entry->prev->next = entry->next;
  else
    queue->head = entry->next;
  if (entry->next)
    entry->next->prev = entry->prev;
  else
    queue->tail = entry->prev;
  entry->prev = 0;
  entry->next = 0;
  entry->queue = 0;
}

static void set_home(struct wait_entry *entry, struct wait_queue *queue)
{
  struct wait_queue *old = entry->home;
  if (old == queue)
    return;
  if (queue)
    __atomic_add_fetch(&queue->homes, 1, __ATOMIC_ACQ_REL);
  entry->home = queue;
  if (old)
    __atomic_sub_fetch(&old->homes, 1, __ATOMIC_ACQ_REL);
}

bool wait_queue_referenced(struct wait_queue *queue)
{
  return __atomic_load_n(&queue->homes, __ATOMIC_ACQUIRE) != 0;
}

void wait_queue_add_locked(struct wait_queue *queue, struct wait_entry *entry)
{
  if (entry->queue == queue)
    return;
  set_home(entry, queue);
  entry->queue = queue;
  entry->next = 0;
  entry->prev = queue->tail;
  if (queue->tail)
    queue->tail->next = entry;
  else
    queue->head = entry;
  queue->tail = entry;
}

void wait_queue_add_head_locked(struct wait_queue *queue,
                                struct wait_entry *entry)
{
  if (entry->queue == queue)
    return;
  set_home(entry, queue);
  entry->queue = queue;
  entry->prev = 0;
  entry->next = queue->head;
  if (queue->head)
    queue->head->prev = entry;
  else
    queue->tail = entry;
  queue->head = entry;
}

void wait_queue_add(struct wait_queue *queue, struct wait_entry *entry)
{
  uint64_t flags = spin_lock_irqsave(&queue->lock);
  wait_queue_add_locked(queue, entry);
  spin_unlock_irqrestore(&queue->lock, flags);
}

void wait_queue_remove_locked(struct wait_queue *queue,
                              struct wait_entry *entry)
{
  if (entry->queue == queue)
    unlink_locked(queue, entry);
}

void wait_queue_remove(struct wait_queue *queue, struct wait_entry *entry)
{
  if (!queue)
    return;
  uint64_t flags = spin_lock_irqsave(&queue->lock);
  wait_queue_remove_locked(queue, entry);
  spin_unlock_irqrestore(&queue->lock, flags);
  if (entry->home == queue)
    set_home(entry, 0);
}

bool wait_entry_woken(const struct wait_entry *entry)
{
  return __atomic_load_n(&entry->owner->woken, __ATOMIC_ACQUIRE);
}

bool wait_can_block(void)
{
  struct thread *thread = scheduler_current_thread();
  return scheduler_is_running() && thread && !thread->idle && thread->id > 0;
}

uint64_t wait_deadline(uint64_t milliseconds)
{
  if (milliseconds == WAIT_FOREVER)
    return WAIT_FOREVER;
  uint64_t now = timer_ticks();
  uint64_t deadline = now + milliseconds;
  return deadline < now || deadline == WAIT_FOREVER ? WAIT_FOREVER - 1
                                                    : deadline;
}

bool wait_deadline_passed(uint64_t deadline)
{
  return deadline != WAIT_FOREVER && timer_ticks() >= deadline;
}

bool wait_entry_block(struct wait_entry *entry, uint64_t deadline)
{
  if (wait_entry_woken(entry))
    return true;
  if (!wait_can_block())
  {
    arch_cpu_relax();
    return wait_entry_woken(entry);
  }
  if (deadline == WAIT_FOREVER)
  {
    scheduler_block();
  }
  else
  {
    uint64_t now = timer_ticks();
    if (now >= deadline)
      return wait_entry_woken(entry);
    uint64_t left = deadline - now;
    scheduler_block_timeout(left > UINT32_MAX ? UINT32_MAX : (uint32_t)left);
  }
  return wait_entry_woken(entry);
}

static void wake_entry_locked(struct wait_queue *queue,
                              struct wait_entry *entry)
{
  unlink_locked(queue, entry);
  struct wait_entry *owner = entry->owner;
  int32_t tid = owner->tid;
  __atomic_store_n(&owner->woken, true, __ATOMIC_RELEASE);
  if (tid > 0)
    scheduler_unblock(tid);
}

uint32_t wait_queue_wake_one_locked(struct wait_queue *queue)
{
  if (!queue->head)
    return 0;
  wake_entry_locked(queue, queue->head);
  return 1;
}

uint32_t wait_queue_wake_all_locked(struct wait_queue *queue)
{
  uint32_t woken = 0;
  __atomic_add_fetch(&queue->wakes, 1, __ATOMIC_RELEASE);
  while (queue->head)
  {
    wake_entry_locked(queue, queue->head);
    woken++;
  }
  return woken;
}

uint32_t wait_queue_wake_one(struct wait_queue *queue)
{
  if (!__atomic_load_n(&queue->head, __ATOMIC_ACQUIRE))
    return 0;
  uint64_t flags = spin_lock_irqsave(&queue->lock);
  uint32_t woken = wait_queue_wake_one_locked(queue);
  spin_unlock_irqrestore(&queue->lock, flags);
  return woken;
}

uint32_t wait_queue_wake_all(struct wait_queue *queue)
{
  uint64_t flags = spin_lock_irqsave(&queue->lock);
  uint32_t woken = wait_queue_wake_all_locked(queue);
  spin_unlock_irqrestore(&queue->lock, flags);
  return woken;
}

void wait_set_init(struct wait_set *set)
{
  wait_entry_init(&set->owner);
  set->entries = 0;
  set->last = 0;
  set->cursor = 0;
  set->wake_tick = WAIT_FOREVER;
  set->depth = 0;
  set->degraded = false;
}

void wait_set_begin(struct wait_set *set)
{
  for (struct wait_entry *entry = set->entries; entry; entry = entry->chain)
    wait_queue_remove(entry->home, entry);
  set->cursor = set->entries;
  set->wake_tick = WAIT_FOREVER;
  set->depth = 0;
  set->degraded = false;
  set->owner.tid = scheduler_current_tid();
  __atomic_store_n(&set->owner.woken, false, __ATOMIC_RELEASE);
  scheduler_prepare_wait();
}

void wait_set_add(struct wait_set *set, struct wait_queue *queue)
{
  if (!queue)
    return;
  struct wait_entry *entry = set->cursor;
  if (entry)
  {
    set->cursor = entry->chain;
  }
  else
  {
    entry = (struct wait_entry *)kzalloc(sizeof(*entry));
    if (!entry)
    {
      set->degraded = true;
      return;
    }
    if (set->last)
      set->last->chain = entry;
    else
      set->entries = entry;
    set->last = entry;
  }
  entry->owner = &set->owner;
  entry->tid = set->owner.tid;
  entry->woken = false;
  wait_queue_add(queue, entry);
}

void wait_set_wake_at(struct wait_set *set, uint64_t tick)
{
  if (tick < set->wake_tick)
    set->wake_tick = tick;
}

bool wait_set_block(struct wait_set *set, uint64_t deadline)
{
  uint64_t limit = deadline;
  if (set->wake_tick < limit)
    limit = set->wake_tick;
  if (set->degraded)
  {
    uint64_t retry = wait_deadline(WAIT_SET_RETRY_MS);
    if (retry < limit)
      limit = retry;
  }
  return wait_entry_block(&set->owner, limit);
}

void wait_set_destroy(struct wait_set *set)
{
  struct wait_entry *entry = set->entries;
  while (entry)
  {
    struct wait_entry *next = entry->chain;
    wait_queue_remove(entry->home, entry);
    kfree(entry);
    entry = next;
  }
  set->entries = 0;
  set->last = 0;
  set->cursor = 0;
}
