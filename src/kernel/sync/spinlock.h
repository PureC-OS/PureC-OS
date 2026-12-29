#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <arch/arch.h>
#include "../smp/percpu.h"

typedef struct {
  unsigned owner_;
} spinlock_t;
#define SPINLOCK_INIT {0}
#define SPIN_OWNER_UNKNOWN 0x80000000u

struct spin_guard {
  uint64_t start;
  uint64_t rounds;
};

extern bool spin_owner_tracking;
void spin_lock_contended(spinlock_t *lock, unsigned owner);
bool spin_guard_expired(struct spin_guard *guard);

static inline uint64_t irq_save(void) {
  return arch_irq_save();
}
static inline void irq_restore(uint64_t flags) {
  arch_irq_restore(flags);
}
static inline unsigned spin_owner(void) {
  return spin_owner_tracking ? percpu_cpu_id() + 1 : SPIN_OWNER_UNKNOWN;
}
static inline void spin_lock_as(spinlock_t *lock, unsigned owner) {
  unsigned expected = 0;
  if (!__atomic_compare_exchange_n(&lock->owner_, &expected, owner, false,
                                   __ATOMIC_ACQUIRE, __ATOMIC_RELAXED))
    spin_lock_contended(lock, owner);
}
static inline void spin_lock(spinlock_t *lock) {
  spin_lock_as(lock, arch_irq_enabled() ? SPIN_OWNER_UNKNOWN : spin_owner());
}
static inline void spin_lock_untracked(spinlock_t *lock) {
  spin_lock_as(lock, SPIN_OWNER_UNKNOWN);
}
static inline bool spin_trylock_untracked(spinlock_t *lock) {
  unsigned expected = 0;
  return __atomic_compare_exchange_n(&lock->owner_, &expected,
                                     SPIN_OWNER_UNKNOWN, false,
                                     __ATOMIC_ACQUIRE, __ATOMIC_RELAXED);
}
static inline bool spin_trylock(spinlock_t *lock) {
  unsigned expected = 0;
  return __atomic_compare_exchange_n(
      &lock->owner_, &expected,
      arch_irq_enabled() ? SPIN_OWNER_UNKNOWN : spin_owner(), false,
      __ATOMIC_ACQUIRE, __ATOMIC_RELAXED);
}
static inline void spin_unlock(spinlock_t *lock) {
  __atomic_store_n(&lock->owner_, 0, __ATOMIC_RELEASE);
}
static inline uint64_t spin_lock_irqsave(spinlock_t *lock) {
  uint64_t flags = irq_save();
  spin_lock_as(lock, spin_owner());
  return flags;
}
static inline void spin_unlock_irqrestore(spinlock_t *lock, uint64_t flags) {
  spin_unlock(lock);
  irq_restore(flags);
}
