#include <kernel/sched/sched.h>

static const uint16_t qos_weights[] = {256, 512, 768, 1024, 1536, 2048};

uint32_t sched_weight(uint8_t qos)
{
  return qos < sizeof(qos_weights) / sizeof(qos_weights[0])
             ? qos_weights[qos]
             : qos_weights[SCHED_QOS_DEFAULT];
}

uint32_t scheduler_qos_quantum(uint8_t qos)
{
  uint64_t slice = (uint64_t)SCHEDULER_SLICE_MS * sched_weight(qos) /
                   SCHED_NICE0_WEIGHT;
  return slice ? (uint32_t)slice : 1;
}

uint64_t sched_calc_delta_fair(uint64_t delta, uint64_t weight)
{
  return weight == SCHED_NICE0_WEIGHT ? delta
                                      : delta * SCHED_NICE0_WEIGHT / weight;
}

static inline int64_t vdiff(uint64_t a, uint64_t b)
{
  return (int64_t)(a - b);
}

static inline struct thread *rb_thread(const struct rb_node *n)
{
  return rb_entry(n, struct thread, rb);
}

static bool deadline_before(const struct thread *a, const struct thread *b)
{
  int64_t d = vdiff(a->virtual_deadline, b->virtual_deadline);
  return d < 0 || (d == 0 && a->id < b->id);
}

static void tree_recompute(struct rb_node *n)
{
  struct thread *t = rb_thread(n);
  int64_t m = (int64_t)t->virtual_runtime;
  if (n->left)
  {
    int64_t l = rb_thread(n->left)->rb_min_vruntime;
    if (l - m < 0)
      m = l;
  }
  if (n->right)
  {
    int64_t r = rb_thread(n->right)->rb_min_vruntime;
    if (r - m < 0)
      m = r;
  }
  t->rb_min_vruntime = m;
}

static void sums_add(struct rq *rq, const struct thread *t)
{
  rq->avg_vsum += vdiff(t->virtual_runtime, rq->min_vruntime) * (int64_t)t->weight;
  rq->avg_load += t->weight;
}

static void sums_sub(struct rq *rq, const struct thread *t)
{
  rq->avg_vsum -= vdiff(t->virtual_runtime, rq->min_vruntime) * (int64_t)t->weight;
  rq->avg_load -= t->weight;
}

static void tree_insert(struct rq *rq, struct thread *t)
{
  struct rb_node **link = &rq->tree.root;
  struct rb_node *parent = NULL;
  while (*link)
  {
    parent = *link;
    link = deadline_before(t, rb_thread(parent)) ? &parent->left
                                                  : &parent->right;
  }
  rb_link_node(&t->rb, parent, link);
  rb_insert_fixup(&rq->tree, &t->rb, tree_recompute);
  t->queued = true;
  rq->nr_queued++;
  sums_add(rq, t);
}

static void tree_erase(struct rq *rq, struct thread *t)
{
  sums_sub(rq, t);
  rb_erase(&rq->tree, &t->rb, tree_recompute);
  t->queued = false;
  rq->nr_queued--;
}

static void update_min_vruntime(struct rq *rq)
{
  uint64_t vr = 0;
  bool have = false;
  if (rq->curr_on_rq)
  {
    vr = rq->curr->virtual_runtime;
    have = true;
  }
  if (rq->tree.root)
  {
    uint64_t m = (uint64_t)rb_thread(rq->tree.root)->rb_min_vruntime;
    if (!have || vdiff(m, vr) < 0)
      vr = m;
    have = true;
  }
  if (have && vdiff(vr, rq->min_vruntime) > 0)
  {
    uint64_t delta = vr - rq->min_vruntime;
    rq->avg_vsum -= (int64_t)rq->avg_load * (int64_t)delta;
    rq->min_vruntime = vr;
  }
}

static uint64_t avg_vruntime(const struct rq *rq)
{
  int64_t avg = rq->avg_vsum;
  uint64_t load = rq->avg_load;
  if (rq->curr_on_rq)
  {
    avg += vdiff(rq->curr->virtual_runtime, rq->min_vruntime) *
           (int64_t)rq->curr->weight;
    load += rq->curr->weight;
  }
  if (load)
  {
    if (avg < 0)
      avg -= (int64_t)load - 1;
    avg /= (int64_t)load;
  }
  return rq->min_vruntime + (uint64_t)avg;
}

static bool vruntime_eligible(const struct rq *rq, uint64_t v)
{
  int64_t avg = rq->avg_vsum;
  uint64_t load = rq->avg_load;
  if (rq->curr_on_rq)
  {
    avg += vdiff(rq->curr->virtual_runtime, rq->min_vruntime) *
           (int64_t)rq->curr->weight;
    load += rq->curr->weight;
  }
  return avg >= vdiff(v, rq->min_vruntime) * (int64_t)load;
}

static void update_lag(const struct rq *rq, struct thread *t)
{
  uint64_t vslice = sched_calc_delta_fair(SCHED_SLICE_NS, t->weight);
  int64_t limit = (int64_t)(2 * vslice);
  int64_t lag = vdiff(avg_vruntime(rq), t->virtual_runtime);
  if (lag > limit)
    lag = limit;
  if (lag < -limit)
    lag = -limit;
  t->vlag = lag;
}

static void place(const struct rq *rq, struct thread *t, int flags)
{
  uint64_t vslice = sched_calc_delta_fair(SCHED_SLICE_NS, t->weight);
  uint64_t v = avg_vruntime(rq);
  int64_t lag = 0;
  if (flags != ENQ_NEW && t->vlag)
  {
    lag = t->vlag;
    uint64_t load = rq->avg_load;
    if (rq->curr_on_rq)
      load += rq->curr->weight;
    if (load)
    {
      lag *= (int64_t)(load + t->weight);
      lag /= (int64_t)load;
    }
  }
  t->virtual_runtime = v - (uint64_t)lag;
  if (flags == ENQ_NEW)
    vslice /= 2;
  t->virtual_deadline = t->virtual_runtime + vslice;
}

void fair_init_rq(struct rq *rq)
{
  rq->tree.root = NULL;
  rq->nr_queued = 0;
  rq->nr_running = 0;
  rq->load = 0;
  rq->avg_vsum = 0;
  rq->avg_load = 0;
  rq->min_vruntime = 0;
  rq->curr_on_rq = false;
}

void fair_update_curr(struct rq *rq)
{
  uint64_t now = sched_clock_ns();
  struct thread *curr = rq->curr;
  if ((int64_t)(now - rq->exec_start) <= 0)
    return;
  uint64_t delta = now - rq->exec_start;
  rq->exec_start = now;
  if (!curr)
    return;
  if (curr->idle)
  {
    rq->idle_ns += delta;
    return;
  }
  curr->runtime_ns += delta;
  curr->runtime_ticks = curr->runtime_ns / NS_PER_MS;
  curr->virtual_runtime += sched_calc_delta_fair(delta, curr->weight);
  if (vdiff(curr->virtual_runtime, curr->virtual_deadline) >= 0)
  {
    curr->virtual_deadline =
        curr->virtual_runtime +
        sched_calc_delta_fair(SCHED_SLICE_NS, curr->weight);
    if (rq->nr_queued)
      __atomic_store_n(&rq->need_resched, 1, __ATOMIC_RELEASE);
  }
  if (rq->curr_on_rq)
    update_min_vruntime(rq);
}

void fair_enqueue(struct rq *rq, struct thread *t, int flags)
{
  t->weight = sched_weight(t->qos);
  place(rq, t, flags);
  t->state = THREAD_READY;
  __atomic_store_n(&t->rq_cpu, (int16_t)rq->cpu, __ATOMIC_RELEASE);
  rq->nr_running++;
  rq->load += t->weight;
  tree_insert(rq, t);
  update_min_vruntime(rq);
}

void fair_dequeue_queued(struct rq *rq, struct thread *t)
{
  update_lag(rq, t);
  tree_erase(rq, t);
  rq->nr_running--;
  rq->load -= t->weight;
  update_min_vruntime(rq);
}

void fair_dequeue_curr(struct rq *rq, struct thread *t)
{
  if (t->idle)
    return;
  update_lag(rq, t);
  rq->curr_on_rq = false;
  rq->nr_running--;
  rq->load -= t->weight;
  update_min_vruntime(rq);
}

void fair_put_prev(struct rq *rq, struct thread *t)
{
  rq->curr_on_rq = false;
  tree_insert(rq, t);
  update_min_vruntime(rq);
}

void fair_yield(struct thread *t)
{
  t->virtual_deadline += sched_calc_delta_fair(SCHED_SLICE_NS, t->weight);
}

static struct thread *pick_eevdf(const struct rq *rq)
{
  struct rb_node *node = rq->tree.root;
  struct thread *best = NULL;
  while (node)
  {
    struct rb_node *left = node->left;
    if (left &&
        vruntime_eligible(rq, (uint64_t)rb_thread(left)->rb_min_vruntime))
    {
      node = left;
      continue;
    }
    struct thread *t = rb_thread(node);
    if (vruntime_eligible(rq, t->virtual_runtime))
    {
      best = t;
      break;
    }
    node = node->right;
  }
  if (!best)
  {
    struct rb_node *first = rb_first(&rq->tree);
    if (first)
      best = rb_thread(first);
  }
  return best;
}

struct thread *fair_pick_next(struct rq *rq)
{
  struct thread *best = pick_eevdf(rq);
  if (!best)
    return NULL;
  tree_erase(rq, best);
  rq->curr = best;
  rq->curr_on_rq = true;
  update_min_vruntime(rq);
  return best;
}

bool fair_wants_preempt(struct rq *rq, struct thread *t)
{
  if (pick_eevdf(rq) != t)
    return false;
  struct thread *curr = rq->curr;
  if (rq->curr_on_rq && vruntime_eligible(rq, curr->virtual_runtime) &&
      !deadline_before(t, curr))
    return false;
  return true;
}

void fair_reweight_queued(struct rq *rq, struct thread *t, uint8_t qos)
{
  rq->load -= t->weight;
  tree_erase(rq, t);
  t->qos = qos;
  t->weight = sched_weight(qos);
  t->virtual_deadline = t->virtual_runtime +
                        sched_calc_delta_fair(SCHED_SLICE_NS, t->weight);
  rq->load += t->weight;
  tree_insert(rq, t);
  update_min_vruntime(rq);
}

void fair_arm_tick(struct rq *rq)
{
  struct thread *curr = rq->curr;
  if (!curr || curr->idle || !rq->nr_queued)
  {
    if (rq->tick.queued)
      hrtimer_cancel(&rq->tick);
    return;
  }
  int64_t rem = vdiff(curr->virtual_deadline, curr->virtual_runtime);
  uint64_t real = rem > 0 ? ((uint64_t)rem * curr->weight +
                             SCHED_NICE0_WEIGHT - 1) / SCHED_NICE0_WEIGHT
                          : 0;
  if (real < 50000)
    real = 50000;
  hrtimer_start(&rq->tick, rq->exec_start + real);
}

void fair_tick(struct hrtimer *timer)
{
  struct rq *rq = (struct rq *)(uintptr_t)timer->arg;
  uint64_t flags = irq_save();
  spin_lock(&rq->lock);
  if (rq->curr && !rq->curr->idle)
  {
    fair_update_curr(rq);
    fair_arm_tick(rq);
    if (rq->nr_queued)
      sched_kick_idle_for(rq);
  }
  spin_unlock(&rq->lock);
  irq_restore(flags);
}

struct thread *fair_find_movable(struct rq *src, uint32_t dst_cpu)
{
  for (struct rb_node *n = rb_first(&src->tree); n; n = rb_next(n))
  {
    struct thread *t = rb_thread(n);
    if (sched_eligible(t, dst_cpu))
      return t;
  }
  return NULL;
}
