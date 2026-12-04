#include "itimer.h"
#include <stdbool.h>
#include "../../drivers/interrupts/timer.h"
#include "../../mm/kmalloc.h"
#include "../process/process.h"
#include "../process/scheduler.h"
#include "../process/signal.h"
#include "../sync/spinlock.h"
#include "../sync/waitqueue.h"
#include "../syscall/syscall.h"

#define USEC_PER_SEC 1000000ULL
#define USEC_PER_TICK 1000ULL
#define ITIMER_MAX_SECONDS 100000000LL

struct process_itimer {
  struct process_itimer *next;
  struct process *process;
  uint64_t expire_us;
  uint64_t interval_us;
  bool armed;
};

static spinlock_t itimer_lock = SPINLOCK_INIT;
static struct process_itimer *itimer_head;
static struct wait_queue itimer_queue = WAIT_QUEUE_INIT;
static int32_t itimer_thread_state;

static uint64_t now_us(void) { return timer_ticks() * USEC_PER_TICK; }

static void list_unlink(struct process_itimer *timer) {
  struct process_itimer **link = &itimer_head;
  while (*link && *link != timer)
    link = &(*link)->next;
  if (*link)
    *link = timer->next;
  timer->next = 0;
}

static void list_insert(struct process_itimer *timer) {
  struct process_itimer **link = &itimer_head;
  while (*link && (*link)->expire_us <= timer->expire_us)
    link = &(*link)->next;
  timer->next = *link;
  *link = timer;
}

static void fire_expired(void) {
  process_table_lock();
  for (;;) {
    uint64_t flags = spin_lock_irqsave(&itimer_lock);
    struct process_itimer *timer = itimer_head;
    uint64_t now = now_us();
    if (!timer || timer->expire_us > now) {
      spin_unlock_irqrestore(&itimer_lock, flags);
      break;
    }
    itimer_head = timer->next;
    timer->next = 0;
    if (timer->interval_us) {
      uint64_t late = now - timer->expire_us;
      timer->expire_us += (late / timer->interval_us + 1) * timer->interval_us;
      list_insert(timer);
    } else {
      timer->armed = false;
    }
    struct process *target = timer->process;
    spin_unlock_irqrestore(&itimer_lock, flags);
    signal_send_locked(target, SIGALRM);
  }
  process_table_unlock();
}

static uint64_t next_deadline(void) {
  uint64_t flags = spin_lock_irqsave(&itimer_lock);
  uint64_t deadline = itimer_head ? (itimer_head->expire_us + USEC_PER_TICK - 1) /
                                        USEC_PER_TICK
                                  : WAIT_FOREVER;
  spin_unlock_irqrestore(&itimer_lock, flags);
  return deadline;
}

static void itimer_thread(void *arg) {
  (void)arg;
  for (;;) {
    fire_expired();
    struct wait_entry entry;
    wait_entry_init(&entry);
    wait_queue_add(&itimer_queue, &entry);
    wait_entry_block(&entry, next_deadline());
    wait_queue_remove(&itimer_queue, &entry);
  }
}

static bool ensure_thread(void) {
  if (__atomic_load_n(&itimer_thread_state, __ATOMIC_ACQUIRE) == 2)
    return true;
  int32_t expected = 0;
  if (!__atomic_compare_exchange_n(&itimer_thread_state, &expected, 1, false,
                                   __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
    return true;
  if (scheduler_create_thread(itimer_thread, 0, "itimer", 3, -1) < 0) {
    __atomic_store_n(&itimer_thread_state, 0, __ATOMIC_RELEASE);
    return false;
  }
  __atomic_store_n(&itimer_thread_state, 2, __ATOMIC_RELEASE);
  return true;
}

static bool timeval_valid(const struct kernel_timeval *value) {
  return value->seconds >= 0 && value->microseconds >= 0 &&
         (uint64_t)value->microseconds < USEC_PER_SEC;
}

static uint64_t timeval_to_us(const struct kernel_timeval *value) {
  int64_t seconds = value->seconds > ITIMER_MAX_SECONDS ? ITIMER_MAX_SECONDS
                                                        : value->seconds;
  return (uint64_t)seconds * USEC_PER_SEC + (uint64_t)value->microseconds;
}

static void us_to_timeval(uint64_t us, struct kernel_timeval *out) {
  out->seconds = (int64_t)(us / USEC_PER_SEC);
  out->microseconds = (int64_t)(us % USEC_PER_SEC);
}

static void snapshot(const struct process_itimer *timer, uint64_t now,
                     struct kernel_itimerval *out) {
  if (!timer || !timer->armed) {
    us_to_timeval(0, &out->value);
    us_to_timeval(0, &out->interval);
    return;
  }
  us_to_timeval(timer->expire_us > now ? timer->expire_us - now : 1,
                &out->value);
  us_to_timeval(timer->interval_us, &out->interval);
}

static bool process_dying(const struct process *process) {
  return process->state == PROCESS_EXITED || process->state == PROCESS_FREE ||
         __atomic_load_n(&process->exit_group, __ATOMIC_ACQUIRE);
}

int32_t itimer_set(int32_t which, const struct kernel_itimerval *value,
                   struct kernel_itimerval *old) {
  if (which != KITIMER_REAL)
    return -KERR_INVAL;
  struct kernel_itimerval zero = {{0, 0}, {0, 0}};
  if (!value)
    value = &zero;
  if (!timeval_valid(&value->value) || !timeval_valid(&value->interval))
    return -KERR_INVAL;
  struct process *process = process_current();
  if (!process)
    return -KERR_INVAL;
  uint64_t value_us = timeval_to_us(&value->value);
  uint64_t interval_us = timeval_to_us(&value->interval);
  if (interval_us && interval_us < USEC_PER_TICK)
    interval_us = USEC_PER_TICK;
  struct process_itimer *fresh = 0;
  if (value_us) {
    if (!ensure_thread())
      return -KERR_AGAIN;
    if (!__atomic_load_n(&process->itimer, __ATOMIC_ACQUIRE)) {
      fresh = (struct process_itimer *)kzalloc(sizeof(*fresh));
      if (!fresh)
        return -KERR_NOMEM;
      fresh->process = process;
    }
  }
  uint64_t flags = spin_lock_irqsave(&itimer_lock);
  bool dying = process_dying(process);
  if (!process->itimer && fresh && !dying) {
    process->itimer = fresh;
    fresh = 0;
  }
  struct process_itimer *timer = process->itimer;
  uint64_t now = now_us();
  if (old)
    snapshot(timer, now, old);
  bool armed = false;
  if (timer) {
    if (timer->armed)
      list_unlink(timer);
    timer->armed = false;
    timer->interval_us = 0;
    if (value_us && !dying) {
      timer->interval_us = interval_us;
      timer->expire_us = now + value_us;
      timer->armed = true;
      list_insert(timer);
      armed = true;
    }
  }
  spin_unlock_irqrestore(&itimer_lock, flags);
  if (fresh)
    kfree(fresh);
  if (armed)
    wait_queue_wake_all(&itimer_queue);
  return 0;
}

int32_t itimer_get(int32_t which, struct kernel_itimerval *out) {
  if (which != KITIMER_REAL)
    return -KERR_INVAL;
  struct process *process = process_current();
  if (!process)
    return -KERR_INVAL;
  uint64_t flags = spin_lock_irqsave(&itimer_lock);
  snapshot(process->itimer, now_us(), out);
  spin_unlock_irqrestore(&itimer_lock, flags);
  return 0;
}

void itimer_release(struct process *process) {
  if (!process)
    return;
  uint64_t flags = spin_lock_irqsave(&itimer_lock);
  struct process_itimer *timer = process->itimer;
  process->itimer = 0;
  if (timer && timer->armed)
    list_unlink(timer);
  spin_unlock_irqrestore(&itimer_lock, flags);
  if (timer)
    kfree(timer);
}
