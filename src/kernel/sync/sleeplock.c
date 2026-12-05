#include <arch/arch.h>
#include "sleeplock.h"

void sleeplock_lock(struct sleeplock *lock)
{
  for (;;)
  {
    struct wait_entry entry;
    bool block = wait_can_block();
    if (block)
      wait_entry_init(&entry);
    uint64_t flags = spin_lock_irqsave(&lock->waiters.lock);
    if (!lock->busy)
    {
      lock->busy = true;
      spin_unlock_irqrestore(&lock->waiters.lock, flags);
      return;
    }
    if (block)
      wait_queue_add_locked(&lock->waiters, &entry);
    spin_unlock_irqrestore(&lock->waiters.lock, flags);
    if (!block)
    {
      arch_cpu_relax();
      continue;
    }
    (void)wait_entry_block(&entry, WAIT_FOREVER);
    wait_queue_remove(&lock->waiters, &entry);
  }
}

void sleeplock_unlock(struct sleeplock *lock)
{
  uint64_t flags = spin_lock_irqsave(&lock->waiters.lock);
  lock->busy = false;
  wait_queue_wake_one_locked(&lock->waiters);
  spin_unlock_irqrestore(&lock->waiters.lock, flags);
}
