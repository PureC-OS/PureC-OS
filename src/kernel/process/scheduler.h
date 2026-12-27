#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <kernel/sched/hrtimer.h>
#include <lib/rbtree.h>
#define SCHEDULER_STACK_PAGES 8
#define SCHEDULER_STACK_SIZE (SCHEDULER_STACK_PAGES * 4096u)
#define SCHEDULER_SLICE_MS 3

enum sched_qos {
  SCHED_QOS_IDLE = 0,
  SCHED_QOS_BACKGROUND = 1,
  SCHED_QOS_UTILITY = 2,
  SCHED_QOS_DEFAULT = 3,
  SCHED_QOS_USER_INITIATED = 4,
  SCHED_QOS_USER_INTERACTIVE = 5
};

struct process;
struct wait_queue;

enum thread_state {
  THREAD_FREE = 0,
  THREAD_READY = 1,
  THREAD_RUNNING = 2,
  THREAD_BLOCKED = 3,
  THREAD_TERMINATED = 4,
  THREAD_WAKING = 5
};

struct thread {
  uint64_t rsp;
  void (*entry)(void *arg);
  void *arg;
  enum thread_state state;
  uint8_t priority;
  uint8_t qos;
  int16_t affinity;
  bool affinity_auto;
  uint32_t id;
  char name[32];
  uint32_t weight;
  uint64_t runtime_ticks;
  uint64_t runtime_ns;
  uint64_t virtual_runtime;
  uint64_t virtual_deadline;
  int64_t vlag;
  int64_t rb_min_vruntime;
  uint64_t sleep_seq;
  struct rb_node rb;
  struct hrtimer sleep_timer;
  bool queued;
  uint64_t address_space;
  struct process *process;
  bool user_mode;
  bool idle;
  bool kernel_only;
  bool wake_pending;
  bool sleeping;
  int16_t running_cpu;
  uint32_t cpu_mask;
  uint32_t preempt_saved;
  uint64_t migrations;
  struct thread *next;
  struct thread *hnext;
  int16_t rq_cpu;
  int16_t last_cpu;
  uint64_t last_ran;
  uint64_t node_phys;
  uint64_t kstack_phys;
  uint8_t *kstack;
  uint64_t fs_base;
  uint64_t clear_child_tid;
  uint64_t altstack_sp;
  uint64_t altstack_size;
  uint32_t epoll_depth;
  uint64_t checked_start;
  uint64_t checked_end;
  uint64_t absorb_start;
  uint64_t absorb_end;
  uint64_t absorb_sink;
  uint64_t absorb_space;
  uint64_t absorb_retry;
  bool absorb_protected;
  uint64_t user_frame[22];
  uint8_t fpu_state[512] __attribute__((aligned(16)));
};

void scheduler_init(void);
int scheduler_create_thread(void (*entry)(void *arg), void *arg,
                            const char *name, uint8_t priority,
                            int16_t affinity);
int scheduler_create_user_thread(void (*entry)(void *arg), void *arg,
                                 const char *name, uint8_t priority,
                                 int16_t affinity, uint64_t address_space,
                                 struct process *process);
int scheduler_create_forked_thread(void (*entry)(void *arg), void *arg,
                                   const char *name, uint8_t priority,
                                   int16_t affinity, uint64_t address_space,
                                   struct process *process);
int scheduler_create_sibling_thread(void (*entry)(void *arg), void *arg,
                                    const char *name, uint8_t priority,
                                    uint64_t address_space,
                                    struct process *process,
                                    const uint64_t *frame, uint64_t fs_base,
                                    uint64_t clear_child_tid);
int scheduler_create_service_thread(void (*entry)(void *arg), void *arg,
                                    const char *name, uint8_t priority,
                                    int16_t affinity, uint64_t address_space,
                                    struct process *process);
void scheduler_yield(void);
bool scheduler_preempt_disable(void);
void scheduler_preempt_enable(void);
void scheduler_sleep(uint32_t milliseconds);
void scheduler_prepare_wait(void);
void scheduler_block(void);
void scheduler_block_timeout(uint32_t milliseconds);
bool scheduler_process_runnable(const struct process *process);
void scheduler_wake_process_threads(const struct process *process,
                                    int skip_tid);
void scheduler_set_fs_base(uint64_t base);
void scheduler_unblock(int tid);
struct wait_queue *scheduler_exit_queue(void);
void scheduler_exit(void);
void scheduler_free_thread_by_id(int tid);
void scheduler_start(void);
struct thread *scheduler_current_thread(void);
int scheduler_current_tid(void);
uint32_t scheduler_thread_count(void);
uint64_t scheduler_thread_runtime_ticks(int tid);
uint64_t scheduler_total_ticks(void);
uint64_t scheduler_idle_ticks(void);
bool scheduler_cpu_ticks(uint32_t id, uint64_t *total, uint64_t *idle);
void scheduler_set_affinity(int tid, int16_t core);
int scheduler_get_core_count(void);
void scheduler_set_qos(int tid, uint8_t qos);
uint8_t scheduler_get_qos(int tid);
uint32_t scheduler_qos_quantum(uint8_t qos);

void scheduler_on_timer_interrupt(void);
void scheduler_irq_exit(void);
void scheduler_resched_check(void);
void scheduler_asm_switch(uint64_t *old_rsp, uint64_t *new_rsp);

void scheduler_init_cpu(void);
void scheduler_idle_loop(void) __attribute__((noreturn));
bool scheduler_is_running(void);
void scheduler_enter_kernel(void);
void scheduler_leave_kernel(void);
void scheduler_on_reschedule_interrupt(void);
bool scheduler_thread_stopped(int tid);
uint32_t scheduler_active_mask(void);

struct kthread_info {
  uint32_t tid;
  char name[32];
  uint8_t state;
  bool idle;
  int16_t cpu;
  uint64_t runtime_ms;
};

uint32_t scheduler_kthread_list(struct kthread_info *out, uint32_t capacity);
