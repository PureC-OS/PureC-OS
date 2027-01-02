#include "evfd.h"
#include "../../drivers/interrupts/timer.h"
#include "../../lib/string.h"
#include "../../mm/kmalloc.h"
#include "../process/fdtable.h"
#include "../process/ofd.h"
#include "../process/scheduler.h"
#include "../process/signal.h"
#include "../sync/mutex.h"
#include "../sync/waitqueue.h"
#include <uapi/kernel/errno.h>
#include <uapi/kernel/fd.h>
#include <uapi/kernel/signal.h>

#define EVOBJ_MAX 4096
#define EPOLL_WATCH_INITIAL 16
#define EPOLL_PROBE_INLINE 16
#define EPOLL_DEPTH_MAX 2
#define EVFD_COUNTER_MAX 0xFFFFFFFFFFFFFFFEULL

enum evobj_type
{
  EVOBJ_FREE = 0,
  EVOBJ_EVENT,
  EVOBJ_TIMER,
  EVOBJ_EPOLL,
  EVOBJ_SIGNAL
};

struct epoll_watch
{
  bool used;
  bool disabled;
  int32_t fd;
  int32_t ofd;
  uint32_t events;
  uint32_t last;
  uint64_t last_generation;
  uint64_t data;
  uint64_t serial;
};

struct epoll_probe
{
  struct epoll_watch watch;
  uint32_t slot;
  uint32_t ready;
  uint64_t generation;
  bool dead;
  bool fired;
  bool skipped;
};

struct evobj
{
  uint8_t type;
  bool semaphore;
  bool armed;
  uint64_t counter;
  uint64_t interval_ms;
  uint64_t expire_ms;
  uint64_t pending;
  uint64_t generation;
  uint64_t signal_mask;
  struct epoll_watch *watches;
  uint32_t watch_capacity;
  uint32_t watch_cursor;
  uint64_t watch_serial;
};

static mutex_t ev_mutex;
static struct evobj objects[EVOBJ_MAX];
static struct wait_queue ev_waits[EVOBJ_MAX];

static void ev_wake(int32_t id)
{
  wait_queue_wake_all(&ev_waits[id]);
}

static struct evobj *object_get(int32_t id, uint8_t type)
{
  if (id < 0 || id >= EVOBJ_MAX || objects[id].type != type)
    return 0;
  return &objects[id];
}

static int32_t object_allocate(uint8_t type)
{
  for (int32_t i = 0; i < EVOBJ_MAX; i++)
  {
    if (objects[i].type != EVOBJ_FREE)
      continue;
    memset(&objects[i], 0, sizeof(objects[i]));
    objects[i].type = type;
    return i;
  }
  return -KERR_NFILE;
}

static uint64_t timespec_to_ms(const struct kernel_timespec *spec)
{
  if (spec->seconds < 0 || spec->nanoseconds < 0)
    return 0;
  uint64_t ms = (uint64_t)spec->seconds * 1000ULL;
  ms += ((uint64_t)spec->nanoseconds + 999999ULL) / 1000000ULL;
  return ms;
}

static void ms_to_timespec(uint64_t ms, struct kernel_timespec *spec)
{
  spec->seconds = (int64_t)(ms / 1000ULL);
  spec->nanoseconds = (int64_t)(ms % 1000ULL) * 1000000LL;
}

int32_t evfd_eventfd_create(uint64_t initial, uint32_t flags)
{
  if (initial > EVFD_COUNTER_MAX)
    return -KERR_INVAL;
  mutex_lock(&ev_mutex);
  int32_t id = object_allocate(EVOBJ_EVENT);
  if (id >= 0)
  {
    objects[id].counter = initial;
    objects[id].semaphore = (flags & EVFD_SEMAPHORE) != 0;
  }
  mutex_unlock(&ev_mutex);
  return id;
}

int32_t evfd_timerfd_create(int32_t clock_id)
{
  if (clock_id != 0 && clock_id != 1 && clock_id != 7)
    return -KERR_INVAL;
  mutex_lock(&ev_mutex);
  int32_t id = object_allocate(EVOBJ_TIMER);
  mutex_unlock(&ev_mutex);
  return id;
}

int32_t evfd_epoll_create(void)
{
  mutex_lock(&ev_mutex);
  int32_t id = object_allocate(EVOBJ_EPOLL);
  mutex_unlock(&ev_mutex);
  return id;
}

int32_t evfd_signalfd_create(uint64_t mask)
{
  mutex_lock(&ev_mutex);
  int32_t id = object_allocate(EVOBJ_SIGNAL);
  if (id >= 0)
    objects[id].signal_mask = mask;
  mutex_unlock(&ev_mutex);
  return id;
}

int32_t evfd_signalfd_set(int32_t id, uint64_t mask)
{
  mutex_lock(&ev_mutex);
  struct evobj *object = object_get(id, EVOBJ_SIGNAL);
  if (object)
    object->signal_mask = mask;
  mutex_unlock(&ev_mutex);
  if (!object)
    return -KERR_INVAL;
  wait_queue_wake_all(signal_wait_queue());
  return 0;
}

void evfd_release(int32_t id)
{
  mutex_lock(&ev_mutex);
  if (id >= 0 && id < EVOBJ_MAX && objects[id].type != EVOBJ_FREE)
  {
    kfree(objects[id].watches);
    memset(&objects[id], 0, sizeof(objects[id]));
    ev_wake(id);
  }
  mutex_unlock(&ev_mutex);
}

static void timer_update(struct evobj *timer)
{
  if (!timer->armed)
    return;
  uint64_t now = timer_ticks();
  if (now < timer->expire_ms)
    return;
  if (timer->interval_ms)
  {
    uint64_t count = 1 + (now - timer->expire_ms) / timer->interval_ms;
    timer->pending += count;
    timer->generation += count;
    timer->expire_ms += count * timer->interval_ms;
  }
  else
  {
    timer->pending++;
    timer->generation++;
    timer->armed = false;
  }
}

static bool signalfd_mask(int32_t id, uint64_t *mask)
{
  mutex_lock(&ev_mutex);
  struct evobj *object = object_get(id, EVOBJ_SIGNAL);
  if (object)
    *mask = object->signal_mask;
  mutex_unlock(&ev_mutex);
  return object != 0;
}

static int32_t signalfd_read(int32_t id, void *buffer, uint32_t count,
                             bool nonblock)
{
  struct ksignalfd_siginfo info;
  uint32_t slots = count / sizeof(info);
  if (!slots)
    return -KERR_INVAL;
  for (;;)
  {
    struct wait_entry entry;
    wait_entry_init(&entry);
    wait_queue_add(signal_wait_queue(), &entry);
    uint64_t mask = 0;
    uint32_t done = 0;
    int32_t result = 0;
    if (!signalfd_mask(id, &mask))
      result = -KERR_BADF;
    while (!result && done < slots)
    {
      int32_t sig = signal_take(mask);
      if (!sig)
        break;
      memset(&info, 0, sizeof(info));
      info.signo = (uint32_t)sig;
      memcpy((uint8_t *)buffer + done * sizeof(info), &info, sizeof(info));
      done++;
    }
    if (done)
      result = (int32_t)(done * sizeof(info));
    else if (!result && nonblock)
      result = -KERR_AGAIN;
    else if (!result && signal_pending_current())
      result = -KERR_INTR;
    if (!result)
      (void)wait_entry_block(&entry, WAIT_FOREVER);
    wait_queue_remove(signal_wait_queue(), &entry);
    if (result)
      return result;
  }
}

int32_t evfd_read(int32_t id, void *buffer, uint32_t count, bool nonblock)
{
  uint64_t signal_mask;
  if (signalfd_mask(id, &signal_mask))
    return signalfd_read(id, buffer, count, nonblock);
  if (count < sizeof(uint64_t))
    return -KERR_INVAL;
  for (;;)
  {
    struct wait_entry entry;
    wait_entry_init(&entry);
    mutex_lock(&ev_mutex);
    struct evobj *object = id >= 0 && id < EVOBJ_MAX ? &objects[id] : 0;
    if (!object || (object->type != EVOBJ_EVENT && object->type != EVOBJ_TIMER))
    {
      mutex_unlock(&ev_mutex);
      return -KERR_BADF;
    }
    uint64_t value = 0;
    if (object->type == EVOBJ_EVENT)
    {
      if (object->counter)
      {
        if (object->semaphore)
        {
          value = 1;
          object->counter--;
        }
        else
        {
          value = object->counter;
          object->counter = 0;
        }
      }
    }
    else
    {
      timer_update(object);
      value = object->pending;
      object->pending = 0;
    }
    if (value)
    {
      ev_wake(id);
      mutex_unlock(&ev_mutex);
      memcpy(buffer, &value, sizeof(value));
      return (int32_t)sizeof(value);
    }
    if (nonblock)
    {
      mutex_unlock(&ev_mutex);
      return -KERR_AGAIN;
    }
    if (signal_pending_current())
    {
      mutex_unlock(&ev_mutex);
      return -KERR_INTR;
    }
    uint64_t limit = object->type == EVOBJ_TIMER && object->armed
                         ? object->expire_ms
                         : WAIT_FOREVER;
    wait_queue_add(&ev_waits[id], &entry);
    mutex_unlock(&ev_mutex);
    (void)wait_entry_block(&entry, limit);
    wait_queue_remove(&ev_waits[id], &entry);
  }
}

int32_t evfd_write(int32_t id, const void *buffer, uint32_t count,
                   bool nonblock)
{
  if (count < sizeof(uint64_t))
    return -KERR_INVAL;
  uint64_t value;
  memcpy(&value, buffer, sizeof(value));
  if (value == UINT64_MAX)
    return -KERR_INVAL;
  for (;;)
  {
    struct wait_entry entry;
    wait_entry_init(&entry);
    mutex_lock(&ev_mutex);
    struct evobj *object = object_get(id, EVOBJ_EVENT);
    if (!object)
    {
      mutex_unlock(&ev_mutex);
      return -KERR_BADF;
    }
    if (object->counter <= EVFD_COUNTER_MAX - value)
    {
      object->counter += value;
      object->generation++;
      ev_wake(id);
      mutex_unlock(&ev_mutex);
      return (int32_t)sizeof(value);
    }
    if (nonblock)
    {
      mutex_unlock(&ev_mutex);
      return -KERR_AGAIN;
    }
    if (signal_pending_current())
    {
      mutex_unlock(&ev_mutex);
      return -KERR_INTR;
    }
    wait_queue_add(&ev_waits[id], &entry);
    mutex_unlock(&ev_mutex);
    (void)wait_entry_block(&entry, WAIT_FOREVER);
    wait_queue_remove(&ev_waits[id], &entry);
  }
}

static int32_t epoll_scan(int32_t id, struct kernel_epoll_event *out,
                          int32_t max_events, bool commit);

uint64_t evfd_generation(int32_t id)
{
  mutex_lock(&ev_mutex);
  uint64_t value = 0;
  if (id >= 0 && id < EVOBJ_MAX && objects[id].type != EVOBJ_FREE)
  {
    if (objects[id].type == EVOBJ_TIMER)
      timer_update(&objects[id]);
    value = objects[id].type == EVOBJ_SIGNAL ? signal_generation()
                                             : objects[id].generation;
  }
  mutex_unlock(&ev_mutex);
  return value;
}

int32_t evfd_poll(int32_t id)
{
  mutex_lock(&ev_mutex);
  if (id < 0 || id >= EVOBJ_MAX || objects[id].type == EVOBJ_FREE)
  {
    mutex_unlock(&ev_mutex);
    return KPOLLNVAL;
  }
  struct evobj *object = &objects[id];
  int32_t revents = 0;
  if (object->type == EVOBJ_EVENT)
  {
    if (object->counter)
      revents |= KPOLLIN;
    if (object->counter < EVFD_COUNTER_MAX)
      revents |= KPOLLOUT;
  }
  else if (object->type == EVOBJ_TIMER)
  {
    timer_update(object);
    if (object->pending)
      revents |= KPOLLIN;
  }
  else if (object->type == EVOBJ_SIGNAL)
  {
    if (signal_ready(object->signal_mask))
      revents |= KPOLLIN;
  }
  bool is_epoll = object->type == EVOBJ_EPOLL;
  mutex_unlock(&ev_mutex);
  if (is_epoll)
  {
    struct kernel_epoll_event probe;
    if (epoll_scan(id, &probe, 1, false) > 0)
      revents |= KPOLLIN;
  }
  return revents;
}

int32_t evfd_timerfd_settime(int32_t id, uint32_t flags,
                             const struct kernel_itimerspec *value,
                             struct kernel_itimerspec *old_value)
{
  if (flags & ~TIMERFD_ABSTIME)
    return -KERR_INVAL;
  if (value->value.nanoseconds < 0 || value->value.nanoseconds >= 1000000000LL ||
      value->interval.nanoseconds < 0 ||
      value->interval.nanoseconds >= 1000000000LL ||
      value->value.seconds < 0 || value->interval.seconds < 0)
    return -KERR_INVAL;
  mutex_lock(&ev_mutex);
  struct evobj *timer = object_get(id, EVOBJ_TIMER);
  if (!timer)
  {
    mutex_unlock(&ev_mutex);
    return -KERR_BADF;
  }
  timer_update(timer);
  uint64_t now = timer_ticks();
  if (old_value)
  {
    memset(old_value, 0, sizeof(*old_value));
    if (timer->armed)
      ms_to_timespec(timer->expire_ms > now ? timer->expire_ms - now : 0,
                     &old_value->value);
    ms_to_timespec(timer->interval_ms, &old_value->interval);
  }
  uint64_t first = timespec_to_ms(&value->value);
  timer->pending = 0;
  timer->interval_ms = timespec_to_ms(&value->interval);
  if (!first)
  {
    timer->armed = false;
    timer->interval_ms = 0;
  }
  else
  {
    timer->armed = true;
    if (flags & TIMERFD_ABSTIME)
      timer->expire_ms = first;
    else
      timer->expire_ms = now + (first ? first : 1);
  }
  ev_wake(id);
  mutex_unlock(&ev_mutex);
  return 0;
}

int32_t evfd_timerfd_gettime(int32_t id, struct kernel_itimerspec *out)
{
  mutex_lock(&ev_mutex);
  struct evobj *timer = object_get(id, EVOBJ_TIMER);
  if (!timer)
  {
    mutex_unlock(&ev_mutex);
    return -KERR_BADF;
  }
  timer_update(timer);
  uint64_t now = timer_ticks();
  memset(out, 0, sizeof(*out));
  if (timer->armed)
    ms_to_timespec(timer->expire_ms > now ? timer->expire_ms - now : 0,
                   &out->value);
  ms_to_timespec(timer->interval_ms, &out->interval);
  mutex_unlock(&ev_mutex);
  return 0;
}

static struct epoll_watch *epoll_grow(struct evobj *epoll)
{
  uint32_t capacity = epoll->watch_capacity ? epoll->watch_capacity * 2
                                            : EPOLL_WATCH_INITIAL;
  struct epoll_watch *grown =
      (struct epoll_watch *)krealloc(epoll->watches,
                                     capacity * sizeof(*grown));
  if (!grown)
    return 0;
  struct epoll_watch *spare = &grown[epoll->watch_capacity];
  memset(spare, 0, (capacity - epoll->watch_capacity) * sizeof(*grown));
  epoll->watches = grown;
  epoll->watch_capacity = capacity;
  return spare;
}

int32_t evfd_epoll_ctl(int32_t id, int32_t op, int32_t fd,
                       const struct kernel_epoll_event *event)
{
  int32_t target = fd_object(fd);
  if (target < 0)
    return -KERR_BADF;
  mutex_lock(&ev_mutex);
  struct evobj *epoll = object_get(id, EVOBJ_EPOLL);
  if (!epoll)
  {
    mutex_unlock(&ev_mutex);
    return -KERR_INVAL;
  }
  if (ofd_kind_of(target) == FD_KIND_EVENT && ofd_event_id(target) == id)
  {
    mutex_unlock(&ev_mutex);
    return -KERR_INVAL;
  }
  struct epoll_watch *found = 0;
  struct epoll_watch *spare = 0;
  for (uint32_t i = 0; i < epoll->watch_capacity; i++)
  {
    struct epoll_watch *watch = &epoll->watches[i];
    if (!watch->used)
    {
      if (!spare)
        spare = watch;
    }
    else if (watch->fd == fd && watch->ofd == target)
      found = watch;
  }
  int32_t result = 0;
  switch (op)
  {
  case EPOLL_OP_ADD:
    if (found)
      result = -KERR_EXIST;
    else if (!spare && !(spare = epoll_grow(epoll)))
      result = -KERR_NOMEM;
    else
    {
      spare->used = true;
      spare->disabled = false;
      spare->fd = fd;
      spare->ofd = target;
      spare->events = event->events;
      spare->data = event->data;
      spare->last = 0;
      spare->last_generation = 0;
      spare->serial = ++epoll->watch_serial;
    }
    break;
  case EPOLL_OP_MOD:
    if (!found)
      result = -KERR_NOENT;
    else
    {
      found->events = event->events;
      found->data = event->data;
      found->disabled = false;
      found->last = 0;
      found->last_generation = 0;
      found->serial = ++epoll->watch_serial;
    }
    break;
  case EPOLL_OP_DEL:
    if (!found)
      result = -KERR_NOENT;
    else
      found->used = false;
    break;
  default:
    result = -KERR_INVAL;
  }
  ev_wake(id);
  mutex_unlock(&ev_mutex);
  return result;
}

static int32_t epoll_snapshot(int32_t id, struct epoll_probe *local,
                              struct epoll_probe **out)
{
  mutex_lock(&ev_mutex);
  struct evobj *epoll = object_get(id, EVOBJ_EPOLL);
  if (!epoll)
  {
    mutex_unlock(&ev_mutex);
    return -KERR_BADF;
  }
  uint32_t count = 0;
  for (uint32_t i = 0; i < epoll->watch_capacity; i++)
    if (epoll->watches[i].used)
      count++;
  struct epoll_probe *probes = local;
  if (count > EPOLL_PROBE_INLINE)
    probes = (struct epoll_probe *)kmalloc(count * sizeof(*probes));
  if (!probes)
  {
    mutex_unlock(&ev_mutex);
    return -KERR_NOMEM;
  }
  uint32_t filled = 0;
  for (uint32_t i = 0; i < epoll->watch_capacity; i++)
  {
    uint32_t slot = (epoll->watch_cursor + i) % epoll->watch_capacity;
    if (!epoll->watches[slot].used)
      continue;
    memset(&probes[filled], 0, sizeof(probes[filled]));
    probes[filled].watch = epoll->watches[slot];
    probes[filled].slot = slot;
    filled++;
  }
  mutex_unlock(&ev_mutex);
  *out = probes;
  return (int32_t)filled;
}

static bool epoll_probe_check(struct epoll_probe *probe, uint32_t *report)
{
  const struct epoll_watch *watch = &probe->watch;
  int32_t polled = fd_object(watch->fd) == watch->ofd ? ofd_poll(watch->ofd)
                                                      : KPOLLNVAL;
  if (polled & KPOLLNVAL)
  {
    probe->dead = true;
    return false;
  }
  uint32_t revents = (uint32_t)polled & 0xFFFFU;
  if ((revents & KPOLLHUP) && (watch->events & EPOLLRDHUP_BIT))
    revents |= EPOLLRDHUP_BIT;
  uint32_t mask = (watch->events & ~(EPOLLET_BIT | EPOLLONESHOT_BIT)) |
                  EPOLLERR_BIT | EPOLLHUP_BIT;
  probe->ready = revents & mask;
  probe->generation = ofd_poll_generation(watch->ofd);
  if (watch->disabled || !probe->ready)
    return false;
  *report = probe->ready;
  if (watch->events & EPOLLET_BIT)
  {
    *report = probe->ready & ~watch->last;
    if (!*report && probe->generation != watch->last_generation)
      *report = probe->ready;
  }
  return *report != 0;
}

static void epoll_commit(int32_t id, const struct epoll_probe *probes,
                         int32_t count)
{
  mutex_lock(&ev_mutex);
  struct evobj *epoll = object_get(id, EVOBJ_EPOLL);
  bool moved = false;
  for (int32_t i = 0; epoll && i < count; i++)
  {
    const struct epoll_probe *probe = &probes[i];
    if (probe->slot >= epoll->watch_capacity)
      continue;
    if (probe->skipped)
    {
      if (!moved)
        epoll->watch_cursor = probe->slot;
      moved = true;
      continue;
    }
    struct epoll_watch *live = &epoll->watches[probe->slot];
    if (!live->used || live->serial != probe->watch.serial)
      continue;
    if (probe->dead)
    {
      live->used = false;
      continue;
    }
    live->last = probe->ready;
    live->last_generation = probe->generation;
    if (probe->fired && (live->events & EPOLLONESHOT_BIT))
      live->disabled = true;
  }
  mutex_unlock(&ev_mutex);
}

static int32_t epoll_scan(int32_t id, struct kernel_epoll_event *out,
                          int32_t max_events, bool commit)
{
  struct thread *thread = scheduler_current_thread();
  if (!thread || thread->epoll_depth >= EPOLL_DEPTH_MAX)
    return 0;
  struct epoll_probe local[EPOLL_PROBE_INLINE];
  struct epoll_probe *probes = local;
  int32_t count = epoll_snapshot(id, local, &probes);
  if (count < 0)
    return count;
  thread->epoll_depth++;
  int32_t reported = 0;
  for (int32_t i = 0; i < count; i++)
  {
    uint32_t report = 0;
    if (reported >= max_events)
    {
      probes[i].skipped = true;
      continue;
    }
    if (!epoll_probe_check(&probes[i], &report))
      continue;
    probes[i].fired = true;
    out[reported].events = report;
    out[reported].data = probes[i].watch.data;
    reported++;
  }
  thread->epoll_depth--;
  if (commit)
    epoll_commit(id, probes, count);
  if (probes != local)
    kfree(probes);
  return reported;
}

int32_t evfd_epoll_wait(int32_t id, struct kernel_epoll_event *events,
                        int32_t max_events, int64_t timeout_ms)
{
  if (max_events <= 0)
    return -KERR_INVAL;
  uint64_t deadline = timeout_ms < 0 ? WAIT_FOREVER
                                     : wait_deadline((uint64_t)timeout_ms);
  struct wait_set set;
  wait_set_init(&set);
  int32_t result;
  for (;;)
  {
    wait_set_begin(&set);
    if (timeout_ms != 0)
      evfd_poll_register(id, &set);
    int32_t count = epoll_scan(id, events, max_events, true);
    if (count != 0 || timeout_ms == 0)
    {
      result = count;
      break;
    }
    if (signal_pending_current())
    {
      result = -KERR_INTR;
      break;
    }
    if (wait_deadline_passed(deadline))
    {
      result = 0;
      break;
    }
    (void)wait_set_block(&set, deadline);
  }
  wait_set_destroy(&set);
  return result;
}

void evfd_poll_register(int32_t id, struct wait_set *set)
{
  if (id < 0 || id >= EVOBJ_MAX)
    return;
  wait_set_add(set, &ev_waits[id]);
  mutex_lock(&ev_mutex);
  struct evobj *object = &objects[id];
  if (object->type == EVOBJ_TIMER && object->armed)
    wait_set_wake_at(set, object->expire_ms);
  if (object->type == EVOBJ_SIGNAL)
    wait_set_add(set, signal_wait_queue());
  if (object->type != EVOBJ_EPOLL || set->depth >= EPOLL_DEPTH_MAX)
  {
    mutex_unlock(&ev_mutex);
    return;
  }
  mutex_unlock(&ev_mutex);
  struct epoll_probe local[EPOLL_PROBE_INLINE];
  struct epoll_probe *probes = local;
  int32_t count = epoll_snapshot(id, local, &probes);
  if (count < 0)
  {
    set->degraded = true;
    return;
  }
  set->depth++;
  for (int32_t i = 0; i < count; i++)
    if (!probes[i].watch.disabled)
      ofd_poll_register(probes[i].watch.ofd, set);
  set->depth--;
  if (probes != local)
    kfree(probes);
}
