#include <arch/arch.h>
#include <arch/x86_64/lapic.h>
#include <drivers/interrupts/timer.h>
#include <kernel/sched/sched.h>

static uint64_t tsc_base;
static uint64_t ns_mult;
static uint64_t tsc_fp;

static spinlock_t calib_lock = SPINLOCK_INIT;
static bool calibrated;

void sched_timer_calibrate(void)
{
  if (__atomic_load_n(&calibrated, __ATOMIC_ACQUIRE))
    return;
  uint64_t flags = spin_lock_irqsave(&calib_lock);
  if (!calibrated)
  {
    uint64_t hz = timer_tsc_hz();
    tsc_base = arch_read_timestamp();
    ns_mult = (1000000000ULL << 32) / hz;
    tsc_fp = (hz << 20) / 1000000000ULL;
    __atomic_store_n(&calibrated, true, __ATOMIC_RELEASE);
  }
  spin_unlock_irqrestore(&calib_lock, flags);
}

uint64_t sched_clock_ns(void)
{
  uint64_t d = arch_read_timestamp() - tsc_base;
  return (uint64_t)(((unsigned __int128)d * ns_mult) >> 32);
}

static uint64_t ns_to_tsc(uint64_t ns)
{
  return tsc_base + (uint64_t)(((unsigned __int128)ns * tsc_fp) >> 20);
}

bool sched_timer_hw_ready(void)
{
  return lapic_timer_mode() != 0;
}


static bool timer_before(const struct hrtimer *a, const struct hrtimer *b)
{
  return a->expires < b->expires || (a->expires == b->expires && a < b);
}

static struct hrtimer *timer_of(struct rb_node *n)
{
  return rb_entry(n, struct hrtimer, node);
}

static void hw_arm(struct hrtimer_base *b, uint64_t expires)
{
  int mode = lapic_timer_mode();
  if (!mode || !b->hw_enabled)
    return;
  b->hw_deadline = expires;
  b->hw_armed = true;
  if (mode == 2)
  {
    lapic_timer_set_tsc(ns_to_tsc(expires));
    return;
  }
  uint64_t now = sched_clock_ns();
  lapic_timer_set_ns(expires > now ? expires - now : 1);
}

void sched_timer_hw_enable(struct rq *rq)
{
  struct hrtimer_base *b = &rq->timers;
  uint64_t flags = spin_lock_irqsave(&b->lock);
  b->hw_enabled = true;
  if (b->first)
    hw_arm(b, timer_of(b->first)->expires);
  spin_unlock_irqrestore(&b->lock, flags);
}

static void base_remove(struct hrtimer_base *b, struct hrtimer *t)
{
  if (b->first == &t->node)
    b->first = rb_next(&t->node);
  rb_erase(&b->root, &t->node, NULL);
  t->queued = false;
}

void hrtimer_init(struct hrtimer *t, void (*fn)(struct hrtimer *))
{
  t->node.parent = t->node.left = t->node.right = NULL;
  t->expires = 0;
  t->fn = fn;
  t->arg = 0;
  t->arg2 = 0;
  t->cpu = 0;
  t->queued = false;
}

void hrtimer_cancel(struct hrtimer *t)
{
  uint64_t flags = irq_save();
  int16_t cpu = __atomic_load_n(&t->cpu, __ATOMIC_ACQUIRE);
  struct hrtimer_base *b = &sched_rqs[cpu].timers;
  spin_lock(&b->lock);
  if (t->queued && t->cpu == cpu)
    base_remove(b, t);
  spin_unlock(&b->lock);
  irq_restore(flags);
}

void hrtimer_start(struct hrtimer *t, uint64_t expires)
{
  uint64_t flags = irq_save();
  uint32_t cpu = percpu_cpu_id();
  if (t->queued)
    hrtimer_cancel(t);
  struct hrtimer_base *b = &sched_rqs[cpu].timers;
  spin_lock(&b->lock);
  t->expires = expires;
  t->cpu = (int16_t)cpu;
  struct rb_node **link = &b->root.root;
  struct rb_node *parent = NULL;
  bool leftmost = true;
  while (*link)
  {
    parent = *link;
    if (timer_before(t, timer_of(parent)))
      link = &parent->left;
    else
    {
      link = &parent->right;
      leftmost = false;
    }
  }
  rb_link_node(&t->node, parent, link);
  rb_insert_fixup(&b->root, &t->node, NULL);
  t->queued = true;
  if (leftmost)
  {
    b->first = &t->node;
    if (!b->hw_armed || expires < b->hw_deadline)
      hw_arm(b, expires);
  }
  spin_unlock(&b->lock);
  irq_restore(flags);
}

bool hrtimer_pending(struct rq *rq)
{
  return __atomic_load_n(&rq->timers.first, __ATOMIC_RELAXED) != NULL;
}

void sched_timer_interrupt(void)
{
  struct rq *rq = this_rq();
  if (!rq->started)
    return;
  struct hrtimer_base *b = &rq->timers;
  for (;;)
  {
    uint64_t now = sched_clock_ns();
    spin_lock(&b->lock);
    struct rb_node *n = b->first;
    struct hrtimer *t = n ? timer_of(n) : NULL;
    if (!t || t->expires > now)
    {
      b->hw_armed = false;
      if (t)
        hw_arm(b, t->expires);
      spin_unlock(&b->lock);
      return;
    }
    base_remove(b, t);
    spin_unlock(&b->lock);
    t->fn(t);
  }
}

void sched_timer_init_rq(struct rq *rq)
{
  rq->timers.lock = (spinlock_t)SPINLOCK_INIT;
  rq->timers.root.root = NULL;
  rq->timers.first = NULL;
  rq->timers.hw_armed = false;
  rq->timers.hw_enabled = false;
  hrtimer_init(&rq->tick, fair_tick);
  rq->tick.arg = (uint64_t)(uintptr_t)rq;
  hrtimer_init(&rq->balance, sched_balance_timer);
  rq->balance.arg = (uint64_t)(uintptr_t)rq;
}
