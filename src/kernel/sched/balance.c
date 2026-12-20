#include <kernel/sched/sched.h>
#include <kernel/smp/smp.h>

static uint32_t cpu_count(void)
{
  uint32_t count = cpu_registered_count();
  return count > CPU_MAX_COUNT ? CPU_MAX_COUNT : count;
}

uint64_t sched_rq_load(const struct rq *rq)
{
  return __atomic_load_n(&rq->load, __ATOMIC_RELAXED);
}

uint32_t sched_select_cpu(const struct thread *t, uint32_t here)
{
  uint32_t best = CPU_MAX_COUNT;
  uint64_t best_load = UINT64_MAX;
  uint32_t count = cpu_count();
  for (uint32_t id = 0; id < count; id++)
  {
    const struct rq *rq = &sched_rqs[id];
    if (!rq->started || !sched_eligible(t, id))
      continue;
    uint64_t load = sched_rq_load(rq);
    if (load < best_load)
    {
      best = id;
      best_load = load;
    }
  }
  if (best == CPU_MAX_COUNT)
  {
    if (sched_eligible(t, here))
      return here;
    if (sched_cpu0_funnel && t->kernel_only)
      return 0;
    return t->affinity >= 0 ? (uint32_t)t->affinity : here;
  }
  int16_t last = t->last_cpu;
  if (last >= 0 && (uint32_t)last < count && (uint32_t)last != best &&
      sched_rqs[last].started && sched_eligible(t, (uint32_t)last) &&
      sched_rq_load(&sched_rqs[last]) < best_load + sched_weight(t->qos))
    return (uint32_t)last;
  return best;
}

static bool pull_from(struct rq *dst, struct rq *src, bool idle)
{
  if (!spin_trylock(&src->lock))
    return false;
  bool moved = false;
  struct thread *t = src->nr_queued ? fair_find_movable(src, dst->cpu) : NULL;
  if (t && (idle || src->load >= dst->load + 2ULL * t->weight))
  {
    fair_update_curr(src);
    fair_dequeue_queued(src, t);
    fair_enqueue(dst, t, ENQ_MIGRATE);
    t->migrations++;
    moved = true;
  }
  spin_unlock(&src->lock);
  return moved;
}

bool sched_pull_one(struct rq *dst)
{
  bool idle = dst->curr == NULL || dst->curr->idle;
  uint32_t count = cpu_count();
  uint32_t busiest = CPU_MAX_COUNT;
  uint64_t busiest_load = 0;
  for (uint32_t id = 0; id < count; id++)
  {
    struct rq *src = &sched_rqs[id];
    if (id == dst->cpu || !src->started ||
        !__atomic_load_n(&src->nr_queued, __ATOMIC_RELAXED))
      continue;
    uint64_t load = sched_rq_load(src);
    if (busiest == CPU_MAX_COUNT || load > busiest_load)
    {
      busiest = id;
      busiest_load = load;
    }
  }
  if (busiest == CPU_MAX_COUNT)
    return false;
  if (pull_from(dst, &sched_rqs[busiest], idle))
    return true;
  for (uint32_t id = 0; id < count; id++)
  {
    struct rq *src = &sched_rqs[id];
    if (id == dst->cpu || id == busiest || !src->started ||
        !__atomic_load_n(&src->nr_queued, __ATOMIC_RELAXED))
      continue;
    if (pull_from(dst, src, idle))
      return true;
  }
  return false;
}

void sched_balance_arm(struct rq *rq)
{
  if (rq->balance.queued)
    return;
  hrtimer_start(&rq->balance,
                sched_clock_ns() + SCHED_BALANCE_NS + rq->cpu * NS_PER_MS);
}

void sched_balance_timer(struct hrtimer *timer)
{
  struct rq *rq = (struct rq *)(uintptr_t)timer->arg;
  uint64_t flags = irq_save();
  spin_lock(&rq->lock);
  if (rq->curr && !rq->curr->idle)
  {
    fair_update_curr(rq);
    if (sched_pull_one(rq))
      fair_arm_tick(rq);
    spin_unlock(&rq->lock);
    sched_balance_arm(rq);
  }
  else
  {
    spin_unlock(&rq->lock);
  }
  irq_restore(flags);
}

void sched_kick_idle_for(struct rq *rq)
{
  uint32_t mask = sched_idle_mask() & ~(1U << rq->cpu);
  if (!mask)
    return;
  smp_reschedule_cpu((uint32_t)__builtin_ctz(mask));
}
