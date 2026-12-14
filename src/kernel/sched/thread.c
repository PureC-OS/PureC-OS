#include <arch/x86_64/fpu/include/fpu.h>
#include <kernel/sched/sched.h>
#include <kernel/sync/waitqueue.h>
#include <lib/string.h>
#include <mm/kmalloc.h>
#include <mm/pmm.h>
#include <mm/vmm.h>

#define THASH_BITS 8
#define THASH_SIZE (1u << THASH_BITS)

struct thash_bucket
{
  spinlock_t lock;
  struct thread *head;
};

static struct thash_bucket buckets[THASH_SIZE];
static spinlock_t tlist_lock = SPINLOCK_INIT;
static struct thread *thread_list;
static uint32_t next_id = 1;
static struct wait_queue thread_exit_waiters = WAIT_QUEUE_INIT;

static uint32_t thash_idx(uint32_t tid)
{
  tid ^= tid >> THASH_BITS;
  return tid & (THASH_SIZE - 1);
}

struct thread *sched_thread_lookup(uint32_t tid, uint64_t *flags)
{
  *flags = irq_save();
  if (!tid)
  {
    irq_restore(*flags);
    return NULL;
  }
  struct thash_bucket *b = &buckets[thash_idx(tid)];
  spin_lock(&b->lock);
  for (struct thread *t = b->head; t; t = t->hnext)
    if (t->id == tid)
      return t;
  spin_unlock(&b->lock);
  irq_restore(*flags);
  return NULL;
}

void sched_thread_put(uint32_t tid, uint64_t flags)
{
  spin_unlock(&buckets[thash_idx(tid)].lock);
  irq_restore(flags);
}

void sched_thread_init(void)
{
  thread_list = NULL;
}

struct wait_queue *scheduler_exit_queue(void)
{
  return &thread_exit_waiters;
}

static struct thread *thread_node_alloc(void)
{
  struct thread *t = (struct thread *)kzalloc(sizeof(struct thread));
  uint64_t node_phys = 0;
  if (!t)
  {
    node_phys = pmm_allocate_page();
    if (!node_phys)
      return NULL;
    t = (struct thread *)pmm_physical_to_virtual(node_phys);
  }
  uint64_t stack_phys = pmm_allocate_contiguous(SCHEDULER_STACK_PAGES);
  if (!stack_phys)
  {
    if (node_phys)
      pmm_free_page(node_phys);
    else
      kfree(t);
    return NULL;
  }
  memset(t, 0, sizeof(*t));
  t->node_phys = node_phys;
  t->kstack_phys = stack_phys;
  t->kstack = (uint8_t *)pmm_physical_to_virtual(stack_phys);
  memset(t->kstack, 0, SCHEDULER_STACK_SIZE);
  return t;
}

static void thread_node_free(struct thread *t)
{
  if (!t || t->idle)
    return;
  uint64_t kstack_phys = t->kstack_phys;
  uint64_t node_phys = t->node_phys;
  if (kstack_phys)
    pmm_free_contiguous(kstack_phys, SCHEDULER_STACK_PAGES);
  if (node_phys)
    pmm_free_page(node_phys);
  else
    kfree(t);
}

void sched_thread_reap(struct thread *t)
{
  uint64_t flags = spin_lock_irqsave(&tlist_lock);
  struct thread **link = &thread_list;
  while (*link && *link != t)
    link = &(*link)->next;
  if (*link)
    *link = t->next;
  spin_unlock_irqrestore(&tlist_lock, flags);
  struct thash_bucket *b = &buckets[thash_idx(t->id)];
  flags = spin_lock_irqsave(&b->lock);
  struct thread **hl = &b->head;
  while (*hl && *hl != t)
    hl = &(*hl)->hnext;
  if (*hl)
    *hl = t->hnext;
  spin_unlock_irqrestore(&b->lock, flags);
  thread_node_free(t);
  wait_queue_wake_all(&thread_exit_waiters);
}

static void thash_insert_unique(struct thread *t)
{
  for (;;)
  {
    uint32_t id = __atomic_fetch_add(&next_id, 1, __ATOMIC_RELAXED);
    if (!id)
      continue;
    struct thash_bucket *b = &buckets[thash_idx(id)];
    uint64_t flags = spin_lock_irqsave(&b->lock);
    struct thread *dup = b->head;
    while (dup && dup->id != id)
      dup = dup->hnext;
    if (!dup)
    {
      t->id = id;
      t->hnext = b->head;
      b->head = t;
      spin_unlock_irqrestore(&b->lock, flags);
      return;
    }
    spin_unlock_irqrestore(&b->lock, flags);
  }
}

static int create_thread(void (*entry)(void *), void *arg, const char *name,
                         uint8_t priority, int16_t affinity,
                         uint64_t address_space, struct process *process,
                         bool user_mode, const void *fpu_image,
                         const uint64_t *frame, uint64_t fs_base,
                         uint64_t clear_child_tid)
{
  struct rq *local = this_rq();
  if (!local->initialized || !entry)
    return -1;
  if (affinity < -1 || affinity >= (int16_t)cpu_registered_count())
    return -1;
  if (affinity >= 0 && !cpu_is_online((uint32_t)affinity))
    return -1;
  struct thread *t = thread_node_alloc();
  if (!t)
    return -1;
  t->entry = entry;
  t->arg = arg;
  t->priority = priority > 7 ? 7 : priority;
  t->qos = SCHED_QOS_DEFAULT;
  t->weight = sched_weight(t->qos);
  t->affinity = affinity;
  t->running_cpu = -1;
  t->kernel_only = user_mode && sched_cpu0_funnel;
  t->last_cpu = -1;
  t->address_space = address_space ? address_space : vmm_kernel_address_space();
  t->process = process;
  t->user_mode = user_mode;
  strncpy(t->name, name ? name : "thread", sizeof(t->name) - 1);
  t->fs_base = fs_base;
  t->clear_child_tid = clear_child_tid;
  if (frame)
    memcpy(t->user_frame, frame, sizeof(t->user_frame));
  t->rsp = sched_create_initial_stack(t);
  if (fpu_image)
    memcpy(t->fpu_state, fpu_image, FPU_STATE_SIZE);
  else
    fpu_thread_init(t->fpu_state);
  hrtimer_init(&t->sleep_timer, sched_thread_wake_by_tid);
  uint32_t target = sched_select_cpu(t, local->cpu);
  t->state = THREAD_WAKING;
  t->rq_cpu = (int16_t)target;
  thash_insert_unique(t);
  int id = (int)t->id;
  uint64_t flags = spin_lock_irqsave(&tlist_lock);
  t->next = thread_list;
  thread_list = t;
  spin_unlock_irqrestore(&tlist_lock, flags);
  sched_enqueue_on(target, t, ENQ_NEW);
  return id;
}

int scheduler_create_thread(void (*entry)(void *), void *arg, const char *name,
                            uint8_t priority, int16_t affinity)
{
  return create_thread(entry, arg, name, priority, affinity,
                       vmm_kernel_address_space(), NULL, false, NULL, NULL, 0, 0);
}

int scheduler_create_user_thread(void (*entry)(void *), void *arg,
                                 const char *name, uint8_t priority,
                                 int16_t affinity, uint64_t address_space,
                                 struct process *process)
{
  if (!address_space || !process)
    return -1;
  return create_thread(entry, arg, name, priority, affinity, address_space,
                       process, true, NULL, NULL, 0, 0);
}

int scheduler_create_forked_thread(void (*entry)(void *arg), void *arg,
                                   const char *name, uint8_t priority,
                                   int16_t affinity, uint64_t address_space,
                                   struct process *process)
{
  if (!address_space || !process)
    return -1;
  uint8_t fpu_image[FPU_STATE_SIZE] __attribute__((aligned(16)));
  fpu_save(fpu_image);
  struct thread *parent = scheduler_current_thread();
  return create_thread(entry, arg, name, priority, affinity, address_space,
                       process, true, fpu_image, NULL,
                       parent ? parent->fs_base : 0, 0);
}

int scheduler_create_sibling_thread(void (*entry)(void *), void *arg,
                                    const char *name, uint8_t priority,
                                    uint64_t address_space,
                                    struct process *process,
                                    const uint64_t *frame, uint64_t fs_base,
                                    uint64_t clear_child_tid)
{
  if (!address_space || !process || !frame)
    return -1;
  return create_thread(entry, arg, name, priority, -1, address_space, process,
                       true, NULL, frame, fs_base, clear_child_tid);
}

int scheduler_create_service_thread(void (*entry)(void *), void *arg,
                                    const char *name, uint8_t priority,
                                    int16_t affinity, uint64_t address_space,
                                    struct process *process)
{
  if (!process)
    return -1;
  return create_thread(entry, arg, name, priority, affinity, address_space,
                       process, false, NULL, NULL, 0, 0);
}

void scheduler_free_thread_by_id(int tid)
{
  (void)tid;
}

uint32_t scheduler_thread_count(void)
{
  uint32_t count = 0;
  uint64_t flags = spin_lock_irqsave(&tlist_lock);
  for (struct thread *t = thread_list; t; t = t->next)
    if (t->state != THREAD_TERMINATED)
      count++;
  spin_unlock_irqrestore(&tlist_lock, flags);
  return count;
}

uint32_t scheduler_kthread_list(struct kthread_info *out, uint32_t capacity)
{
  uint32_t count = 0;
  uint64_t flags = spin_lock_irqsave(&tlist_lock);
  for (struct thread *t = thread_list; t && count < capacity; t = t->next)
  {
    if (t->state == THREAD_TERMINATED || t->process || t->user_mode)
      continue;
    struct kthread_info *k = &out[count++];
    k->tid = t->id;
    memcpy(k->name, t->name, sizeof(k->name));
    k->name[sizeof(k->name) - 1] = 0;
    k->state = t->state == THREAD_WAKING ? (uint8_t)THREAD_READY
                                         : (uint8_t)t->state;
    k->idle = t->idle;
    k->cpu = t->running_cpu >= 0 ? t->running_cpu : t->last_cpu;
    k->runtime_ms = t->runtime_ns / NS_PER_MS;
  }
  spin_unlock_irqrestore(&tlist_lock, flags);
  return count;
}

uint64_t scheduler_thread_runtime_ticks(int tid)
{
  uint64_t flags;
  struct thread *t = tid > 0 ? sched_thread_lookup((uint32_t)tid, &flags) : NULL;
  if (!t)
    return 0;
  uint64_t ns = t->runtime_ns;
  int16_t cpu = t->running_cpu;
  if (t->state == THREAD_RUNNING && cpu >= 0)
    ns += sched_clock_ns() - sched_rqs[cpu].exec_start;
  sched_thread_put((uint32_t)tid, flags);
  return ns / NS_PER_MS;
}

bool scheduler_thread_stopped(int tid)
{
  uint64_t flags;
  struct thread *t = tid >= 0 ? sched_thread_lookup((uint32_t)tid, &flags) : NULL;
  if (!t)
    return true;
  bool stopped = t->state == THREAD_TERMINATED && t->running_cpu == -1;
  sched_thread_put((uint32_t)tid, flags);
  return stopped;
}

void scheduler_wake_process_threads(const struct process *process,
                                    int skip_tid)
{
  uint64_t flags = spin_lock_irqsave(&tlist_lock);
  for (struct thread *t = thread_list; t; t = t->next)
  {
    if (t->process != process || (int)t->id == skip_tid || t->idle)
      continue;
    sched_wake(t, false, 0);
  }
  spin_unlock_irqrestore(&tlist_lock, flags);
}

bool scheduler_process_runnable(const struct process *process)
{
  bool runnable = false;
  uint64_t flags = spin_lock_irqsave(&tlist_lock);
  for (struct thread *t = thread_list; t; t = t->next)
  {
    if (t->process != process || t->idle)
      continue;
    enum thread_state st = __atomic_load_n(&t->state, __ATOMIC_RELAXED);
    if (st == THREAD_READY || st == THREAD_RUNNING || st == THREAD_WAKING)
    {
      runnable = true;
      break;
    }
  }
  spin_unlock_irqrestore(&tlist_lock, flags);
  return runnable;
}

void scheduler_unblock(int tid)
{
  uint64_t flags;
  struct thread *t = tid >= 0 ? sched_thread_lookup((uint32_t)tid, &flags) : NULL;
  if (!t)
    return;
  sched_wake(t, false, 0);
  sched_thread_put((uint32_t)tid, flags);
}

void sched_thread_wake_by_tid(struct hrtimer *timer)
{
  uint32_t tid = (uint32_t)timer->arg;
  uint64_t flags;
  struct thread *t = sched_thread_lookup(tid, &flags);
  if (!t)
    return;
  sched_wake(t, true, timer->arg2);
  sched_thread_put(tid, flags);
}

void scheduler_set_qos(int tid, uint8_t qos)
{
  if (qos > SCHED_QOS_USER_INTERACTIVE)
    return;
  uint64_t flags;
  struct thread *t = tid >= 0 ? sched_thread_lookup((uint32_t)tid, &flags) : NULL;
  if (!t)
    return;
  struct rq *rq = sched_rq_lock_thread(t);
  uint32_t cpu = rq->cpu;
  if (t->queued)
  {
    fair_update_curr(rq);
    fair_reweight_queued(rq, t, qos);
  }
  else if (rq->curr == t && !t->idle)
  {
    fair_update_curr(rq);
    rq->load -= t->weight;
    t->qos = qos;
    t->weight = sched_weight(qos);
    rq->load += t->weight;
    t->virtual_deadline = t->virtual_runtime +
                          sched_calc_delta_fair(SCHED_SLICE_NS, t->weight);
  }
  else
  {
    t->qos = qos;
    t->weight = sched_weight(qos);
  }
  __atomic_store_n(&rq->need_resched, 1, __ATOMIC_RELEASE);
  spin_unlock(&rq->lock);
  sched_thread_put((uint32_t)tid, flags);
  sched_kick(cpu);
}

uint8_t scheduler_get_qos(int tid)
{
  uint64_t flags;
  struct thread *t = tid >= 0 ? sched_thread_lookup((uint32_t)tid, &flags) : NULL;
  if (!t)
    return SCHED_QOS_DEFAULT;
  uint8_t qos = t->qos;
  sched_thread_put((uint32_t)tid, flags);
  return qos;
}

void scheduler_set_affinity(int tid, int16_t core)
{
  if (core < -1 || core >= (int16_t)cpu_registered_count())
    return;
  if (core >= 0 && !cpu_is_online((uint32_t)core))
    return;
  uint64_t flags;
  struct thread *t = tid >= 0 ? sched_thread_lookup((uint32_t)tid, &flags) : NULL;
  if (!t)
    return;
  struct rq *rq = sched_rq_lock_thread(t);
  uint32_t cpu = rq->cpu;
  t->affinity = core;
  t->affinity_auto = false;
  if (t->queued && !sched_eligible(t, cpu))
  {
    fair_update_curr(rq);
    fair_dequeue_queued(rq, t);
    uint32_t target = sched_select_cpu(t, (uint32_t)core < CPU_MAX_COUNT ? (uint32_t)core : 0);
    t->state = THREAD_WAKING;
    __atomic_store_n(&t->rq_cpu, (int16_t)target, __ATOMIC_RELEASE);
    spin_unlock(&rq->lock);
    sched_enqueue_on(target, t, ENQ_MIGRATE);
  }
  else
  {
    if (rq->curr == t && !sched_eligible(t, cpu))
      __atomic_store_n(&rq->need_resched, 1, __ATOMIC_RELEASE);
    spin_unlock(&rq->lock);
    sched_kick(cpu);
  }
  sched_thread_put((uint32_t)tid, flags);
}
