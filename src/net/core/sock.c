// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 */
#include <drivers/interrupts/timer.h>
#include <kernel/process/process.h>
#include <kernel/process/signal.h>
#include <lib/string.h>
#include <mm/kmalloc.h>
#include <net/net.h>
#include <net/netdevice.h>
#include <net/sock.h>
#include <uapi/kernel/errno.h>
#include <uapi/kernel/fd.h>

#define MAX_TIMEOUT_MS 0xFFFFFFF0ULL

struct kernel_timeval {
  int64_t seconds;
  int64_t microseconds;
};

struct kernel_linger {
  int32_t onoff;
  int32_t seconds;
};

void iov_iter_init(struct iov_iter *iter, const struct net_msghdr *msg) {
  iter->iov = msg->iov;
  iter->count = msg->iov_count;
  iter->index = 0;
  iter->offset = 0;
  iter->remaining = msg_total_length(msg);
}

uint64_t msg_total_length(const struct net_msghdr *msg) {
  uint64_t total = 0;
  for (uint64_t i = 0; i < msg->iov_count; i++)
    total += msg->iov[i].length;
  return total;
}

static uint64_t iter_step(struct iov_iter *iter, uint8_t *data, uint64_t length,
                          bool to_user) {
  uint64_t done = 0;
  while (done < length && iter->index < iter->count) {
    const struct net_iovec *v = &iter->iov[iter->index];
    uint64_t left = v->length - iter->offset;
    if (!left) {
      iter->index++;
      iter->offset = 0;
      continue;
    }
    uint64_t take = length - done < left ? length - done : left;
    uint8_t *user = (uint8_t *)(uintptr_t)v->base + iter->offset;
    if (to_user)
      memcpy(user, data + done, take);
    else
      memcpy(data + done, user, take);
    done += take;
    iter->offset += take;
  }
  iter->remaining -= done;
  return done;
}

uint64_t copy_from_iter(void *destination, uint64_t length, struct iov_iter *iter) {
  return iter_step(iter, destination, length, false);
}

uint64_t copy_to_iter(const void *source, uint64_t length, struct iov_iter *iter) {
  return iter_step(iter, (uint8_t *)source, length, true);
}

struct sock *sk_alloc(int32_t family, struct proto *prot) {
  struct sock *sk = kzalloc(prot->obj_size);
  if (!sk)
    return 0;
  sk->family = (uint16_t)family;
  sk->prot = prot;
  sk->refcount = 1;
  sk->rcvbuf = SOCK_DEFAULT_RCVBUF;
  sk->sndbuf = SOCK_DEFAULT_SNDBUF;
  sk->rcvlowat = 1;
  wait_queue_init(&sk->wq);
  sk->owner_uid = process_current_uid();
  sk->owner_pid = (uint32_t)process_current_pid();
  return sk;
}

void sock_init_data(struct socket *sock, struct sock *sk) {
  sk->socket = sock;
  if (sock) {
    sk->type = (uint16_t)sock->type;
    sock->sk = sk;
  }
}

void sock_hold(struct sock *sk) {
  __atomic_fetch_add(&sk->refcount, 1, __ATOMIC_RELAXED);
}

static spinlock_t zombie_lock = SPINLOCK_INIT;
static struct sock *zombies;

static bool waiters_present(struct sock *sk) {
  uint64_t flags = spin_lock_irqsave(&sk->wq.lock);
  bool busy = sk->wq.head != 0;
  spin_unlock_irqrestore(&sk->wq.lock, flags);
  return busy || wait_queue_referenced(&sk->wq);
}

void sock_put(struct sock *sk) {
  if (!sk || __atomic_fetch_sub(&sk->refcount, 1, __ATOMIC_ACQ_REL) != 1)
    return;
  net_buffer_queue_clear(&sk->receive_queue);
  if (sk->prot->destroy)
    sk->prot->destroy(sk);
  if (!waiters_present(sk)) {
    kfree(sk);
    return;
  }
  wait_queue_wake_all(&sk->wq);
  uint64_t flags = spin_lock_irqsave(&zombie_lock);
  sk->list_next = zombies;
  zombies = sk;
  spin_unlock_irqrestore(&zombie_lock, flags);
}

static void reap_zombies(uint64_t now) {
  (void)now;
  uint64_t flags = spin_lock_irqsave(&zombie_lock);
  struct sock *list = zombies;
  zombies = 0;
  spin_unlock_irqrestore(&zombie_lock, flags);
  while (list) {
    struct sock *next = list->list_next;
    if (waiters_present(list)) {
      wait_queue_wake_all(&list->wq);
      flags = spin_lock_irqsave(&zombie_lock);
      list->list_next = zombies;
      zombies = list;
      spin_unlock_irqrestore(&zombie_lock, flags);
    } else {
      kfree(list);
    }
    list = next;
  }
}

static struct net_periodic zombie_periodic = {.name = "sock-reap", .run = reap_zombies,
                                              .period_ms = 100};

void sock_core_init(void) { net_register_periodic(&zombie_periodic); }

void sock_orphan(struct sock *sk) {
  sk->socket = 0;
  sk->flags |= SOCK_DEAD;
}

void sk_wake(struct sock *sk) { wait_queue_wake_all(&sk->wq); }

void sk_set_error(struct sock *sk, int32_t error) {
  __atomic_store_n(&sk->err, error, __ATOMIC_RELEASE);
  sk_wake(sk);
}

int32_t sock_error(struct sock *sk) {
  int32_t error = __atomic_exchange_n(&sk->err, 0, __ATOMIC_ACQ_REL);
  return error ? -error : 0;
}

bool sock_flag(const struct sock *sk, uint32_t flag) {
  return (__atomic_load_n(&sk->flags, __ATOMIC_RELAXED) & flag) != 0;
}

void sock_set_flag(struct sock *sk, uint32_t flag, bool on) {
  if (on)
    __atomic_fetch_or(&sk->flags, flag, __ATOMIC_RELAXED);
  else
    __atomic_fetch_and(&sk->flags, ~flag, __ATOMIC_RELAXED);
}

static uint64_t deadline_from(uint32_t timeout_ms, bool nonblock) {
  if (nonblock)
    return 0;
  if (!timeout_ms)
    return WAIT_FOREVER;
  return timer_ticks() + timeout_ms;
}

uint64_t sock_rcv_deadline(const struct sock *sk, bool nonblock) {
  return deadline_from(sk->rcvtimeo_ms, nonblock);
}

uint64_t sock_snd_deadline(const struct sock *sk, bool nonblock) {
  return deadline_from(sk->sndtimeo_ms, nonblock);
}

int32_t sk_wait(struct sock *sk, uint64_t deadline,
                bool (*ready)(struct sock *sk, void *argument), void *argument) {
  for (;;) {
    if (ready(sk, argument))
      return 0;
    if (!deadline || (deadline != WAIT_FOREVER && timer_ticks() >= deadline))
      return -KERR_AGAIN;
    if (signal_pending_current())
      return -KERR_INTR;
    struct wait_entry entry;
    wait_entry_init(&entry);
    wait_queue_add(&sk->wq, &entry);
    if (ready(sk, argument)) {
      wait_queue_remove(&sk->wq, &entry);
      return 0;
    }
    mutex_unlock(&sk->lock);
    (void)wait_entry_block(&entry, deadline);
    wait_queue_remove(&sk->wq, &entry);
    mutex_lock(&sk->lock);
  }
}

bool sock_queue_rcv(struct sock *sk, struct net_buffer *buffer) {
  if (sk->receive_queue.footprint + net_buffer_footprint(buffer) >
          __atomic_load_n(&sk->rcvbuf, __ATOMIC_RELAXED) ||
      (sk->shutdown & RCV_SHUTDOWN)) {
    __atomic_fetch_add(&sk->drops, 1, __ATOMIC_RELAXED);
    return false;
  }
  buffer->sk = sk;
  net_buffer_queue_push(&sk->receive_queue, buffer);
  sk_wake(sk);
  return true;
}

static bool datagram_ready(struct sock *sk, void *argument) {
  (void)argument;
  return !net_buffer_queue_empty(&sk->receive_queue) ||
         __atomic_load_n(&sk->err, __ATOMIC_ACQUIRE) ||
         (sk->shutdown & RCV_SHUTDOWN);
}

struct net_buffer *skb_recv_datagram(struct sock *sk, uint32_t flags,
                                     bool nonblock, int32_t *error) {
  *error = sk_wait(sk, sock_rcv_deadline(sk, nonblock || (flags & MSG_DONTWAIT)),
                   datagram_ready, 0);
  if (*error)
    return 0;
  struct net_buffer *buffer = (flags & MSG_PEEK)
                                  ? net_buffer_queue_peek(&sk->receive_queue)
                                  : net_buffer_queue_pop(&sk->receive_queue);
  if (buffer)
    return buffer;
  *error = sock_error(sk);
  return 0;
}

uint32_t datagram_poll(struct sock *sk) {
  uint32_t mask = 0;
  if (__atomic_load_n(&sk->err, __ATOMIC_ACQUIRE))
    mask |= KPOLLERR;
  if (sk->shutdown == (RCV_SHUTDOWN | SEND_SHUTDOWN))
    mask |= KPOLLHUP;
  if (!net_buffer_queue_empty(&sk->receive_queue) || (sk->shutdown & RCV_SHUTDOWN))
    mask |= KPOLLIN;
  if (!(sk->shutdown & SEND_SHUTDOWN))
    mask |= KPOLLOUT;
  return mask;
}

bool net_capable_admin(void) {
  return process_current_uid() == 0 ||
         process_has_capability(PROCESS_CAP_NET_ADMIN);
}

bool net_capable_raw(void) {
  return process_current_uid() == 0 ||
         process_has_capability(PROCESS_CAP_NET_RAW) ||
         process_has_capability(PROCESS_CAP_NET_ADMIN);
}

bool net_capable_bind(uint16_t port) {
  return port == 0 || port >= 1024 || process_current_uid() == 0 ||
         process_has_capability(PROCESS_CAP_NET_BIND);
}

static uint32_t timeval_to_ms(const struct kernel_timeval *tv) {
  if (tv->seconds < 0 || tv->microseconds < 0)
    return 0;
  uint64_t ms = (uint64_t)tv->seconds * 1000ULL +
                ((uint64_t)tv->microseconds + 999ULL) / 1000ULL;
  return ms > MAX_TIMEOUT_MS ? (uint32_t)MAX_TIMEOUT_MS : (uint32_t)ms;
}

static int32_t read_int(const void *value, uint32_t length, int32_t *out) {
  if (length < sizeof(int32_t))
    return -KERR_INVAL;
  memcpy(out, value, sizeof(*out));
  return 0;
}

static uint32_t clamp_buffer(int32_t value) {
  uint64_t doubled = value <= 0 ? 0 : (uint64_t)value * 2U;
  if (doubled < SOCK_MIN_BUF)
    doubled = SOCK_MIN_BUF;
  if (doubled > SOCK_MAX_BUF)
    doubled = SOCK_MAX_BUF;
  return (uint32_t)doubled;
}

int32_t sock_setsockopt(struct sock *sk, int32_t name, const void *value,
                        uint32_t length) {
  int32_t number = 0;
  switch (name) {
  case SO_RCVTIMEO:
  case SO_SNDTIMEO: {
    if (length < sizeof(struct kernel_timeval))
      return -KERR_INVAL;
    struct kernel_timeval tv;
    memcpy(&tv, value, sizeof(tv));
    uint32_t ms = timeval_to_ms(&tv);
    if (name == SO_RCVTIMEO)
      sk->rcvtimeo_ms = ms;
    else
      sk->sndtimeo_ms = ms;
    return 0;
  }
  case SO_LINGER: {
    if (length < sizeof(struct kernel_linger))
      return -KERR_INVAL;
    struct kernel_linger linger;
    memcpy(&linger, value, sizeof(linger));
    sock_set_flag(sk, SOCK_LINGER_FLAG, linger.onoff != 0);
    sk->linger_seconds = linger.seconds < 0 ? 0 : (uint32_t)linger.seconds;
    return 0;
  }
  case SO_BINDTODEVICE: {
    if (!net_capable_admin())
      return -KERR_PERM;
    char ifname[IFNAMSIZ];
    uint32_t n = length < sizeof(ifname) - 1 ? length : sizeof(ifname) - 1;
    memcpy(ifname, value, n);
    ifname[n] = '\0';
    if (!ifname[0]) {
      sk->bound_dev_if = 0;
      return 0;
    }
    struct net_device *device = dev_get_by_name(ifname);
    if (!device)
      return -KERR_NODEV;
    sk->bound_dev_if = device->ifindex;
    return 0;
  }
  default:
    break;
  }
  int32_t status = read_int(value, length, &number);
  if (status)
    return status;
  switch (name) {
  case SO_DEBUG:
    sock_set_flag(sk, SOCK_DEBUG_FLAG, number != 0);
    return 0;
  case SO_REUSEADDR:
    sock_set_flag(sk, SOCK_REUSEADDR_FLAG, number != 0);
    return 0;
  case SO_REUSEPORT:
    sock_set_flag(sk, SOCK_REUSEPORT_FLAG, number != 0);
    return 0;
  case SO_BROADCAST:
    sock_set_flag(sk, SOCK_BROADCAST_FLAG, number != 0);
    return 0;
  case SO_KEEPALIVE:
    sock_set_flag(sk, SOCK_KEEPALIVE_FLAG, number != 0);
    return 0;
  case SO_DONTROUTE:
    sock_set_flag(sk, SOCK_DONTROUTE_FLAG, number != 0);
    return 0;
  case SO_TIMESTAMP:
    sock_set_flag(sk, SOCK_TIMESTAMP_FLAG, number != 0);
    return 0;
  case SO_SNDBUF:
  case SO_SNDBUFFORCE:
    if (name == SO_SNDBUFFORCE && !net_capable_admin())
      return -KERR_PERM;
    __atomic_store_n(&sk->sndbuf, clamp_buffer(number), __ATOMIC_RELAXED);
    sock_set_flag(sk, SOCK_SNDBUF_LOCK, true);
    sk_wake(sk);
    return 0;
  case SO_RCVBUF:
  case SO_RCVBUFFORCE:
    if (name == SO_RCVBUFFORCE && !net_capable_admin())
      return -KERR_PERM;
    __atomic_store_n(&sk->rcvbuf, clamp_buffer(number), __ATOMIC_RELAXED);
    sock_set_flag(sk, SOCK_RCVBUF_LOCK, true);
    return 0;
  case SO_RCVLOWAT:
    sk->rcvlowat = number <= 0 ? 1U : (uint32_t)number;
    return 0;
  case SO_OOBINLINE:
  case SO_SNDLOWAT:
    return 0;
  default:
    return -KERR_NOPROTOOPT;
  }
}

int32_t sock_getsockopt(struct sock *sk, int32_t name, void *value,
                        uint32_t *length) {
  if (name == SO_RCVTIMEO || name == SO_SNDTIMEO) {
    if (*length < sizeof(struct kernel_timeval))
      return -KERR_INVAL;
    uint32_t ms = name == SO_RCVTIMEO ? sk->rcvtimeo_ms : sk->sndtimeo_ms;
    struct kernel_timeval tv = {ms / 1000U, (int64_t)(ms % 1000U) * 1000};
    memcpy(value, &tv, sizeof(tv));
    *length = sizeof(tv);
    return 0;
  }
  if (name == SO_LINGER) {
    if (*length < sizeof(struct kernel_linger))
      return -KERR_INVAL;
    struct kernel_linger linger = {sock_flag(sk, SOCK_LINGER_FLAG) ? 1 : 0,
                                   (int32_t)sk->linger_seconds};
    memcpy(value, &linger, sizeof(linger));
    *length = sizeof(linger);
    return 0;
  }
  if (name == SO_BINDTODEVICE) {
    struct net_device *device = sk->bound_dev_if ? dev_get_by_index(sk->bound_dev_if) : 0;
    uint32_t n = device ? (uint32_t)strlen(device->name) + 1 : 0;
    if (n > *length)
      return -KERR_INVAL;
    if (n)
      memcpy(value, device->name, n);
    *length = n;
    return 0;
  }
  if (*length < sizeof(int32_t))
    return -KERR_INVAL;
  int32_t result;
  switch (name) {
  case SO_TYPE:
    result = sk->type;
    break;
  case SO_PROTOCOL:
    result = sk->protocol;
    break;
  case SO_DOMAIN:
    result = sk->family;
    break;
  case SO_ERROR:
    result = -sock_error(sk);
    if (!result)
      result = __atomic_exchange_n(&sk->err_soft, 0, __ATOMIC_ACQ_REL);
    break;
  case SO_DEBUG:
    result = sock_flag(sk, SOCK_DEBUG_FLAG);
    break;
  case SO_REUSEADDR:
    result = sock_flag(sk, SOCK_REUSEADDR_FLAG);
    break;
  case SO_REUSEPORT:
    result = sock_flag(sk, SOCK_REUSEPORT_FLAG);
    break;
  case SO_BROADCAST:
    result = sock_flag(sk, SOCK_BROADCAST_FLAG);
    break;
  case SO_KEEPALIVE:
    result = sock_flag(sk, SOCK_KEEPALIVE_FLAG);
    break;
  case SO_DONTROUTE:
    result = sock_flag(sk, SOCK_DONTROUTE_FLAG);
    break;
  case SO_TIMESTAMP:
    result = sock_flag(sk, SOCK_TIMESTAMP_FLAG);
    break;
  case SO_SNDBUF:
    result = (int32_t)sk->sndbuf;
    break;
  case SO_RCVBUF:
    result = (int32_t)sk->rcvbuf;
    break;
  case SO_RCVLOWAT:
    result = (int32_t)sk->rcvlowat;
    break;
  case SO_SNDLOWAT:
    result = 1;
    break;
  case SO_ACCEPTCONN:
    result = sk->socket && sk->type == SOCK_STREAM && sk->state == SOCK_STATE_LISTEN;
    break;
  default:
    return -KERR_NOPROTOOPT;
  }
  memcpy(value, &result, sizeof(result));
  *length = sizeof(result);
  return 0;
}
