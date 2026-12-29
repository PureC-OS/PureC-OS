#include <arch/arch.h>
#include "spinlock.h"
#include "../../drivers/interrupts/timer.h"
#include "../postmortem/bugcheck.h"

#define SPIN_GUARD_SECONDS 10
#define SPIN_GUARD_ROUNDS 20000000ULL
#define SPIN_GUARD_DEFAULT_HZ 2000000000ULL

bool spin_owner_tracking;

bool spin_guard_expired(struct spin_guard *guard)
{
  if (++guard->rounds & 1023)
    return false;
  uint64_t now = arch_read_timestamp();
  if (!guard->start)
    guard->start = now;
  uint64_t hz = timer_tsc_hz();
  if (!hz)
    hz = SPIN_GUARD_DEFAULT_HZ;
  return guard->rounds > SPIN_GUARD_ROUNDS &&
         (int64_t)(now - guard->start) > (int64_t)(hz * SPIN_GUARD_SECONDS);
}

void spin_lock_contended(spinlock_t *lock, unsigned owner)
{
  struct spin_guard guard = {0, 0};
  uint64_t caller = (uint64_t)(uintptr_t)__builtin_return_address(0);
  for (;;)
  {
    unsigned holder = __atomic_load_n(&lock->owner_, __ATOMIC_RELAXED);
    if (!holder)
    {
      if (__atomic_compare_exchange_n(&lock->owner_, &holder, owner, false,
                                      __ATOMIC_ACQUIRE, __ATOMIC_RELAXED))
        return;
      continue;
    }
    if (holder != SPIN_OWNER_UNKNOWN && !ke_bugcheck_active())
    {
      if (holder == owner)
        BUGCHECK_EX(BUGCHECK_SYNC_SPINLOCK_RECURSION, (uintptr_t)lock, caller,
                    holder - 1, 0, "CPU%u took spinlock 0x%llx twice",
                    holder - 1, (unsigned long long)(uintptr_t)lock);
      if (spin_guard_expired(&guard))
        BUGCHECK_EX(BUGCHECK_SYNC_SPINLOCK_TIMEOUT, (uintptr_t)lock, caller,
                    holder - 1, 0, "spinlock 0x%llx stuck, held by CPU%u",
                    (unsigned long long)(uintptr_t)lock, holder - 1);
    }
    arch_cpu_relax();
  }
}
