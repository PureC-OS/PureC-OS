// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 */
#include <drivers/interrupts/timer.h>
#include <kernel/sync/spinlock.h>
#include <lib/string.h>
#include <mm/kmalloc.h>
#include <net/checksum.h>
#include <net/debug.h>
#include <net/icmp.h>
#include <net/inetdevice.h>
#include <net/ip.h>
#include <net/net.h>
#include <net/protocol.h>
#include <net/snmp.h>
#include <net/tcp.h>
#include <uapi/kernel/errno.h>

#define EHASH_SIZE 4096U
#define LHASH_SIZE 256U
#define BHASH_SIZE 1024U
#define EPHEMERAL_FIRST 32768U
#define EPHEMERAL_LAST 60999U
#define TIMER_PERIOD_MS 10U

struct tcp_mib tcp_statistics;

static spinlock_t hash_lock = SPINLOCK_INIT;
static struct sock *ehash[EHASH_SIZE];
static struct sock *lhash[LHASH_SIZE];
static struct tcp_sock *bhash[BHASH_SIZE];
static struct tcp_sock *all_head;
static uint32_t all_count;

static uint32_t ehash_index(uint32_t laddr, uint16_t lport, uint32_t raddr,
                            uint16_t rport) {
  uint32_t h = laddr * 0x9E3779B1U ^ raddr * 0x85EBCA77U ^
               ((uint32_t)lport << 16 | rport) * 0xC2B2AE3DU;
  h ^= h >> 16;
  return h % EHASH_SIZE;
}

static uint32_t sk_ehash(struct sock *sk) {
  struct inet_sock *inet = inet_sk(sk);
  return ehash_index(inet->rcv_saddr, inet->sport, inet->daddr, inet->dport);
}

static struct sock *ehash_find_locked(uint32_t laddr, uint16_t lport, uint32_t raddr,
                                      uint16_t rport) {
  for (struct sock *sk = ehash[ehash_index(laddr, lport, raddr, rport)]; sk;
       sk = sk->hash_next) {
    struct inet_sock *inet = inet_sk(sk);
    if (inet->sport == lport && inet->dport == rport && inet->daddr == raddr &&
        inet->rcv_saddr == laddr)
      return sk;
  }
  return 0;
}

static struct sock *listener_find_locked(uint32_t laddr, uint16_t lport, int32_t iif) {
  struct sock *best = 0;
  int32_t best_score = -1;
  for (struct sock *sk = lhash[lport % LHASH_SIZE]; sk; sk = sk->hash_next) {
    struct inet_sock *inet = inet_sk(sk);
    if (inet->sport != lport || sk->state != TCP_LISTEN)
      continue;
    int32_t score = 1;
    if (inet->rcv_saddr) {
      if (inet->rcv_saddr != laddr)
        continue;
      score += 2;
    }
    if (sk->bound_dev_if) {
      if (sk->bound_dev_if != iif)
        continue;
      score += 2;
    }
    if (score > best_score) {
      best = sk;
      best_score = score;
    }
  }
  return best;
}

static void unlink_chain(struct sock **head, struct sock *sk) {
  for (struct sock **link = head; *link; link = &(*link)->hash_next)
    if (*link == sk) {
      *link = sk->hash_next;
      sk->hash_next = 0;
      return;
    }
}

void tcp_hash(struct sock *sk) {
  struct tcp_sock *tp = tcp_sk(sk);
  uint64_t irq = spin_lock_irqsave(&hash_lock);
  if (tp->hashed) {
    spin_unlock_irqrestore(&hash_lock, irq);
    return;
  }
  if (sk->state == TCP_LISTEN) {
    uint32_t bucket = inet_sk(sk)->sport % LHASH_SIZE;
    sk->hash_next = lhash[bucket];
    lhash[bucket] = sk;
  } else {
    uint32_t bucket = sk_ehash(sk);
    sk->hash_next = ehash[bucket];
    ehash[bucket] = sk;
    tp->all_prev = 0;
    tp->all_next = all_head;
    if (all_head)
      all_head->all_prev = tp;
    all_head = tp;
    all_count++;
  }
  tp->hashed = true;
  spin_unlock_irqrestore(&hash_lock, irq);
  sock_hold(sk);
}

static void unbind_locked(struct tcp_sock *tp) {
  if (!tp->bound)
    return;
  uint32_t bucket = inet_sk(tcp_to_sk(tp))->sport % BHASH_SIZE;
  for (struct tcp_sock **link = &bhash[bucket]; *link; link = &(*link)->bind_next)
    if (*link == tp) {
      *link = tp->bind_next;
      break;
    }
  tp->bind_next = 0;
  tp->bound = false;
}

void tcp_unhash(struct sock *sk) {
  struct tcp_sock *tp = tcp_sk(sk);
  uint64_t irq = spin_lock_irqsave(&hash_lock);
  bool was_hashed = tp->hashed;
  if (tp->hashed) {
    bool in_listen = false;
    uint32_t lbucket = inet_sk(sk)->sport % LHASH_SIZE;
    for (struct sock *s = lhash[lbucket]; s; s = s->hash_next)
      if (s == sk)
        in_listen = true;
    if (in_listen) {
      unlink_chain(&lhash[lbucket], sk);
    } else {
      unlink_chain(&ehash[sk_ehash(sk)], sk);
      if (tp->all_prev)
        tp->all_prev->all_next = tp->all_next;
      else if (all_head == tp)
        all_head = tp->all_next;
      if (tp->all_next)
        tp->all_next->all_prev = tp->all_prev;
      tp->all_next = tp->all_prev = 0;
      all_count--;
    }
    tp->hashed = false;
  }
  unbind_locked(tp);
  spin_unlock_irqrestore(&hash_lock, irq);
  if (was_hashed)
    sock_put(sk);
}

bool tcp_rehash_connected(struct sock *sk) {
  struct inet_sock *inet = inet_sk(sk);
  uint64_t irq = spin_lock_irqsave(&hash_lock);
  bool unique = !ehash_find_locked(inet->rcv_saddr, inet->sport, inet->daddr, inet->dport);
  spin_unlock_irqrestore(&hash_lock, irq);
  return unique;
}

static bool addresses_overlap(struct sock *a, struct sock *b) {
  uint32_t x = inet_sk(a)->rcv_saddr, y = inet_sk(b)->rcv_saddr;
  if (x && y && x != y)
    return false;
  if (a->bound_dev_if && b->bound_dev_if && a->bound_dev_if != b->bound_dev_if)
    return false;
  return true;
}

static bool bind_conflict_locked(struct sock *sk, uint16_t port) {
  for (struct tcp_sock *other = bhash[port % BHASH_SIZE]; other; other = other->bind_next) {
    struct sock *osk = tcp_to_sk(other);
    if (osk == sk || inet_sk(osk)->sport != port || !addresses_overlap(sk, osk))
      continue;
    if (sock_flag(sk, SOCK_REUSEPORT_FLAG) && sock_flag(osk, SOCK_REUSEPORT_FLAG) &&
        sk->owner_uid == osk->owner_uid)
      continue;
    if (sock_flag(sk, SOCK_REUSEADDR_FLAG) &&
        (osk->state == TCP_TIME_WAIT ||
         (sock_flag(osk, SOCK_REUSEADDR_FLAG) && osk->state != TCP_LISTEN)))
      continue;
    return true;
  }
  return false;
}

static bool port_empty_locked(uint16_t port) {
  for (struct tcp_sock *other = bhash[port % BHASH_SIZE]; other; other = other->bind_next)
    if (inet_sk(tcp_to_sk(other))->sport == port)
      return false;
  return true;
}

static void bind_locked(struct sock *sk, uint16_t port, bool autobind) {
  struct tcp_sock *tp = tcp_sk(sk);
  inet_sk(sk)->sport = port;
  tp->bind_next = bhash[port % BHASH_SIZE];
  bhash[port % BHASH_SIZE] = tp;
  tp->bound = true;
  tp->autobind = autobind;
}

int32_t tcp_bind_port(struct sock *sk, uint16_t port) {
  struct tcp_sock *tp = tcp_sk(sk);
  uint64_t irq = spin_lock_irqsave(&hash_lock);
  if (tp->bound) {
    uint16_t current = inet_sk(sk)->sport;
    spin_unlock_irqrestore(&hash_lock, irq);
    return port && port != current ? -KERR_INVAL : 0;
  }
  if (!port) {
    uint32_t range = EPHEMERAL_LAST - EPHEMERAL_FIRST + 1U;
    uint32_t offset = secure_port_offset(inet_sk(sk)->rcv_saddr, 0, 0) + (uint32_t)timer_ticks();
    for (uint32_t i = 0; i < range && !port; i++) {
      uint16_t candidate = (uint16_t)(EPHEMERAL_FIRST + (offset + i) % range);
      if (port_empty_locked(candidate))
        port = candidate;
    }
    if (!port) {
      spin_unlock_irqrestore(&hash_lock, irq);
      return -KERR_ADDRINUSE;
    }
  } else if (bind_conflict_locked(sk, port)) {
    spin_unlock_irqrestore(&hash_lock, irq);
    return -KERR_ADDRINUSE;
  }
  bind_locked(sk, port, false);
  spin_unlock_irqrestore(&hash_lock, irq);
  return 0;
}

static bool connect_port_ok_locked(struct sock *sk, uint16_t port) {
  for (struct tcp_sock *other = bhash[port % BHASH_SIZE]; other; other = other->bind_next)
    if (inet_sk(tcp_to_sk(other))->sport == port && !other->autobind)
      return false;
  struct inet_sock *inet = inet_sk(sk);
  return !ehash_find_locked(inet->rcv_saddr, port, inet->daddr, inet->dport);
}

static int32_t connect_bind(struct sock *sk) {
  struct tcp_sock *tp = tcp_sk(sk);
  struct inet_sock *inet = inet_sk(sk);
  uint64_t irq = spin_lock_irqsave(&hash_lock);
  if (tp->bound) {
    bool unique = !ehash_find_locked(inet->rcv_saddr, inet->sport, inet->daddr, inet->dport);
    spin_unlock_irqrestore(&hash_lock, irq);
    return unique ? 0 : -KERR_ADDRNOTAVAIL;
  }
  uint32_t range = EPHEMERAL_LAST - EPHEMERAL_FIRST + 1U;
  uint32_t offset = secure_port_offset(inet->rcv_saddr, inet->daddr, inet->dport) +
                    (uint32_t)timer_ticks() * 7U;
  for (uint32_t i = 0; i < range; i++) {
    uint16_t candidate = (uint16_t)(EPHEMERAL_FIRST + (offset + i) % range);
    if (!connect_port_ok_locked(sk, candidate))
      continue;
    bind_locked(sk, candidate, true);
    spin_unlock_irqrestore(&hash_lock, irq);
    return 0;
  }
  spin_unlock_irqrestore(&hash_lock, irq);
  return -KERR_ADDRNOTAVAIL;
}

uint8_t tcp_select_wscale(struct sock *sk) {
  uint32_t space = sock_flag(sk, SOCK_RCVBUF_LOCK) ? sk->rcvbuf : TCP_RMEM_MAX;
  uint8_t wscale = 0;
  while (wscale < TCP_MAX_WSCALE && (space >> wscale) > 65535U)
    wscale++;
  return wscale;
}

int32_t tcp_v4_connect(struct sock *sk, uint32_t address, uint16_t port) {
  struct tcp_sock *tp = tcp_sk(sk);
  struct inet_sock *inet = inet_sk(sk);
  if (!address && !port)
    return -KERR_INVAL;
  if (!port)
    return -KERR_ADDRNOTAVAIL;
  struct rtable route;
  int32_t status = ip_route_output(address, inet->saddr, sk->bound_dev_if, &route);
  if (status)
    return status;
  if (route.type == RTN_BROADCAST || route.type == RTN_MULTICAST)
    return -KERR_NETUNREACH;
  uint32_t old_saddr = inet->saddr, old_rcv = inet->rcv_saddr;
  if (!inet->saddr)
    inet->saddr = route.source;
  if (!inet->rcv_saddr)
    inet->rcv_saddr = inet->saddr;
  inet->daddr = route.destination;
  inet->dport = port;
  status = connect_bind(sk);
  if (status) {
    inet->saddr = old_saddr;
    inet->rcv_saddr = old_rcv;
    inet->daddr = 0;
    inet->dport = 0;
    return status;
  }
  tp->route = route;
  tp->route.source = inet->saddr;
  tp->route_valid = true;
  tp->advmss = tcp_mss_for_route(&route);
  tp->mss = tp->user_mss && tp->user_mss < tp->advmss ? tp->user_mss : tp->advmss;
  tp->rcv_wscale = tcp_select_wscale(sk);
  tp->wscale_ok = true;
  if (!tcp_ring_reserve(&tp->rx, TCP_RING_MIN))
    return -KERR_NOBUFS;
  tp->iss = secure_tcp_seq(inet->saddr, inet->daddr, inet->sport, inet->dport);
  tp->snd_una = tp->iss;
  tp->snd_nxt = tp->iss + 1U;
  tp->snd_max = tp->snd_nxt;
  tp->rcv_adv = 0;
  tp->rcv_nxt = 0;
  tp->retries = 0;
  tcp_set_state(sk, TCP_SYN_SENT);
  tcp_hash(sk);
  NET_INC(tcp_statistics, ActiveOpens);
  tp->rtt_start = timer_ticks();
  tcp_send_syn(sk);
  tcp_rearm_retransmit(sk);
  return 0;
}

void tcp_v4_send_reset(struct net_device *device, uint32_t local, uint32_t remote,
                       uint16_t local_port, uint16_t remote_port, uint32_t seq,
                       uint32_t ack, uint8_t flags) {
  (void)device;
  struct net_buffer *buffer = net_buffer_alloc(TCP_HEADER_LENGTH);
  if (!buffer)
    return;
  uint8_t *segment = net_buffer_append(buffer, TCP_HEADER_LENGTH);
  memset(segment, 0, TCP_HEADER_LENGTH);
  net_write_be16(segment, local_port);
  net_write_be16(segment + 2, remote_port);
  net_write_be32(segment + 4, seq);
  net_write_be32(segment + 8, ack);
  segment[12] = (TCP_HEADER_LENGTH / 4U) << 4;
  segment[13] = flags;
  net_write_be16(segment + 16, csum_tcpudp_magic(local, remote, TCP_HEADER_LENGTH, IPPROTO_TCP,
                                                 csum_partial(segment, TCP_HEADER_LENGTH, 0)));
  NET_INC(tcp_statistics, OutSegs);
  NET_INC(tcp_statistics, OutRsts);
  struct ip_send_args args = {.source = local,
                              .destination = remote,
                              .protocol = IPPROTO_TCP,
                              .pmtudisc = IP_PMTUDISC_DONT};
  (void)ip_send(buffer, &args);
}

static void reset_unknown(struct net_buffer *buffer, const struct tcp_segment *segment,
                          uint16_t local_port, uint16_t remote_port) {
  const struct ip_cb *cb = IPCB(buffer);
  if (segment->flags & TCPHDR_RST)
    return;
  if (segment->flags & TCPHDR_ACK) {
    tcp_v4_send_reset(buffer->device, cb->destination, cb->source, local_port, remote_port,
                      segment->ack, 0, TCPHDR_RST);
    return;
  }
  uint32_t length = segment->data_length + ((segment->flags & TCPHDR_SYN) ? 1U : 0U) +
                    ((segment->flags & TCPHDR_FIN) ? 1U : 0U);
  tcp_v4_send_reset(buffer->device, cb->destination, cb->source, local_port, remote_port, 0,
                    segment->seq + length, TCPHDR_RST | TCPHDR_ACK);
}

struct sock *tcp_listen_rcv(struct sock *listener, struct net_buffer *buffer,
                            const struct tcp_segment *segment) {
  struct tcp_sock *parent = tcp_sk(listener);
  const struct ip_cb *cb = IPCB(buffer);
  uint16_t remote_port = net_read_be16(buffer->transport_header);
  uint16_t local_port = net_read_be16(buffer->transport_header + 2);
  if (segment->flags & TCPHDR_RST)
    return 0;
  if (segment->flags & TCPHDR_ACK) {
    reset_unknown(buffer, segment, local_port, remote_port);
    return 0;
  }
  if (!(segment->flags & TCPHDR_SYN) || (segment->flags & TCPHDR_FIN))
    return 0;
  uint32_t pending = __atomic_load_n(&parent->syn_count, __ATOMIC_RELAXED) + parent->accept_count;
  if (pending >= parent->backlog) {
    NET_INC(tcp_statistics, ListenOverflows);
    NET_INC(tcp_statistics, ListenDrops);
    return 0;
  }
  struct rtable route;
  if (ip_route_output(cb->source, cb->destination, 0, &route)) {
    NET_INC(tcp_statistics, ListenDrops);
    return 0;
  }
  struct sock *sk = sk_alloc(AF_INET, &tcp_prot);
  if (!sk) {
    NET_INC(tcp_statistics, ListenDrops);
    return 0;
  }
  sk->type = SOCK_STREAM;
  sk->protocol = IPPROTO_TCP;
  sk->flags = listener->flags & (SOCK_KEEPALIVE_FLAG | SOCK_RCVBUF_LOCK | SOCK_SNDBUF_LOCK |
                                 SOCK_REUSEADDR_FLAG | SOCK_DEBUG_FLAG);
  sk->rcvbuf = listener->rcvbuf;
  sk->sndbuf = listener->sndbuf;
  sk->rcvtimeo_ms = listener->rcvtimeo_ms;
  sk->sndtimeo_ms = listener->sndtimeo_ms;
  sk->owner_uid = listener->owner_uid;
  sk->owner_pid = listener->owner_pid;
  if (tcp_init_sock(sk)) {
    sock_put(sk);
    return 0;
  }
  struct tcp_sock *tp = tcp_sk(sk);
  struct inet_sock *inet = inet_sk(sk);
  struct inet_sock *linet = inet_sk(listener);
  inet->saddr = inet->rcv_saddr = cb->destination;
  inet->daddr = cb->source;
  inet->sport = local_port;
  inet->dport = remote_port;
  inet->ttl = linet->ttl;
  inet->tos = linet->tos;
  tp->nodelay = parent->nodelay;
  tp->keepidle_s = parent->keepidle_s;
  tp->keepintvl_s = parent->keepintvl_s;
  tp->keepcnt = parent->keepcnt;
  tp->user_mss = parent->user_mss;
  tp->window_clamp = parent->window_clamp;
  tp->user_timeout_ms = parent->user_timeout_ms;
  tp->linger2_ms = parent->linger2_ms;
  tp->route = route;
  tp->route_valid = true;
  tp->advmss = tcp_mss_for_route(&route);
  if (tp->user_mss && tp->user_mss < tp->advmss)
    tp->advmss = tp->user_mss;
  tp->rcv_wscale = tcp_select_wscale(sk);
  tp->mss = segment->mss < tp->advmss ? segment->mss : tp->advmss;
  tp->wscale_ok = segment->wscale_ok;
  tp->snd_wscale = segment->wscale_ok ? segment->wscale : 0;
  if (!tp->wscale_ok)
    tp->rcv_wscale = 0;
  tp->sack_ok = segment->sack_ok;
  tp->irs = segment->seq;
  tp->rcv_nxt = segment->seq + 1U;
  tp->snd_wnd = segment->window;
  tp->snd_wl1 = segment->seq;
  tp->iss = secure_tcp_seq(inet->saddr, inet->daddr, inet->sport, inet->dport);
  tp->snd_una = tp->iss;
  tp->snd_nxt = tp->iss + 1U;
  tp->snd_max = tp->snd_nxt;
  if (!tcp_ring_reserve(&tp->rx, TCP_RING_MIN)) {
    sock_put(sk);
    return 0;
  }
  sock_hold(listener);
  tp->parent = parent;
  tp->counted_syn = true;
  __atomic_fetch_add(&parent->syn_count, 1, __ATOMIC_RELAXED);
  sk->state = TCP_SYN_RECV;
  uint64_t irq = spin_lock_irqsave(&hash_lock);
  bool duplicate = ehash_find_locked(inet->rcv_saddr, inet->sport, inet->daddr, inet->dport) != 0;
  if (!duplicate) {
    tp->bind_next = bhash[local_port % BHASH_SIZE];
    bhash[local_port % BHASH_SIZE] = tp;
    tp->bound = true;
    tp->autobind = true;
  }
  spin_unlock_irqrestore(&hash_lock, irq);
  if (duplicate) {
    tcp_done(sk);
    sock_put(sk);
    return 0;
  }
  tcp_hash(sk);
  NET_INC(tcp_statistics, PassiveOpens);
  mutex_lock(&sk->lock);
  tp->rtt_start = timer_ticks();
  tcp_send_syn(sk);
  tcp_rearm_retransmit(sk);
  mutex_unlock(&sk->lock);
  sock_put(sk);
  return sk;
}

void tcp_child_established(struct sock *child) {
  struct tcp_sock *tp = tcp_sk(child);
  struct tcp_sock *parent = tp->parent;
  if (!parent)
    return;
  struct sock *psk = tcp_to_sk(parent);
  sock_hold(child);
  mutex_lock(&psk->lock);
  bool ok = psk->state == TCP_LISTEN && !(psk->flags & SOCK_DEAD) &&
            parent->accept_count < parent->backlog;
  if (ok) {
    tp->accept_next = 0;
    if (parent->accept_tail)
      parent->accept_tail->accept_next = tp;
    else
      parent->accept_head = tp;
    parent->accept_tail = tp;
    parent->accept_count++;
    sk_wake(psk);
  }
  mutex_unlock(&psk->lock);
  mutex_lock(&child->lock);
  if (tp->counted_syn) {
    __atomic_fetch_sub(&parent->syn_count, 1, __ATOMIC_RELAXED);
    tp->counted_syn = false;
  }
  tp->parent = 0;
  if (!ok) {
    NET_INC(tcp_statistics, ListenOverflows);
    tcp_send_active_reset(child);
    tcp_done(child);
  }
  mutex_unlock(&child->lock);
  sock_put(psk);
  if (!ok)
    sock_put(child);
}

static void tcp_v4_rcv(struct net_buffer *buffer) {
  const struct ip_cb *cb = IPCB(buffer);
  if (cb->route_type != RTN_LOCAL) {
    NET_INC(tcp_statistics, InErrs);
    return;
  }
  if (buffer->length < TCP_HEADER_LENGTH) {
    NET_INC(tcp_statistics, InErrs);
    return;
  }
  if (csum_tcpudp_magic(cb->source, cb->destination, buffer->length, IPPROTO_TCP,
                        csum_partial(buffer->data, buffer->length, 0))) {
    NET_INC(tcp_statistics, InCsumErrors);
    NET_INC(tcp_statistics, InErrs);
    return;
  }
  struct tcp_segment segment;
  if (!tcp_parse_segment(buffer, &segment)) {
    NET_INC(tcp_statistics, InErrs);
    return;
  }
  buffer->transport_header = buffer->data;
  uint16_t remote_port = net_read_be16(buffer->data);
  uint16_t local_port = net_read_be16(buffer->data + 2);
  if (!remote_port || !local_port)
    return;
  NET_INC(tcp_statistics, InSegs);
  uint64_t irq = spin_lock_irqsave(&hash_lock);
  struct sock *sk = ehash_find_locked(cb->destination, local_port, cb->source, remote_port);
  if (!sk)
    sk = listener_find_locked(cb->destination, local_port, cb->iif);
  if (sk)
    sock_hold(sk);
  spin_unlock_irqrestore(&hash_lock, irq);
  if (!sk) {
    reset_unknown(buffer, &segment, local_port, remote_port);
    return;
  }
  mutex_lock(&sk->lock);
  if (sk->state == TCP_LISTEN) {
    (void)tcp_listen_rcv(sk, buffer, &segment);
    mutex_unlock(&sk->lock);
    sock_put(sk);
    return;
  }
  if (sk->state == TCP_CLOSE) {
    mutex_unlock(&sk->lock);
    sock_put(sk);
    reset_unknown(buffer, &segment, local_port, remote_port);
    return;
  }
  bool established = false;
  tcp_rcv_segment(sk, buffer, &segment, &established);
  mutex_unlock(&sk->lock);
  if (established)
    tcp_child_established(sk);
  sock_put(sk);
}

void tcp_err(const struct icmp_error_info *error) {
  if (error->transport_length < 8U)
    return;
  uint16_t local_port = net_read_be16(error->transport);
  uint16_t remote_port = net_read_be16(error->transport + 2);
  uint32_t seq = net_read_be32(error->transport + 4);
  uint64_t irq = spin_lock_irqsave(&hash_lock);
  struct sock *sk = ehash_find_locked(error->source, local_port, error->destination, remote_port);
  if (sk)
    sock_hold(sk);
  spin_unlock_irqrestore(&hash_lock, irq);
  if (!sk)
    return;
  mutex_lock(&sk->lock);
  struct tcp_sock *tp = tcp_sk(sk);
  bool in_window = SEQ_GEQ(seq, tp->snd_una) && SEQ_LT(seq, tp->snd_max);
  if (sk->state != TCP_CLOSE && sk->state != TCP_TIME_WAIT &&
      (in_window || sk->state == TCP_SYN_SENT)) {
    if (error->type == ICMP_DEST_UNREACH && error->code == ICMP_FRAG_NEEDED) {
      tcp_sync_mss(sk, ipv4_pmtu(error->destination, tp->route.device));
      tp->route_valid = false;
      tcp_retransmit_head(sk);
    } else if (error->error) {
      if ((sk->state == TCP_SYN_SENT || sk->state == TCP_SYN_RECV) && error->fatal) {
        sk->err = error->error;
        if (sk->state == TCP_SYN_SENT)
          NET_INC(tcp_statistics, AttemptFails);
        tcp_done(sk);
      } else if (inet_sk(sk)->recverr && error->fatal) {
        sk->err = error->error;
        sk_wake(sk);
      } else {
        sk->err_soft = error->error;
      }
    }
  }
  mutex_unlock(&sk->lock);
  sock_put(sk);
}

static struct sock **timer_vector;
static uint32_t timer_capacity;

static void tcp_timer_tick(uint64_t now) {
  uint64_t irq = spin_lock_irqsave(&hash_lock);
  uint32_t wanted = all_count;
  spin_unlock_irqrestore(&hash_lock, irq);
  if (wanted > timer_capacity) {
    uint32_t capacity = timer_capacity ? timer_capacity : 64U;
    while (capacity < wanted)
      capacity *= 2U;
    struct sock **grown = krealloc(timer_vector, capacity * sizeof(*grown));
    if (grown) {
      timer_vector = grown;
      timer_capacity = capacity;
    }
  }
  uint32_t total = 0;
  irq = spin_lock_irqsave(&hash_lock);
  for (struct tcp_sock *tp = all_head; tp && total < timer_capacity; tp = tp->all_next) {
    timer_vector[total++] = tcp_to_sk(tp);
    sock_hold(tcp_to_sk(tp));
  }
  spin_unlock_irqrestore(&hash_lock, irq);
  for (uint32_t i = 0; i < total; i++) {
    struct sock *sk = timer_vector[i];
    mutex_lock(&sk->lock);
    tcp_timers_run(sk, now);
    mutex_unlock(&sk->lock);
    sock_put(sk);
  }
}

uint32_t tcp_snapshot(struct tcp_sock_info **out) {
  *out = 0;
  uint64_t irq = spin_lock_irqsave(&hash_lock);
  uint32_t listeners = 0;
  for (uint32_t b = 0; b < LHASH_SIZE; b++)
    for (struct sock *sk = lhash[b]; sk; sk = sk->hash_next)
      listeners++;
  uint32_t capacity = all_count + listeners + 8U;
  spin_unlock_irqrestore(&hash_lock, irq);
  struct tcp_sock_info *list = kzalloc(capacity * sizeof(*list));
  if (!list)
    return 0;
  uint32_t total = 0;
  irq = spin_lock_irqsave(&hash_lock);
  for (uint32_t b = 0; b < LHASH_SIZE; b++)
    for (struct sock *sk = lhash[b]; sk && total < capacity; sk = sk->hash_next) {
      struct tcp_sock_info *i = &list[total++];
      struct tcp_sock *tp = tcp_sk(sk);
      i->state = sk->state;
      i->local_address = inet_sk(sk)->rcv_saddr;
      i->local_port = inet_sk(sk)->sport;
      i->rx_queue = tp->accept_count;
      i->tx_queue = tp->backlog;
      i->owner_pid = sk->owner_pid;
      i->owner_uid = sk->owner_uid;
      i->socket_id = sk->socket ? sk->socket->id : -1;
      i->flags = sk->flags;
      i->accept_count = tp->accept_count;
      i->backlog = tp->backlog;
    }
  for (struct tcp_sock *tp = all_head; tp && total < capacity; tp = tp->all_next) {
    struct sock *sk = tcp_to_sk(tp);
    struct tcp_sock_info *i = &list[total++];
    i->state = sk->state;
    i->local_address = inet_sk(sk)->rcv_saddr;
    i->remote_address = inet_sk(sk)->daddr;
    i->local_port = inet_sk(sk)->sport;
    i->remote_port = inet_sk(sk)->dport;
    i->rx_queue = tp->rx.length;
    i->tx_queue = tp->tx.length;
    i->cwnd = tp->cwnd;
    i->rto_ms = tp->rto_ms;
    i->srtt_ms = tp->srtt_ms;
    i->retransmits = tp->total_retrans;
    i->owner_pid = sk->owner_pid;
    i->owner_uid = sk->owner_uid;
    i->socket_id = sk->socket ? sk->socket->id : -1;
    i->orphan = (sk->flags & SOCK_DEAD) != 0;
    i->flags = sk->flags;
  }
  spin_unlock_irqrestore(&hash_lock, irq);
  *out = list;
  return total;
}

static const struct net_protocol tcp_protocol = {.handler = tcp_v4_rcv,
                                                 .err_handler = tcp_err};
static struct net_periodic tcp_periodic = {.name = "tcp", .run = tcp_timer_tick,
                                           .period_ms = TIMER_PERIOD_MS};

void tcp_v4_init(void) {
  (void)inet_add_protocol(&tcp_protocol, IPPROTO_TCP);
  net_register_periodic(&tcp_periodic);
}
