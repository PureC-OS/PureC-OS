#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <kernel/process/scheduler.h>
#include <kernel/smp/cpu.h>
#include <kernel/smp/percpu.h>
#include <kernel/sync/spinlock.h>
#include <lib/rbtree.h>

#define NS_PER_MS 1000000ULL
#define SCHED_SLICE_NS ((uint64_t)SCHEDULER_SLICE_MS * NS_PER_MS)
#define SCHED_NICE0_WEIGHT 1024ULL
#define SCHED_BALANCE_NS (64ULL * NS_PER_MS)

enum enqueue_flags {
  ENQ_NEW = 1,
  ENQ_WAKE = 2,
  ENQ_MIGRATE = 3
};

struct hrtimer_base {
  spinlock_t lock;
  struct rb_root root;
  struct rb_node *first;
  uint64_t hw_deadline;
  bool hw_armed;
  bool hw_enabled;
};

struct rq {
  spinlock_t lock;
  uint32_t cpu;
  bool initialized;
  bool started;
  struct thread *curr;
  struct thread *idle;
  struct thread *previous;
  struct thread *migrate_prev;
  int migrate_cpu;
  uint32_t preempt_depth;
  uint32_t need_resched;
  struct rb_root tree;
  uint32_t nr_queued;
  uint32_t nr_running;
  uint64_t load;
  int64_t avg_vsum;
  uint64_t avg_load;
  uint64_t min_vruntime;
  bool curr_on_rq;
  uint64_t exec_start;
  uint64_t start_ns;
  uint64_t idle_ns;
  struct hrtimer tick;
  struct hrtimer balance;
  struct hrtimer_base timers;
} __attribute__((aligned(64)));

extern struct rq sched_rqs[CPU_MAX_COUNT];
extern bool sched_cpu0_funnel;

static inline struct rq *this_rq(void)
{
  return &sched_rqs[percpu_cpu_id()];
}

/* core.c */
void sched_schedule(bool yield);
void sched_resched_check(void);
void sched_kick(uint32_t cpu);
void sched_enqueue_on(uint32_t cpu, struct thread *t, int flags);
struct rq *sched_rq_lock_thread(struct thread *t);
void sched_wake(struct thread *t, bool from_timer, uint64_t seq);
bool sched_eligible(const struct thread *t, uint32_t id);
void sched_finish_switch(void);
void sched_thread_trampoline(void);
uint64_t sched_create_initial_stack(struct thread *t);
void sched_cpu_idle_mask_set(uint32_t cpu, bool idle);
uint32_t sched_idle_mask(void);

/* fair.c */
uint32_t sched_weight(uint8_t qos);
uint64_t sched_calc_delta_fair(uint64_t delta, uint64_t weight);
void fair_init_rq(struct rq *rq);
void fair_update_curr(struct rq *rq);
void fair_enqueue(struct rq *rq, struct thread *t, int flags);
void fair_dequeue_queued(struct rq *rq, struct thread *t);
void fair_dequeue_curr(struct rq *rq, struct thread *t);
void fair_put_prev(struct rq *rq, struct thread *t);
void fair_yield(struct thread *t);
struct thread *fair_pick_next(struct rq *rq);
bool fair_wants_preempt(struct rq *rq, struct thread *t);
void fair_reweight_queued(struct rq *rq, struct thread *t, uint8_t qos);
void fair_arm_tick(struct rq *rq);
void fair_tick(struct hrtimer *timer);
struct thread *fair_find_movable(struct rq *src, uint32_t dst_cpu);

/* timer.c */
void sched_timer_calibrate(void);
uint64_t sched_clock_ns(void);
void sched_timer_init_rq(struct rq *rq);
bool sched_timer_hw_ready(void);
void sched_timer_hw_enable(struct rq *rq);
void hrtimer_init(struct hrtimer *t, void (*fn)(struct hrtimer *));
void hrtimer_start(struct hrtimer *t, uint64_t expires_ns);
void hrtimer_cancel(struct hrtimer *t);
bool hrtimer_pending(struct rq *rq);
void sched_timer_interrupt(void);

/* balance.c */
uint32_t sched_select_cpu(const struct thread *t, uint32_t here);
bool sched_pull_one(struct rq *dst);
void sched_balance_timer(struct hrtimer *timer);
void sched_balance_arm(struct rq *rq);
void sched_kick_idle_for(struct rq *rq);
uint64_t sched_rq_load(const struct rq *rq);

/* thread.c */
struct thread *sched_thread_lookup(uint32_t tid, uint64_t *flags);
void sched_thread_put(uint32_t tid, uint64_t flags);
void sched_thread_reap(struct thread *t);
void sched_thread_wake_by_tid(struct hrtimer *timer);
void sched_thread_init(void);
struct wait_queue;
