// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 */
#include <drivers/interrupts/timer.h>
#include <lib/string.h>
#include <mm/kmalloc.h>
#include <net/debug.h>
#include <net/inet.h>
#include <net/ip.h>
#include <net/proc.h>
#include <net/snmp.h>
#include <net/tcp.h>
#include <uapi/kernel/errno.h>
#include <uapi/kernel/fd.h>

#define SIOCOUTQ 0x5411U
#define SIOCOUTQNSD 0x894BU

static uint32_t min_u32(uint32_t a, uint32_t b) { return a < b ? a : b; }
static uint32_t max_u32(uint32_t a, uint32_t b) { return a > b ? a : b; }

const char *tcp_state_name(uint8_t state) {
  static const char *names[] = {"?",          "ESTABLISHED", "SYN_SENT", "SYN_RECV",
                                "FIN_WAIT1",  "FIN_WAIT2",   "TIME_WAIT", "CLOSE",
                                "CLOSE_WAIT", "LAST_ACK",    "LISTEN",    "CLOSING"};
  return state < sizeof(names) / sizeof(names[0]) ? names[state] : "?";
}

static uint32_t round_pow2(uint32_t value) {
  uint32_t result = TCP_RING_MIN;
  while (result < value && result < 0x80000000U)
    result <<= 1;
  return result;
}

bool tcp_ring_reserve(struct tcp_ring *ring, uint32_t capacity) {
  if (ring->capacity >= capacity)
    return true;
  uint32_t fresh_capacity = round_pow2(capacity);
  uint8_t *fresh = kmalloc(fresh_capacity);
  if (!fresh)
    return false;
  if (ring->data) {
    tcp_ring_read(ring, 0, fresh, ring->capacity);
    kfree(ring->data);
  }
  ring->data = fresh;
  ring->capacity = fresh_capacity;
  ring->start = 0;
  return true;
}

void tcp_ring_write(struct tcp_ring *ring, uint32_t offset, const uint8_t *data,
                    uint32_t length) {
  uint32_t mask = ring->capacity - 1U;
  uint32_t position = (ring->start + offset) & mask;
  uint32_t first = min_u32(length, ring->capacity - position);
  memcpy(ring->data + position, data, first);
  if (length > first)
    memcpy(ring->data, data + first, length - first);
}

void tcp_ring_read(const struct tcp_ring *ring, uint32_t offset, uint8_t *out,
                   uint32_t length) {
  uint32_t mask = ring->capacity - 1U;
  uint32_t position = (ring->start + offset) & mask;
  uint32_t first = min_u32(length, ring->capacity - position);
  memcpy(out, ring->data + position, first);
  if (length > first)
    memcpy(out + first, ring->data, length - first);
}

void tcp_ring_free(struct tcp_ring *ring) {
  kfree(ring->data);
  memset(ring, 0, sizeof(*ring));
}

void tcp_ranges_free(struct tcp_sock *tp) {
  while (tp->ranges) {
    struct tcp_range *range = tp->ranges;
    tp->ranges = range->next;
    kfree(range);
  }
}

void tcp_set_state(struct sock *sk, uint8_t state) {
  uint8_t old = sk->state;
  bool was = old == TCP_ESTABLISHED || old == TCP_CLOSE_WAIT;
  bool now = state == TCP_ESTABLISHED || state == TCP_CLOSE_WAIT;
  if (!was && now)
    NET_INC(tcp_statistics, CurrEstab);
  else if (was && !now)
    NET_DEC(tcp_statistics, CurrEstab);
  sk->state = state;
  net_dbg("tcp: %u " NET_IPV4_FMT ":%u %s -> %s", inet_sk(sk)->sport,
          NET_IPV4_ARGS(inet_sk(sk)->daddr), inet_sk(sk)->dport, tcp_state_name(old),
          tcp_state_name(state));
}

void tcp_done(struct sock *sk) {
  struct tcp_sock *tp = tcp_sk(sk);
  tcp_set_state(sk, TCP_CLOSE);
  tcp_clear_xmit_timers(sk);
  tp->timewait_at = 0;
  sk->shutdown = RCV_SHUTDOWN | SEND_SHUTDOWN;
  tcp_ring_free(&tp->tx);
  tcp_ranges_free(tp);
  if (sk->flags & SOCK_DEAD)
    tcp_ring_free(&tp->rx);
  struct tcp_sock *parent = tp->parent;
  if (parent) {
    if (tp->counted_syn)
      __atomic_fetch_sub(&parent->syn_count, 1, __ATOMIC_RELAXED);
    tp->counted_syn = false;
    tp->parent = 0;
    sock_put(tcp_to_sk(parent));
  }
  sk_wake(sk);
  tcp_unhash(sk);
}

int32_t tcp_init_sock(struct sock *sk) {
  struct tcp_sock *tp = tcp_sk(sk);
  sk->state = TCP_CLOSE;
  tp->rto_ms = TCP_TIMEOUT_INIT_MS;
  tp->mss = TCP_DEFAULT_MSS;
  tp->advmss = NET_ETHERNET_MTU - IP_HEADER_MIN - TCP_HEADER_LENGTH;
  tp->cwnd = TCP_INIT_CWND * TCP_DEFAULT_MSS;
  tp->ssthresh = 0xFFFFFFFFU;
  tp->backlog = 1;
  inet_sk(sk)->pmtudisc = IP_PMTUDISC_WANT;
  return 0;
}

static void tcp_destroy(struct sock *sk) {
  struct tcp_sock *tp = tcp_sk(sk);
  tcp_ring_free(&tp->tx);
  tcp_ring_free(&tp->rx);
  tcp_ranges_free(tp);
}

static void abort_accept_queue(struct tcp_sock *child) {
  while (child) {
    struct tcp_sock *next = child->accept_next;
    struct sock *csk = tcp_to_sk(child);
    child->accept_next = 0;
    mutex_lock(&csk->lock);
    sock_orphan(csk);
    if (csk->state != TCP_CLOSE) {
      tcp_send_active_reset(csk);
      tcp_done(csk);
    }
    mutex_unlock(&csk->lock);
    sock_put(csk);
    child = next;
  }
}

static void tcp_close(struct sock *sk) {
  struct tcp_sock *tp = tcp_sk(sk);
  mutex_lock(&sk->lock);
  if (sk->state == TCP_LISTEN) {
    struct tcp_sock *queue = tp->accept_head;
    tp->accept_head = tp->accept_tail = 0;
    tp->accept_count = 0;
    sock_orphan(sk);
    tcp_set_state(sk, TCP_CLOSE);
    mutex_unlock(&sk->lock);
    tcp_unhash(sk);
    abort_accept_queue(queue);
    return;
  }
  sock_orphan(sk);
  sk->shutdown = RCV_SHUTDOWN | SEND_SHUTDOWN;
  bool unread = tp->rx.length > 0;
  bool abortive = sock_flag(sk, SOCK_LINGER_FLAG) && sk->linger_seconds == 0;
  switch (sk->state) {
  case TCP_CLOSE:
  case TCP_SYN_SENT:
    tcp_done(sk);
    break;
  case TCP_SYN_RECV:
  case TCP_ESTABLISHED:
  case TCP_CLOSE_WAIT:
    if (unread || abortive) {
      tcp_send_active_reset(sk);
      tcp_done(sk);
      break;
    }
    tcp_ring_free(&tp->rx);
    tcp_send_fin(sk);
    break;
  case TCP_FIN_WAIT2:
    tp->timewait_at = timer_ticks() + (tp->linger2_ms ? tp->linger2_ms : TCP_FIN_TIMEOUT_MS);
    break;
  default:
    if (abortive) {
      tcp_send_active_reset(sk);
      tcp_done(sk);
    }
    break;
  }
  mutex_unlock(&sk->lock);
}

static bool connected_state(uint8_t state) {
  return state == TCP_ESTABLISHED || state == TCP_CLOSE_WAIT;
}

static uint32_t send_limit(struct sock *sk) {
  struct tcp_sock *tp = tcp_sk(sk);
  if (sock_flag(sk, SOCK_SNDBUF_LOCK))
    return max_u32(sk->sndbuf, TCP_RING_MIN);
  uint32_t target = 2U * max_u32(tp->cwnd, tp->snd_wnd);
  return min_u32(max_u32(target, TCP_RING_MIN * 2U), TCP_WMEM_MAX);
}

static bool send_ready(struct sock *sk, void *argument) {
  (void)argument;
  struct tcp_sock *tp = tcp_sk(sk);
  if (sk->err || (sk->shutdown & SEND_SHUTDOWN))
    return true;
  if (sk->state == TCP_SYN_SENT || sk->state == TCP_SYN_RECV)
    return false;
  if (!connected_state(sk->state))
    return true;
  return tp->tx.length < send_limit(sk);
}

static int64_t tcp_sendmsg(struct sock *sk, struct net_msghdr *msg, uint64_t length,
                           uint32_t flags, bool nonblock) {
  (void)flags;
  struct tcp_sock *tp = tcp_sk(sk);
  struct iov_iter iter;
  iov_iter_init(&iter, msg);
  uint64_t copied = 0;
  uint64_t deadline = sock_snd_deadline(sk, nonblock);
  mutex_lock(&sk->lock);
  while (copied < length) {
    int32_t status = sk_wait(sk, deadline, send_ready, 0);
    if (status) {
      mutex_unlock(&sk->lock);
      return copied ? (int64_t)copied : status;
    }
    if (sk->err) {
      int32_t error = sock_error(sk);
      mutex_unlock(&sk->lock);
      return copied ? (int64_t)copied : error;
    }
    if ((sk->shutdown & SEND_SHUTDOWN) || tp->fin_queued || !connected_state(sk->state)) {
      mutex_unlock(&sk->lock);
      if (copied)
        return (int64_t)copied;
      return sk->state == TCP_CLOSE && !tp->snd_una ? -KERR_NOTCONN : -KERR_PIPE;
    }
    uint32_t limit = send_limit(sk);
    uint32_t space = limit > tp->tx.length ? limit - tp->tx.length : 0;
    uint32_t chunk = (uint32_t)min_u32(space, (uint32_t)min_u32((uint32_t)(length - copied), 0x7FFFFFFFU));
    if (!chunk)
      continue;
    if (!tcp_ring_reserve(&tp->tx, tp->tx.length + chunk)) {
      chunk = tp->tx.capacity > tp->tx.length ? tp->tx.capacity - tp->tx.length : 0;
      if (!chunk) {
        mutex_unlock(&sk->lock);
        return copied ? (int64_t)copied : -KERR_NOBUFS;
      }
    }
    uint32_t mask = tp->tx.capacity - 1U;
    uint32_t position = (tp->tx.start + tp->tx.length) & mask;
    uint32_t first = min_u32(chunk, tp->tx.capacity - position);
    uint64_t got = copy_from_iter(tp->tx.data + position, first, &iter);
    if (got == first && chunk > first)
      got += copy_from_iter(tp->tx.data, chunk - first, &iter);
    tp->tx.length += (uint32_t)got;
    copied += got;
    tcp_write_xmit(sk);
    if (got < chunk)
      break;
  }
  mutex_unlock(&sk->lock);
  return (int64_t)copied;
}

struct recv_want {
  uint32_t target;
};

static bool recv_ready(struct sock *sk, void *argument) {
  struct recv_want *want = argument;
  struct tcp_sock *tp = tcp_sk(sk);
  if (tp->rx.length >= want->target)
    return true;
  if (sk->err || tp->fin_received || (sk->shutdown & RCV_SHUTDOWN))
    return true;
  return sk->state == TCP_CLOSE || sk->state == TCP_LISTEN;
}

static void autotune(struct sock *sk, uint32_t copied) {
  struct tcp_sock *tp = tcp_sk(sk);
  uint64_t now = timer_ticks();
  tp->rcv_space_copied += copied;
  uint32_t interval = max_u32(tp->srtt_ms, 10U);
  if (now - tp->rcv_space_stamp < interval)
    return;
  uint32_t limit = sock_flag(sk, SOCK_RCVBUF_LOCK) ? max_u32(sk->rcvbuf, TCP_RING_MIN) : TCP_RMEM_MAX;
  if (tp->rcv_space_copied * 2U >= tp->rx.capacity && tp->rx.capacity < limit)
    (void)tcp_ring_reserve(&tp->rx, min_u32(tp->rx.capacity * 2U, limit));
  tp->rcv_space_copied = 0;
  tp->rcv_space_stamp = now;
}

static void maybe_window_update(struct sock *sk) {
  struct tcp_sock *tp = tcp_sk(sk);
  if (sk->state == TCP_CLOSE || sk->state == TCP_TIME_WAIT || sk->state == TCP_LISTEN ||
      sk->state == TCP_SYN_SENT)
    return;
  uint32_t advertised = SEQ_GT(tp->rcv_adv, tp->rcv_nxt) ? tp->rcv_adv - tp->rcv_nxt : 0;
  uint32_t fresh = tcp_receive_window(sk);
  if (fresh > advertised && (fresh - advertised >= 2U * tp->mss ||
                             (advertised < tp->rx.capacity / 4U && fresh >= tp->rx.capacity / 2U)))
    tcp_send_ack(sk);
}

static int64_t tcp_recvmsg(struct sock *sk, struct net_msghdr *msg, uint64_t length,
                           uint32_t flags, bool nonblock) {
  struct tcp_sock *tp = tcp_sk(sk);
  if (!length)
    return 0;
  struct iov_iter iter;
  iov_iter_init(&iter, msg);
  uint64_t copied = 0;
  uint64_t deadline = sock_rcv_deadline(sk, nonblock);
  bool peek = (flags & MSG_PEEK) != 0;
  mutex_lock(&sk->lock);
  if (sk->state == TCP_LISTEN) {
    mutex_unlock(&sk->lock);
    return -KERR_NOTCONN;
  }
  for (;;) {
    struct recv_want want = {1};
    uint64_t remaining = length - copied;
    if (flags & MSG_WAITALL)
      want.target = (uint32_t)min_u32((uint32_t)min_u32((uint32_t)remaining, 0x7FFFFFFFU),
                                      max_u32(tp->rx.capacity, 1U));
    else if (!copied)
      want.target = min_u32(sk->rcvlowat, (uint32_t)min_u32((uint32_t)remaining, 0x7FFFFFFFU));
    if (want.target < 1)
      want.target = 1;
    int32_t status = sk_wait(sk, deadline, recv_ready, &want);
    if (tp->rx.length) {
      uint32_t take = (uint32_t)min_u32(tp->rx.length, (uint32_t)min_u32((uint32_t)remaining, 0x7FFFFFFFU));
      uint32_t offset = peek ? (uint32_t)copied : 0;
      if (peek && offset >= tp->rx.length)
        break;
      if (peek)
        take = min_u32(take, tp->rx.length - offset);
      uint32_t mask = tp->rx.capacity - 1U;
      uint32_t position = (tp->rx.start + offset) & mask;
      uint32_t first = min_u32(take, tp->rx.capacity - position);
      uint64_t done = copy_to_iter(tp->rx.data + position, first, &iter);
      if (done == first && take > first)
        done += copy_to_iter(tp->rx.data, take - first, &iter);
      copied += done;
      if (!peek) {
        tp->rx.start = (tp->rx.start + (uint32_t)done) & mask;
        tp->rx.length -= (uint32_t)done;
        autotune(sk, (uint32_t)done);
        maybe_window_update(sk);
      }
      if (copied >= length || !(flags & MSG_WAITALL) || peek)
        break;
      continue;
    }
    if (copied)
      break;
    if (sk->err) {
      int32_t error = sock_error(sk);
      mutex_unlock(&sk->lock);
      return error;
    }
    if (tp->fin_received || (sk->shutdown & RCV_SHUTDOWN))
      break;
    if (sk->state == TCP_CLOSE) {
      mutex_unlock(&sk->lock);
      return tp->snd_una || tp->rcv_nxt ? 0 : -KERR_NOTCONN;
    }
    if (status) {
      mutex_unlock(&sk->lock);
      return status;
    }
  }
  mutex_unlock(&sk->lock);
  return (int64_t)copied;
}

static int32_t tcp_shutdown(struct sock *sk, int32_t how) {
  struct tcp_sock *tp = tcp_sk(sk);
  mutex_lock(&sk->lock);
  uint8_t state = sk->state;
  if (state == TCP_CLOSE || state == TCP_LISTEN || state == TCP_SYN_SENT) {
    mutex_unlock(&sk->lock);
    return -KERR_NOTCONN;
  }
  if (how == SHUT_RD || how == SHUT_RDWR)
    sk->shutdown |= RCV_SHUTDOWN;
  if (how == SHUT_WR || how == SHUT_RDWR) {
    sk->shutdown |= SEND_SHUTDOWN;
    if (!tp->fin_queued &&
        (state == TCP_ESTABLISHED || state == TCP_CLOSE_WAIT || state == TCP_SYN_RECV))
      tcp_send_fin(sk);
  }
  sk_wake(sk);
  mutex_unlock(&sk->lock);
  return 0;
}

static uint32_t tcp_poll(struct sock *sk) {
  struct tcp_sock *tp = tcp_sk(sk);
  uint8_t state = __atomic_load_n(&sk->state, __ATOMIC_ACQUIRE);
  if (state == TCP_LISTEN)
    return __atomic_load_n(&tp->accept_head, __ATOMIC_ACQUIRE) ? KPOLLIN : 0;
  uint32_t mask = 0;
  if (__atomic_load_n(&sk->err, __ATOMIC_ACQUIRE))
    mask |= KPOLLERR;
  if (sk->shutdown == (RCV_SHUTDOWN | SEND_SHUTDOWN) || state == TCP_CLOSE)
    mask |= KPOLLHUP;
  if (tp->rx.length || tp->fin_received || (sk->shutdown & RCV_SHUTDOWN))
    mask |= KPOLLIN;
  if (state == TCP_SYN_SENT || state == TCP_SYN_RECV)
    return mask;
  if (connected_state(state) && !(sk->shutdown & SEND_SHUTDOWN)) {
    uint32_t limit = send_limit(sk);
    if (tp->tx.length < limit - limit / 3U)
      mask |= KPOLLOUT;
  } else if (state == TCP_CLOSE) {
    mask |= KPOLLOUT | KPOLLIN;
  }
  return mask;
}

static int32_t tcp_pending(struct sock *sk) {
  if (sk->state == TCP_LISTEN)
    return -KERR_INVAL;
  return (int32_t)tcp_sk(sk)->rx.length;
}

static int32_t tcp_ioctl(struct sock *sk, uint32_t command, uint64_t argument) {
  struct tcp_sock *tp = tcp_sk(sk);
  int32_t value;
  if (command == SIOCOUTQ)
    value = (int32_t)tp->tx.length;
  else if (command == SIOCOUTQNSD)
    value = (int32_t)tcp_unsent(tp);
  else
    return -KERR_NOTTY;
  memcpy((void *)(uintptr_t)argument, &value, sizeof(value));
  return 0;
}

static int32_t tcp_listen(struct sock *sk, int32_t backlog) {
  struct tcp_sock *tp = tcp_sk(sk);
  if (backlog < 1)
    backlog = 1;
  if ((uint32_t)backlog > TCP_BACKLOG_MAX)
    backlog = (int32_t)TCP_BACKLOG_MAX;
  mutex_lock(&sk->lock);
  if (sk->state == TCP_LISTEN) {
    tp->backlog = (uint32_t)backlog;
    mutex_unlock(&sk->lock);
    return 0;
  }
  if (sk->state != TCP_CLOSE) {
    mutex_unlock(&sk->lock);
    return -KERR_INVAL;
  }
  int32_t status = tcp_bind_port(sk, inet_sk(sk)->sport);
  if (status) {
    mutex_unlock(&sk->lock);
    return status;
  }
  tp->backlog = (uint32_t)backlog;
  tcp_set_state(sk, TCP_LISTEN);
  tcp_hash(sk);
  mutex_unlock(&sk->lock);
  return 0;
}

static bool accept_ready(struct sock *sk, void *argument) {
  (void)argument;
  return tcp_sk(sk)->accept_head || sk->state != TCP_LISTEN || sk->err;
}

static struct sock *tcp_accept(struct sock *sk, bool nonblock, int32_t *error) {
  struct tcp_sock *tp = tcp_sk(sk);
  mutex_lock(&sk->lock);
  if (sk->state != TCP_LISTEN) {
    mutex_unlock(&sk->lock);
    *error = -KERR_INVAL;
    return 0;
  }
  *error = sk_wait(sk, sock_rcv_deadline(sk, nonblock), accept_ready, 0);
  if (*error) {
    mutex_unlock(&sk->lock);
    return 0;
  }
  struct tcp_sock *child = tp->accept_head;
  if (!child) {
    mutex_unlock(&sk->lock);
    *error = sk->state != TCP_LISTEN ? -KERR_INVAL : -KERR_AGAIN;
    return 0;
  }
  tp->accept_head = child->accept_next;
  if (!tp->accept_head)
    tp->accept_tail = 0;
  tp->accept_count--;
  child->accept_next = 0;
  mutex_unlock(&sk->lock);
  return tcp_to_sk(child);
}

static int32_t set_int(const void *value, uint32_t length, int32_t *out) {
  if (length < sizeof(int32_t))
    return -KERR_INVAL;
  memcpy(out, value, sizeof(*out));
  return 0;
}

static int32_t tcp_setsockopt(struct sock *sk, int32_t level, int32_t name,
                              const void *value, uint32_t length) {
  struct tcp_sock *tp = tcp_sk(sk);
  if (level == SOL_SOCKET) {
    if (name == SO_KEEPALIVE) {
      mutex_lock(&sk->lock);
      tcp_reset_keepalive(sk);
      mutex_unlock(&sk->lock);
    }
    return 0;
  }
  if (level != SOL_TCP)
    return -KERR_NOPROTOOPT;
  if (name == TCP_CONGESTION) {
    char wanted[16] = {0};
    memcpy(wanted, value, length < sizeof(wanted) - 1 ? length : sizeof(wanted) - 1);
    return strcmp(wanted, "reno") == 0 ? 0 : -KERR_NOENT;
  }
  int32_t number;
  int32_t status = set_int(value, length, &number);
  if (status)
    return status;
  mutex_lock(&sk->lock);
  status = 0;
  switch (name) {
  case TCP_NODELAY:
    tp->nodelay = number != 0;
    if (tp->nodelay)
      tcp_write_xmit(sk);
    break;
  case TCP_CORK:
    tp->cork = number != 0;
    if (!tp->cork)
      tcp_write_xmit(sk);
    break;
  case TCP_MAXSEG:
    if (number && (number < (int32_t)TCP_MIN_MSS || number > 65535))
      status = -KERR_INVAL;
    else
      tp->user_mss = (uint32_t)number;
    break;
  case TCP_KEEPIDLE:
  case TCP_KEEPINTVL:
  case TCP_KEEPCNT:
    if (number < 1 || number > 32767) {
      status = -KERR_INVAL;
      break;
    }
    if (name == TCP_KEEPIDLE)
      tp->keepidle_s = (uint32_t)number;
    else if (name == TCP_KEEPINTVL)
      tp->keepintvl_s = (uint32_t)number;
    else
      tp->keepcnt = (uint32_t)number;
    tcp_reset_keepalive(sk);
    break;
  case TCP_SYNCNT:
    if (number < 1 || number > 127)
      status = -KERR_INVAL;
    else
      tp->syn_retries = (uint32_t)number;
    break;
  case TCP_LINGER2:
    tp->linger2_ms = number <= 0 ? 0 : (uint32_t)number * 1000U;
    break;
  case TCP_WINDOW_CLAMP:
    tp->window_clamp = number < 0 ? 0 : (uint32_t)number;
    break;
  case TCP_QUICKACK:
    tp->quickack = number != 0;
    if (tp->quickack && tp->delack_at)
      tcp_send_ack(sk);
    break;
  case TCP_USER_TIMEOUT:
    if (number < 0)
      status = -KERR_INVAL;
    else
      tp->user_timeout_ms = (uint32_t)number;
    break;
  case TCP_NOTSENT_LOWAT:
    tp->notsent_lowat = number < 0 ? 0 : (uint32_t)number;
    break;
  case TCP_DEFER_ACCEPT:
  case TCP_FASTOPEN:
    break;
  default:
    status = -KERR_NOPROTOOPT;
    break;
  }
  mutex_unlock(&sk->lock);
  return status;
}

struct tcp_info_k {
  uint8_t state;
  uint8_t ca_state;
  uint8_t retransmits;
  uint8_t probes;
  uint8_t backoff;
  uint8_t options;
  uint8_t wscale;
  uint8_t delivery_rate_app_limited;
  uint32_t rto;
  uint32_t ato;
  uint32_t snd_mss;
  uint32_t rcv_mss;
  uint32_t unacked;
  uint32_t sacked;
  uint32_t lost;
  uint32_t retrans;
  uint32_t fackets;
  uint32_t last_data_sent;
  uint32_t last_ack_sent;
  uint32_t last_data_recv;
  uint32_t last_ack_recv;
  uint32_t pmtu;
  uint32_t rcv_ssthresh;
  uint32_t rtt;
  uint32_t rttvar;
  uint32_t snd_ssthresh;
  uint32_t snd_cwnd;
  uint32_t advmss;
  uint32_t reordering;
  uint32_t rcv_rtt;
  uint32_t rcv_space;
  uint32_t total_retrans;
};

static int32_t tcp_getsockopt(struct sock *sk, int32_t level, int32_t name, void *value,
                              uint32_t *length) {
  struct tcp_sock *tp = tcp_sk(sk);
  if (level != SOL_TCP)
    return -KERR_NOPROTOOPT;
  if (name == TCP_INFO) {
    struct tcp_info_k info;
    memset(&info, 0, sizeof(info));
    mutex_lock(&sk->lock);
    info.state = sk->state;
    info.ca_state = tp->in_recovery ? 3 : 0;
    info.retransmits = tp->retries;
    info.probes = tp->probes;
    info.backoff = tp->backoff;
    info.options = (uint8_t)((tp->sack_ok ? 2U : 0U) | (tp->wscale_ok ? 4U : 0U));
    info.wscale = (uint8_t)((tp->snd_wscale & 0xFU) | (tp->rcv_wscale << 4));
    info.rto = tp->rto_ms * 1000U;
    info.ato = TCP_DELACK_MS * 1000U;
    info.snd_mss = tp->mss;
    info.rcv_mss = tp->advmss;
    info.unacked = tp->mss ? tcp_in_flight(tp) / tp->mss : 0;
    info.pmtu = tp->route.mtu;
    info.rtt = tp->srtt_ms * 1000U;
    info.rttvar = tp->rttvar_ms * 1000U;
    info.snd_ssthresh = tp->mss ? tp->ssthresh / tp->mss : 0;
    info.snd_cwnd = tp->mss ? tp->cwnd / tp->mss : 0;
    info.advmss = tp->advmss;
    info.reordering = 3;
    info.rcv_space = tp->rx.capacity;
    info.total_retrans = tp->total_retrans;
    mutex_unlock(&sk->lock);
    uint32_t n = min_u32(*length, (uint32_t)sizeof(info));
    memcpy(value, &info, n);
    *length = n;
    return 0;
  }
  if (name == TCP_CONGESTION) {
    static const char reno[] = "reno";
    uint32_t n = min_u32(*length, (uint32_t)sizeof(reno));
    memcpy(value, reno, n);
    *length = n;
    return 0;
  }
  int32_t result;
  switch (name) {
  case TCP_NODELAY:
    result = tp->nodelay;
    break;
  case TCP_CORK:
    result = tp->cork;
    break;
  case TCP_MAXSEG:
    result = (int32_t)(tp->user_mss ? tp->user_mss : tp->mss);
    break;
  case TCP_KEEPIDLE:
    result = (int32_t)(tp->keepidle_s ? tp->keepidle_s : TCP_KEEPALIVE_TIME_S);
    break;
  case TCP_KEEPINTVL:
    result = (int32_t)(tp->keepintvl_s ? tp->keepintvl_s : TCP_KEEPALIVE_INTVL_S);
    break;
  case TCP_KEEPCNT:
    result = (int32_t)(tp->keepcnt ? tp->keepcnt : TCP_KEEPALIVE_PROBES);
    break;
  case TCP_SYNCNT:
    result = (int32_t)(tp->syn_retries ? tp->syn_retries : TCP_SYN_RETRIES);
    break;
  case TCP_LINGER2:
    result = (int32_t)((tp->linger2_ms ? tp->linger2_ms : TCP_FIN_TIMEOUT_MS) / 1000U);
    break;
  case TCP_WINDOW_CLAMP:
    result = (int32_t)tp->window_clamp;
    break;
  case TCP_QUICKACK:
    result = tp->quickack;
    break;
  case TCP_USER_TIMEOUT:
    result = (int32_t)tp->user_timeout_ms;
    break;
  case TCP_NOTSENT_LOWAT:
    result = (int32_t)tp->notsent_lowat;
    break;
  default:
    return -KERR_NOPROTOOPT;
  }
  if (*length < sizeof(int32_t))
    return -KERR_INVAL;
  memcpy(value, &result, sizeof(result));
  *length = sizeof(result);
  return 0;
}

static int32_t tcp_connect(struct sock *sk, const void *address, uint32_t length,
                           bool nonblock) {
  (void)nonblock;
  uint32_t host;
  uint16_t port;
  int32_t status = inet_address_read(address, length, &host, &port);
  if (status)
    return status;
  mutex_lock(&sk->lock);
  status = tcp_v4_connect(sk, host, port);
  mutex_unlock(&sk->lock);
  return status;
}

struct proto tcp_prot = {
    .name = "TCP",
    .obj_size = sizeof(struct tcp_sock),
    .init = tcp_init_sock,
    .destroy = tcp_destroy,
    .close = tcp_close,
    .connect = tcp_connect,
    .accept = tcp_accept,
    .listen = tcp_listen,
    .shutdown = tcp_shutdown,
    .setsockopt = tcp_setsockopt,
    .getsockopt = tcp_getsockopt,
    .sendmsg = tcp_sendmsg,
    .recvmsg = tcp_recvmsg,
    .poll = tcp_poll,
    .pending = tcp_pending,
    .ioctl = tcp_ioctl,
    .unhash = tcp_unhash,
};

static void show_tcp(struct seq_out *out) {
  struct tcp_sock_info *list;
  uint32_t total = tcp_snapshot(&list);
  seq_printf(out, "  sl  local_address rem_address   st tx_queue rx_queue tr tm->when retrnsmt   uid  timeout inode\n");
  for (uint32_t i = 0; i < total; i++) {
    const struct tcp_sock_info *s = &list[i];
    seq_printf(out, "%4u: %08X:%04X %08X:%04X %02X %08X:%08X 00:00000000 %08X %5u %8u 0 rto %u srtt %u cwnd %u pid %u\n",
               i, inet_htonl(s->local_address), s->local_port, inet_htonl(s->remote_address),
               s->remote_port, s->state, s->tx_queue, s->rx_queue, s->retransmits,
               s->owner_uid, s->orphan ? 1U : 0U, s->rto_ms, s->srtt_ms, s->cwnd,
               s->owner_pid);
  }
  kfree(list);
}

static struct proc_dir_entry tcp_entry = {.name = "tcp", .show = show_tcp};

void tcp_init(void) {
  tcp_v4_init();
  proc_net_register(&tcp_entry);
}
