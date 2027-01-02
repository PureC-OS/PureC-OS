#include <arch/arch.h>
#include "sleeplock.h"

void sleeplock_lock(struct sleeplock *lock)
{
  bool retry = false;
  for (;;)
  {
    struct wait_entry entry;
    bool block = wait_can_block();
    if (block)
      wait_entry_init(&entry);
    uint64_t flags = spin_lock_irqsave(&lock->waiters.lock);
    if (!lock->busy || (block && lock->granted == entry.tid))
    {
      lock->busy = true;
      lock->granted = 0;
      spin_unlock_irqrestore(&lock->waiters.lock, flags);
      return;
    }
    if (block && retry)
    {
      wait_queue_add_head_locked(&lock->waiters, &entry);
      lock->handoff = true;
    }
    else if (block)
      wait_queue_add_locked(&lock->waiters, &entry);
    spin_unlock_irqrestore(&lock->waiters.lock, flags);
    if (!block)
    {
      arch_cpu_relax();
      continue;
    }
    retry = wait_entry_block(&entry, WAIT_FOREVER) || retry;
    wait_queue_remove(&lock->waiters, &entry);
  }
}

void sleeplock_unlock(struct sleeplock *lock)
{
  uint64_t flags = spin_lock_irqsave(&lock->waiters.lock);
  struct wait_entry *next = lock->handoff ? lock->waiters.head : 0;
  lock->granted = next ? next->owner->tid : 0;
  lock->busy = next != 0;
  lock->handoff = false;
  wait_queue_wake_one_locked(&lock->waiters);
  spin_unlock_irqrestore(&lock->waiters.lock, flags);
}
