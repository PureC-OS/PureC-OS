#include <arch/arch.h>
#include <arch/x86_64/boot/boot_options.h>
#include <arch/x86_64/fpu/include/fpu.h>
#include <arch/x86_64/gdt/include/gdt.h>
#include <arch/x86_64/idt/include/idt.h>
#include <arch/x86_64/lapic.h>
#include <kernel/diagnostics/klog.h>
#include <kernel/diagnostics/ksym.h>
#include <kernel/postmortem/bugcheck.h>
#include <kernel/sched/sched.h>
#include <kernel/smp/smp.h>
#include <lib/string.h>
#include <mm/vmm.h>

_Static_assert(sizeof(struct thread) <= 4096,
               "thread node must fit in a single PMM page");

struct rq sched_rqs[CPU_MAX_COUNT];
bool sched_cpu0_funnel;
static struct thread idle_threads[CPU_MAX_COUNT];
static uint32_t active_mask;
static uint32_t idle_mask;

void sched_cpu_idle_mask_set(uint32_t cpu, bool idle)
{
  if (idle)
    __atomic_fetch_or(&idle_mask, 1U << cpu, __ATOMIC_RELAXED);
  else
    __atomic_fetch_and(&idle_mask, ~(1U << cpu), __ATOMIC_RELAXED);
}

uint32_t sched_idle_mask(void)
{
  return __atomic_load_n(&idle_mask, __ATOMIC_RELAXED);
}

bool sched_eligible(const struct thread *t, uint32_t id)
{
  if (sched_cpu0_funnel && t->kernel_only)
    return id == 0;
  return t->affinity < 0 || t->affinity == (int16_t)id;
}

/* rq_cpu меняют только под замком старого И нового rq, так что цикл с перепроверкой достаточен */
struct rq *sched_rq_lock_thread(struct thread *t)
{
  for (;;)
  {
    int16_t cpu = __atomic_load_n(&t->rq_cpu, __ATOMIC_ACQUIRE);
    struct rq *rq = &sched_rqs[cpu];
    spin_lock(&rq->lock);
    if (t->rq_cpu == cpu)
      return rq;
    spin_unlock(&rq->lock);
    arch_cpu_relax();
  }
}

void sched_kick(uint32_t cpu)
{
  if (cpu != percpu_cpu_id())
    smp_reschedule_cpu(cpu);
}

static void enqueue_locked(struct rq *rq, struct thread *t, int flags,
                           bool *kick)
{
  fair_update_curr(rq);
  fair_enqueue(rq, t, flags);
  bool resched = true;
  if (rq->curr && !rq->curr->idle)
    resched = fair_wants_preempt(rq, t);
  if (resched)
    __atomic_store_n(&rq->need_resched, 1, __ATOMIC_RELEASE);
  bool busy = rq->curr && !rq->curr->idle;
  if (rq->cpu == percpu_cpu_id())
  {
    if (busy && !rq->tick.queued)
      fair_arm_tick(rq);
    *kick = false;
  }
  else
  {
    *kick = resched || (busy && !rq->tick.queued);
  }
}

void sched_enqueue_on(uint32_t cpu, struct thread *t, int flags)
{
  uint64_t irq = irq_save();
  struct rq *rq = &sched_rqs[cpu];
  bool kick;
  spin_lock(&rq->lock);
  enqueue_locked(rq, t, flags, &kick);
  spin_unlock(&rq->lock);
  if (kick)
    smp_reschedule_cpu(cpu);
  irq_restore(irq);
}

/*
 * Будим под замком rq, к которому поток прикреплён. Если решили положить
 * на другой CPU — переписываем rq_cpu, отпускаем и берём чужой замок, два
 * замка сразу не держим. Второй будильщик за это время увидит WAKING и
 * просто выставит wake_pending.
 */
void sched_wake(struct thread *t, bool from_timer, uint64_t seq)
{
  uint64_t irq = irq_save();
  struct rq *rq = sched_rq_lock_thread(t);
  enum thread_state st = t->state;
  if (st == THREAD_BLOCKED && (!from_timer || t->sleep_seq == seq))
  {
    if (!from_timer)
    {
      if (t->sleeping)
        t->wake_pending = true;
      if (t->sleep_timer.queued)
        hrtimer_cancel(&t->sleep_timer);
    }
    uint32_t target = sched_select_cpu(t, percpu_cpu_id());
    if (target == rq->cpu)
    {
      bool kick;
      enqueue_locked(rq, t, ENQ_WAKE, &kick);
      spin_unlock(&rq->lock);
      if (kick)
        smp_reschedule_cpu(target);
    }
    else
    {
      t->state = THREAD_WAKING;
      __atomic_store_n(&t->rq_cpu, (int16_t)target, __ATOMIC_RELEASE);
      spin_unlock(&rq->lock);
      sched_enqueue_on(target, t, ENQ_WAKE);
    }
  }
  else
  {
    bool poke = false;
    if (!from_timer && st != THREAD_BLOCKED && st != THREAD_TERMINATED)
    {
      t->wake_pending = true;
      poke = st == THREAD_RUNNING && rq->curr == t &&
             rq->cpu != percpu_cpu_id();
    }
    uint32_t cpu = rq->cpu;
    spin_unlock(&rq->lock);
    if (poke)
      smp_reschedule_cpu(cpu);
  }
  irq_restore(irq);
}

static bool kernel_text_address_valid(uint64_t address)
{
  return address >= 0xffffffff80000000ULL;
}

static bool thread_stack_valid(const struct thread *thread)
{
  if (!thread || (thread->rsp & 0x7ULL) || thread->rsp < 0xffff800000000000ULL)
    return false;
  if (thread->idle)
    return true;
  if (!thread->kstack)
    return false;
  uint64_t base = (uint64_t)(uintptr_t)thread->kstack;
  return thread->rsp >= base + 64 && thread->rsp < base + SCHEDULER_STACK_SIZE;
}

static void validate_switch_target(const struct thread *next)
{
  if (!next)
    BUGCHECK(BUGCHECK_SCHED_NULL_NEXT_THREAD, "scheduler picked a null thread");
  if (!thread_stack_valid(next))
    BUGCHECK(BUGCHECK_SCHED_BAD_SWITCH_STACK, "switch target has a bad RSP");
  if (!kernel_text_address_valid(((uint64_t *)next->rsp)[6]))
    BUGCHECK(BUGCHECK_SCHED_BAD_SWITCH_RETURN, "switch target has a bad return address");
}

static void write_fs_base(uint64_t value)
{
  arch_set_tls_base(value);
}

void scheduler_set_fs_base(uint64_t base)
{
  struct thread *t = scheduler_current_thread();
  if (!t)
    return;
  uint64_t flags = irq_save();
  t->fs_base = base;
  write_fs_base(base);
  irq_restore(flags);
}

/*
 * Замок rq переезжает через scheduler_asm_switch: берём его в __schedule
 * на старом потоке, отпускаем тут, уже на стеке нового. Пока мы его
 * держим, никто другой не подберёт prev с недосохранённым rsp.
 */
void sched_finish_switch(void)
{
  struct rq *rq = this_rq();
  struct thread *incoming = rq->curr;
  if (incoming && incoming->user_mode)
    write_fs_base(incoming->fs_base);
  struct thread *prev = rq->previous;
  struct thread *mig = rq->migrate_prev;
  int mcpu = rq->migrate_cpu;
  bool dead = false;
  rq->previous = NULL;
  rq->migrate_prev = NULL;
  if (prev)
  {
    dead = prev->state == THREAD_TERMINATED && !prev->idle;
    __atomic_store_n(&prev->running_cpu, -1, __ATOMIC_RELEASE);
  }
  spin_unlock(&rq->lock);
  if (mig)
    sched_enqueue_on((uint32_t)mcpu, mig, ENQ_MIGRATE);
  if (dead)
    sched_thread_reap(prev);
}

void sched_thread_trampoline(void)
{
  sched_finish_switch();
  struct thread *self = scheduler_current_thread();
  if (!self->user_mode)
    arch_irq_enable();
  self->entry(self->arg);
  scheduler_exit();
  __builtin_unreachable();
}

uint64_t sched_create_initial_stack(struct thread *thread)
{
  uint64_t *sp = (uint64_t *)(thread->kstack + SCHEDULER_STACK_SIZE);
  *--sp = 0;
  *--sp = (uint64_t)sched_thread_trampoline;
  for (unsigned i = 0; i < 6; i++)
    *--sp = 0;
  return (uint64_t)sp;
}

static void __schedule(struct rq *rq, bool yield)
{
  uint32_t id = rq->cpu;
  struct thread *prev = rq->curr;
  fair_update_curr(rq);
  __atomic_store_n(&rq->need_resched, 0, __ATOMIC_RELEASE);
  if (prev->state == THREAD_RUNNING)
  {
    prev->state = THREAD_READY;
    if (!prev->idle)
    {
      uint32_t target = sched_eligible(prev, id) ? id : sched_select_cpu(prev, id);
      if (target != id)
      {
        fair_dequeue_curr(rq, prev);
        prev->state = THREAD_WAKING;
        __atomic_store_n(&prev->rq_cpu, (int16_t)target, __ATOMIC_RELEASE);
        rq->migrate_prev = prev;
        rq->migrate_cpu = (int)target;
      }
      else
      {
        if (yield)
          fair_yield(prev);
        fair_put_prev(rq, prev);
      }
    }
  }
  struct thread *next = fair_pick_next(rq);
  if (!next)
  {
    rq->curr = rq->idle;
    rq->curr_on_rq = false;
    if (sched_pull_one(rq))
      next = fair_pick_next(rq);
    if (!next)
    {
      next = rq->idle;
      rq->curr = next;
      rq->curr_on_rq = false;
    }
  }
  sched_cpu_idle_mask_set(id, next->idle);
  if (next == prev)
  {
    prev->state = THREAD_RUNNING;
    fair_arm_tick(rq);
    if (!next->idle)
      sched_balance_arm(rq);
    spin_unlock(&rq->lock);
    return;
  }
  prev->last_cpu = (int16_t)id;
  next->state = THREAD_RUNNING;
  next->last_cpu = (int16_t)id;
  if (next->cpu_mask && !(next->cpu_mask & (1U << id)))
    next->migrations++;
  next->cpu_mask |= 1U << id;
  __atomic_store_n(&next->running_cpu, (int16_t)id, __ATOMIC_RELEASE);
  rq->previous = prev;
  fair_arm_tick(rq);
  if (!next->idle)
    sched_balance_arm(rq);
  percpu_set_current(id, next);
  prev->preempt_saved = rq->preempt_depth;
  rq->preempt_depth = next->preempt_saved;
  validate_switch_target(next);
  fpu_save(prev->fpu_state);
  gdt_set_kernel_stack(
      (uint64_t)(uintptr_t)(next->kstack + SCHEDULER_STACK_SIZE));
  vmm_switch_address_space(next->address_space);
  fpu_restore(next->fpu_state);
  scheduler_asm_switch(&prev->rsp, &next->rsp);
  sched_finish_switch();
}

void sched_schedule(bool yield)
{
  uint64_t flags = irq_save();
  struct rq *rq = this_rq();
  if (!rq->initialized)
  {
    irq_restore(flags);
    return;
  }
  spin_lock(&rq->lock);
  __schedule(rq, yield);
  irq_restore(flags);
}

void scheduler_yield(void)
{
  uint64_t flags = irq_save();
  struct rq *rq = this_rq();
  if (!rq->initialized)
  {
    irq_restore(flags);
    return;
  }
  if (rq->preempt_depth)
  {
    __atomic_store_n(&rq->need_resched, 1, __ATOMIC_RELEASE);
    irq_restore(flags);
    return;
  }
  spin_lock(&rq->lock);
  __schedule(rq, true);
  irq_restore(flags);
}

void scheduler_resched_check(void)
{
  struct rq *rq = this_rq();
  if (__atomic_load_n(&rq->need_resched, __ATOMIC_ACQUIRE) && rq->started &&
      !rq->preempt_depth)
    sched_schedule(false);
}

bool scheduler_preempt_disable(void)
{
  uint64_t flags = irq_save();
  struct rq *rq = this_rq();
  if (!rq->initialized || !rq->started)
  {
    irq_restore(flags);
    return false;
  }
  rq->preempt_depth++;
  irq_restore(flags);
  return true;
}

void scheduler_preempt_enable(void)
{
  uint64_t flags = irq_save();
  struct rq *rq = this_rq();
  if (!rq->initialized)
  {
    irq_restore(flags);
    return;
  }
  if (!rq->preempt_depth)
  {
    irq_restore(flags);
    BUGCHECK(BUGCHECK_SCHED_UNBALANCED_PREEMPT, "unbalanced preempt enable");
  }
  rq->preempt_depth--;
  bool resched = rq->preempt_depth == 0 && rq->started &&
                 __atomic_load_n(&rq->need_resched, __ATOMIC_ACQUIRE);
  irq_restore(flags);
  if (resched)
    sched_schedule(false);
}

static void warn_sleep_with_preempt_off(void)
{
  static volatile bool busy;
  static uint32_t reported;
  if (reported >= 16 || __atomic_exchange_n(&busy, true, __ATOMIC_ACQUIRE))
    return;
  reported++;
  klog(KLOG_WARN, "sched: blocking with preemption disabled");
  uintptr_t *frame = (uintptr_t *)__builtin_frame_address(0);
  for (int i = 0; i < 4; i++)
  {
    if ((uintptr_t)frame < 0xffff800000000000ULL || ((uintptr_t)frame & 7))
      break;
    uintptr_t next = frame[0];
    uint64_t addr = frame[1];
    const char *name = 0;
    uint64_t off = 0;
    if (addr >= 0xffffffff80000000ULL && ksym_resolve(addr, &name, &off))
      klogf(KLOG_WARN, "  caller #%d [<%016llx>] %s+0x%llx", i,
            (unsigned long long)addr, name, (unsigned long long)off);
    if (next <= (uintptr_t)frame)
      break;
    frame = (uintptr_t *)next;
  }
  __atomic_store_n(&busy, false, __ATOMIC_RELEASE);
}

/*
 * Общий путь сна. wake_pending проверяем под замком rq — так будильщик,
 * который берёт тот же замок, не может проскочить между проверкой и сном.
 */
static void block_common(uint64_t timeout_ms, bool sleeping)
{
  uint64_t flags = irq_save();
  struct rq *rq = this_rq();
  if (!rq->initialized)
  {
    irq_restore(flags);
    return;
  }
  if (rq->preempt_depth)
    warn_sleep_with_preempt_off();
  spin_lock(&rq->lock);
  struct thread *t = rq->curr;
  if (t->idle || (!sleeping && t->wake_pending))
  {
    if (!t->idle)
      t->wake_pending = false;
    spin_unlock(&rq->lock);
    irq_restore(flags);
    return;
  }
  fair_update_curr(rq);
  t->sleeping = sleeping;
  fair_dequeue_curr(rq, t);
  t->state = THREAD_BLOCKED;
  uint64_t seq = ++t->sleep_seq;
  if (timeout_ms)
  {
    t->sleep_timer.arg = t->id;
    t->sleep_timer.arg2 = seq;
    uint64_t ns = timeout_ms > UINT64_MAX / NS_PER_MS / 2
                      ? UINT64_MAX / 2
                      : timeout_ms * NS_PER_MS;
    hrtimer_start(&t->sleep_timer, sched_clock_ns() + ns);
  }
  __schedule(rq, false);
  if (!sleeping)
    __atomic_store_n(&t->wake_pending, false, __ATOMIC_RELEASE);
  irq_restore(flags);
}

void scheduler_sleep(uint32_t milliseconds)
{
  if (!milliseconds)
  {
    scheduler_yield();
    return;
  }
  block_common(milliseconds, true);
}

void scheduler_prepare_wait(void)
{
  struct thread *t = scheduler_current_thread();
  if (t)
    __atomic_store_n(&t->wake_pending, false, __ATOMIC_RELEASE);
}

void scheduler_block(void)
{
  block_common(0, false);
}

void scheduler_block_timeout(uint32_t milliseconds)
{
  block_common(milliseconds, false);
}

void scheduler_exit(void)
{
  (void)irq_save();
  struct rq *rq = this_rq();
  spin_lock(&rq->lock);
  struct thread *t = rq->curr;
  if (t->idle)
    BUGCHECK(BUGCHECK_SCHED_IDLE_EXITED, "idle thread tried to exit");
  fair_update_curr(rq);
  fair_dequeue_curr(rq, t);
  t->state = THREAD_TERMINATED;
  __schedule(rq, false);
  BUGCHECK(BUGCHECK_SCHED_DEAD_THREAD_RESUMED, "terminated thread resumed");
}

void scheduler_on_timer_interrupt(void)
{
  sched_timer_interrupt();
}

void scheduler_on_reschedule_interrupt(void)
{
  struct rq *rq = this_rq();
  if (!rq->started)
    return;
  uint64_t flags = irq_save();
  spin_lock(&rq->lock);
  if (rq->curr->idle)
    __atomic_store_n(&rq->need_resched, 1, __ATOMIC_RELEASE);
  else if (rq->nr_queued && !rq->tick.queued)
    fair_arm_tick(rq);
  spin_unlock(&rq->lock);
  irq_restore(flags);
}

void scheduler_irq_exit(void)
{
  scheduler_resched_check();
}

struct thread *scheduler_current_thread(void)
{
  return percpu_current();
}

int scheduler_current_tid(void)
{
  struct thread *t = scheduler_current_thread();
  return t ? (int)t->id : -1;
}

uint32_t scheduler_active_mask(void)
{
  return __atomic_load_n(&active_mask, __ATOMIC_ACQUIRE);
}

bool scheduler_is_running(void)
{
  return this_rq()->started;
}

int scheduler_get_core_count(void)
{
  uint32_t mask = scheduler_active_mask();
  int count = 0;
  for (; mask; mask >>= 1)
    count += (int)(mask & 1U);
  return count;
}

static uint64_t rq_idle_ns(const struct rq *rq, uint64_t now)
{
  uint64_t idle = rq->idle_ns;
  const struct thread *curr = rq->curr;
  if (curr && curr->idle && now > rq->exec_start)
    idle += now - rq->exec_start;
  return idle;
}

uint64_t scheduler_total_ticks(void)
{
  uint64_t now = sched_clock_ns();
  uint64_t total = 0;
  for (unsigned i = 0; i < CPU_MAX_COUNT; i++)
    if (sched_rqs[i].started && now > sched_rqs[i].start_ns)
      total += (now - sched_rqs[i].start_ns) / NS_PER_MS;
  return total;
}

uint64_t scheduler_idle_ticks(void)
{
  uint64_t now = sched_clock_ns();
  uint64_t total = 0;
  for (unsigned i = 0; i < CPU_MAX_COUNT; i++)
    if (sched_rqs[i].started)
      total += rq_idle_ns(&sched_rqs[i], now) / NS_PER_MS;
  return total;
}

bool scheduler_cpu_ticks(uint32_t id, uint64_t *total, uint64_t *idle)
{
  if (id >= CPU_MAX_COUNT)
    return false;
  const struct rq *rq = &sched_rqs[id];
  uint64_t now = sched_clock_ns();
  if (total)
    *total = rq->started && now > rq->start_ns
                 ? (now - rq->start_ns) / NS_PER_MS
                 : 0;
  if (idle)
    *idle = rq->started ? rq_idle_ns(rq, now) / NS_PER_MS : 0;
  return true;
}

void scheduler_init_cpu(void)
{
  uint32_t id = percpu_cpu_id();
  if (id >= CPU_MAX_COUNT)
    BUGCHECK(BUGCHECK_SCHED_NO_PERCPU_AREA, "CPU has no per-cpu area");
  struct rq *rq = &sched_rqs[id];
  if (rq->initialized)
    return;
  sched_timer_calibrate();
  rq->cpu = id;
  rq->lock = (spinlock_t)SPINLOCK_INIT;
  fair_init_rq(rq);
  sched_timer_init_rq(rq);
  struct thread *idle = &idle_threads[id];
  memset(idle, 0, sizeof(*idle));
  idle->idle = true;
  idle->state = THREAD_RUNNING;
  idle->rq_cpu = (int16_t)id;
  idle->last_cpu = (int16_t)id;
  idle->running_cpu = (int16_t)id;
  idle->affinity = (int16_t)id;
  idle->qos = SCHED_QOS_IDLE;
  idle->weight = sched_weight(SCHED_QOS_IDLE);
  idle->address_space = vmm_kernel_address_space();
  strncpy(idle->name, "idle", sizeof(idle->name) - 1);
  fpu_thread_init(idle->fpu_state);
  rq->idle = idle;
  rq->curr = idle;
  percpu_set_current(id, idle);
  rq->start_ns = rq->exec_start = sched_clock_ns();
  rq->initialized = true;
}

void scheduler_init(void)
{
  if (percpu_cpu_id() != 0 || this_rq()->initialized)
    return;
  sched_cpu0_funnel = boot_syscalls_cpu0();
  for (uint32_t i = 0; i < CPU_MAX_COUNT; i++)
    sched_rqs[i].cpu = i;
  sched_thread_init();
  scheduler_init_cpu();
  klogf(KLOG_OK, "sched: EEVDF per-CPU runqueues, hrtimers (%s), syscalls %s",
        sched_timer_hw_ready()
            ? (lapic_timer_mode() == 2 ? "TSC-deadline" : "one-shot")
            : "PIT fallback",
        sched_cpu0_funnel ? "on CPU0 only (syscalls=cpu0)"
                          : "on the calling CPU");
}

void scheduler_start(void)
{
  uint64_t flags = irq_save();
  struct rq *rq = this_rq();
  spin_lock(&rq->lock);
  rq->started = true;
  rq->exec_start = sched_clock_ns();
  spin_unlock(&rq->lock);
  __atomic_fetch_or(&active_mask, 1U << rq->cpu, __ATOMIC_RELEASE);
  irq_restore(flags);
  bool hw = arch_local_timer_start();
  if (hw)
    sched_timer_hw_enable(rq);
  if (rq->cpu == 0)
  {
    if (hw)
      idt_mask_irq(0);
    smp_release_scheduler();
  }
  sched_schedule(false);
}

void scheduler_idle_loop(void)
{
  for (;;)
  {
    arch_irq_disable();
    sched_schedule(false);
    struct rq *rq = this_rq();
    if (__atomic_load_n(&rq->need_resched, __ATOMIC_ACQUIRE))
      continue;
    bool deep = rq->cpu != 0 && !boot_nohz_off() && !hrtimer_pending(rq);
    arch_cpu_idle_state(rq->cpu, deep);
  }
}

void scheduler_enter_kernel(void)
{
  if (!sched_cpu0_funnel)
    return;
  struct thread *t = scheduler_current_thread();
  if (!t || !t->user_mode)
    return;
  uint64_t flags = irq_save();
  struct rq *rq = this_rq();
  spin_lock(&rq->lock);
  t->kernel_only = true;
  spin_unlock(&rq->lock);
  if (rq->cpu != 0)
  {
    smp_reschedule_cpu(0);
    scheduler_yield();
  }
  irq_restore(flags);
}

void scheduler_leave_kernel(void)
{
  if (!sched_cpu0_funnel)
    return;
  struct thread *t = scheduler_current_thread();
  if (!t || !t->user_mode)
    return;
  uint64_t flags = irq_save();
  struct rq *rq = this_rq();
  uint32_t here = rq->cpu;
  spin_lock(&rq->lock);
  t->kernel_only = false;
  if (t->affinity == -1 || t->affinity_auto)
  {
    uint32_t target = here;
    uint64_t target_load = sched_rq_load(rq);
    uint32_t count = cpu_registered_count();
    for (uint32_t id = 0; id < count && id < CPU_MAX_COUNT; id++)
    {
      if (id == here || !sched_rqs[id].started)
        continue;
      uint64_t load = sched_rq_load(&sched_rqs[id]);
      if (load < target_load)
      {
        target = id;
        target_load = load;
      }
    }
    t->affinity = target != here ? (int16_t)target : (int16_t)-1;
    t->affinity_auto = target != here;
  }
  bool must_move = !sched_eligible(t, here);
  spin_unlock(&rq->lock);
  if (must_move)
    scheduler_yield();
  irq_restore(flags);
}
