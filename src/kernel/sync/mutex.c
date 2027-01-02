#include <arch/arch.h>
#include "mutex.h"
#include "../../arch/x86_64/gdt/include/gdt.h"
#include "../postmortem/bugcheck.h"
#include "../process/scheduler.h"

static uint64_t caller(void) {
  int tid = scheduler_current_tid();
  return tid > 0 ? (uint64_t)tid : UINT64_MAX - gdt_current_cpu_id();
}
void mutex_lock(mutex_t *mutex) {
  uint64_t owner = caller();
  bool retry = false;
  for (;;) {
    struct wait_entry entry;
    bool block = wait_can_block();
    if (block)
      wait_entry_init(&entry);
    uint64_t flags = spin_lock_irqsave(&mutex->waiters.lock);
    if (!mutex->owner || mutex->owner == owner) {
      mutex->owner = owner;
      mutex->depth++;
      spin_unlock_irqrestore(&mutex->waiters.lock, flags);
      return;
    }
    if (block && retry) {
      wait_queue_add_head_locked(&mutex->waiters, &entry);
      mutex->handoff = true;
    } else if (block) {
      wait_queue_add_locked(&mutex->waiters, &entry);
    }
    spin_unlock_irqrestore(&mutex->waiters.lock, flags);
    if (!block) {
      arch_cpu_relax();
      continue;
    }
    retry = wait_entry_block(&entry, WAIT_FOREVER) || retry;
    wait_queue_remove(&mutex->waiters, &entry);
  }
}
bool mutex_trylock(mutex_t *mutex) {
  uint64_t owner = caller();
  uint64_t flags = spin_lock_irqsave(&mutex->waiters.lock);
  bool taken = !mutex->owner;
  if (taken) {
    mutex->owner = owner;
    mutex->depth = 1;
  }
  spin_unlock_irqrestore(&mutex->waiters.lock, flags);
  return taken;
}
void mutex_unlock(mutex_t *mutex) {
  uint64_t flags = spin_lock_irqsave(&mutex->waiters.lock);
  if (mutex->owner != caller() || !mutex->depth)
    BUGCHECK_EX(BUGCHECK_SYNC_MUTEX_BAD_OWNER, (uintptr_t)mutex, mutex->owner, caller(), mutex->depth, "mutex released by a non-owner");
  if (--mutex->depth == 0) {
    struct wait_entry *next = mutex->handoff ? mutex->waiters.head : 0;
    mutex->owner = next ? (uint64_t)next->owner->tid : 0;
    mutex->handoff = false;
    wait_queue_wake_one_locked(&mutex->waiters);
  }
  spin_unlock_irqrestore(&mutex->waiters.lock, flags);
}
