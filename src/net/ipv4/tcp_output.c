// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 */
#include <drivers/interrupts/timer.h>
#include <lib/string.h>
#include <net/checksum.h>
#include <net/debug.h>
#include <net/ip.h>
#include <net/snmp.h>
#include <net/tcp.h>
#include <uapi/kernel/errno.h>

static uint32_t min_u32(uint32_t a, uint32_t b) { return a < b ? a : b; }

uint32_t tcp_in_flight(const struct tcp_sock *tp) { return tp->snd_nxt - tp->snd_una; }

uint32_t tcp_unsent(const struct tcp_sock *tp) {
  uint32_t offset = tp->snd_nxt - tp->snd_una;
  return offset >= tp->tx.length ? 0 : tp->tx.length - offset;
}

uint32_t tcp_mss_for_route(const struct rtable *route) {
  uint32_t mtu = route->mtu ? route->mtu : (route->device ? route->device->mtu : 576U);
  uint32_t mss = mtu > IP_HEADER_MIN + TCP_HEADER_LENGTH ? mtu - IP_HEADER_MIN - TCP_HEADER_LENGTH
                                                        : TCP_MIN_MSS;
  return mss < TCP_MIN_MSS ? TCP_MIN_MSS : mss;
}

void tcp_sync_mss(struct sock *sk, uint32_t pmtu) {
  struct tcp_sock *tp = tcp_sk(sk);
  uint32_t limit = pmtu > IP_HEADER_MIN + TCP_HEADER_LENGTH + TCP_MIN_MSS
                       ? pmtu - IP_HEADER_MIN - TCP_HEADER_LENGTH
                       : TCP_MIN_MSS;
  if (tp->mss > limit)
    tp->mss = limit;
  if (tp->user_mss && tp->mss > tp->user_mss)
    tp->mss = tp->user_mss;
  if (tp->mss < TCP_MIN_MSS)
    tp->mss = TCP_MIN_MSS;
}

uint32_t tcp_receive_window(struct sock *sk) {
  struct tcp_sock *tp = tcp_sk(sk);
  uint32_t capacity = tp->rx.capacity ? tp->rx.capacity : TCP_RING_MIN;
  uint32_t free_space = capacity > tp->rx.length ? capacity - tp->rx.length : 0;
  if (tp->window_clamp && free_space > tp->window_clamp)
    free_space = tp->window_clamp;
  if (free_space < min_u32(capacity / 2U, tp->mss ? tp->mss : TCP_DEFAULT_MSS))
    free_space = 0;
  uint32_t scale = tp->wscale_ok ? tp->rcv_wscale : 0;
  uint32_t limit = 65535U << scale;
  if (free_space > limit)
    free_space = limit;
  free_space &= ~((1U << scale) - 1U);
  uint32_t promised = tp->rcv_adv - tp->rcv_nxt;
  if (SEQ_GT(tp->rcv_adv, tp->rcv_nxt) && free_space < promised)
    free_space = promised;
  return free_space;
}

static uint32_t write_sack(const struct tcp_sock *tp, uint8_t *options) {
  uint32_t count = 0;
  uint8_t *block = options + 4;
  for (uint32_t pass = 0; pass < 2; pass++)
    for (const struct tcp_range *r = tp->ranges; r && count < TCP_SACK_BLOCKS_MAX; r = r->next) {
      bool recent = SEQ_LEQ(r->start, tp->recent_sequence) && SEQ_LT(tp->recent_sequence, r->end);
      if (recent != (pass == 0))
        continue;
      net_write_be32(block, r->start);
      net_write_be32(block + 4, r->end);
      block += 8;
      count++;
    }
  options[0] = options[1] = TCPOPT_NOP;
  options[2] = TCPOPT_SACK;
  options[3] = (uint8_t)(2U + 8U * count);
  return 4U + 8U * count;
}

static uint32_t write_options(const struct tcp_sock *tp, uint8_t flags,
                              uint32_t data_length, uint8_t *options) {
  if (flags & TCPHDR_SYN) {
    uint32_t length = 0;
    options[length++] = TCPOPT_MSS;
    options[length++] = 4;
    net_write_be16(options + length, (uint16_t)tp->advmss);
    length += 2;
    bool reply = (flags & TCPHDR_ACK) != 0;
    if (!reply || tp->wscale_ok) {
      options[length++] = TCPOPT_NOP;
      options[length++] = TCPOPT_WINDOW;
      options[length++] = 3;
      options[length++] = tp->rcv_wscale;
    }
    if (!reply || tp->sack_ok) {
      options[length++] = TCPOPT_NOP;
      options[length++] = TCPOPT_NOP;
      options[length++] = TCPOPT_SACK_PERM;
      options[length++] = 2;
    }
    return length;
  }
  if (tp->sack_ok && tp->ranges && !data_length && (flags & TCPHDR_ACK))
    return write_sack(tp, options);
  return 0;
}

static bool route_ready(struct sock *sk) {
  struct tcp_sock *tp = tcp_sk(sk);
  if (tp->route_valid && tp->route.device && netif_running(tp->route.device))
    return true;
  struct inet_sock *inet = inet_sk(sk);
  struct rtable route;
  if (ip_route_output(inet->daddr, inet->saddr, sk->bound_dev_if, &route))
    return false;
  tp->route = route;
  tp->route_valid = true;
  return true;
}

bool tcp_transmit_segment(struct sock *sk, uint32_t seq, uint8_t flags,
                          uint32_t offset, uint32_t length) {
  struct tcp_sock *tp = tcp_sk(sk);
  struct inet_sock *inet = inet_sk(sk);
  if (!route_ready(sk)) {
    sk->err_soft = KERR_NETUNREACH;
    return false;
  }
  uint8_t options[TCP_OPTIONS_MAX];
  uint32_t options_length = write_options(tp, flags, length, options);
  uint32_t header_length = TCP_HEADER_LENGTH + options_length;
  uint32_t total = header_length + length;
  struct net_buffer *buffer = net_buffer_alloc(total);
  if (!buffer)
    return false;
  uint8_t *segment = net_buffer_append(buffer, total);
  uint32_t window = (flags & TCPHDR_SYN) ? min_u32(tcp_receive_window(sk), 65535U)
                                         : tcp_receive_window(sk);
  uint32_t field = (flags & TCPHDR_SYN) || !tp->wscale_ok ? window : window >> tp->rcv_wscale;
  if (field > 65535U)
    field = 65535U;
  net_write_be16(segment, inet->sport);
  net_write_be16(segment + 2, inet->dport);
  net_write_be32(segment + 4, seq);
  net_write_be32(segment + 8, (flags & TCPHDR_ACK) ? tp->rcv_nxt : 0);
  segment[12] = (uint8_t)((header_length / 4U) << 4);
  segment[13] = flags;
  net_write_be16(segment + 14, (uint16_t)field);
  net_write_be16(segment + 16, 0);
  net_write_be16(segment + 18, 0);
  memcpy(segment + TCP_HEADER_LENGTH, options, options_length);
  if (length)
    tcp_ring_read(&tp->tx, offset, segment + header_length, length);
  net_write_be16(segment + 16,
                 csum_tcpudp_magic(tp->route.source, inet->daddr, total, IPPROTO_TCP,
                                   csum_partial(segment, total, 0)));
  buffer->transport_header = segment;
  NET_INC(tcp_statistics, OutSegs);
  if (flags & TCPHDR_RST)
    NET_INC(tcp_statistics, OutRsts);
  int32_t status = ip_send_sk(sk, buffer, inet->daddr, IPPROTO_TCP, &tp->route);
  if (flags & TCPHDR_ACK) {
    uint32_t effective = (flags & TCPHDR_SYN) || !tp->wscale_ok ? field : field << tp->rcv_wscale;
    tp->rcv_wnd = effective;
    tp->rcv_adv = tp->rcv_nxt + effective;
    tp->delack_at = 0;
    tp->unacked_segments = 0;
    tp->ack_pending = false;
  }
  if (status == -KERR_MSGSIZE) {
    tcp_sync_mss(sk, ipv4_pmtu(inet->daddr, tp->route.device));
    return false;
  }
  return status == 0 || status == -KERR_NOBUFS;
}

void tcp_send_ack(struct sock *sk) {
  struct tcp_sock *tp = tcp_sk(sk);
  if (!tcp_transmit_segment(sk, tp->snd_nxt, TCPHDR_ACK, 0, 0))
    tp->ack_pending = true;
}

void tcp_send_delayed_ack(struct sock *sk) {
  struct tcp_sock *tp = tcp_sk(sk);
  if (tp->quickack || tp->unacked_segments >= 2 || tp->ranges) {
    tcp_send_ack(sk);
    return;
  }
  if (!tp->delack_at)
    tp->delack_at = timer_ticks() + TCP_DELACK_MS;
}

void tcp_send_syn(struct sock *sk) {
  struct tcp_sock *tp = tcp_sk(sk);
  uint8_t flags = TCPHDR_SYN;
  if (sk->state == TCP_SYN_RECV)
    flags |= TCPHDR_ACK;
  (void)tcp_transmit_segment(sk, tp->iss, flags, 0, 0);
}

void tcp_send_active_reset(struct sock *sk) {
  struct tcp_sock *tp = tcp_sk(sk);
  (void)tcp_transmit_segment(sk, tp->snd_nxt, TCPHDR_RST | TCPHDR_ACK, 0, 0);
}

void tcp_send_probe(struct sock *sk) {
  struct tcp_sock *tp = tcp_sk(sk);
  (void)tcp_transmit_segment(sk, tp->snd_una - 1U, TCPHDR_ACK, 0, 0);
}

static bool can_output(const struct sock *sk) {
  return sk->state == TCP_ESTABLISHED || sk->state == TCP_CLOSE_WAIT ||
         sk->state == TCP_FIN_WAIT1 || sk->state == TCP_CLOSING ||
         sk->state == TCP_LAST_ACK;
}

static void note_rtt(struct tcp_sock *tp, uint32_t end) {
  if (tp->rtt_active)
    return;
  tp->rtt_active = true;
  tp->rtt_seq = end;
  tp->rtt_start = timer_ticks();
}

void tcp_write_xmit(struct sock *sk) {
  struct tcp_sock *tp = tcp_sk(sk);
  if (!can_output(sk))
    return;
  uint32_t window = min_u32(tp->snd_wnd, tp->cwnd);
  for (;;) {
    uint32_t in_flight = tcp_in_flight(tp);
    uint32_t unsent = tcp_unsent(tp);
    if (!unsent)
      break;
    uint32_t length = min_u32(unsent, tp->mss);
    if (in_flight >= window) {
      if (tp->snd_wnd == 0 && in_flight == 0 && !tp->persist_at)
        tp->persist_at = timer_ticks() + tp->rto_ms;
      break;
    }
    length = min_u32(length, window - in_flight);
    bool partial = length < tp->mss;
    if (partial && in_flight > 0 && (!tp->nodelay || tp->cork))
      break;
    if (partial && length < unsent && in_flight > 0)
      break;
    bool last = length == unsent;
    if (!tcp_transmit_segment(sk, tp->snd_nxt, TCPHDR_ACK | (last ? TCPHDR_PSH : 0),
                              in_flight, length))
      break;
    if (SEQ_GT(tp->snd_nxt + length, tp->snd_max))
      note_rtt(tp, tp->snd_nxt + length);
    tp->snd_nxt += length;
    if (SEQ_GT(tp->snd_nxt, tp->snd_max))
      tp->snd_max = tp->snd_nxt;
    tp->persist_at = 0;
    if (!tp->retransmit_at)
      tcp_rearm_retransmit(sk);
  }
  if (tp->fin_queued && !tcp_unsent(tp) && !(tp->fin_sent && SEQ_GT(tp->snd_nxt, tp->fin_seq))) {
    if (!tp->fin_sent) {
      tp->fin_sent = true;
      tp->fin_seq = tp->snd_nxt;
    }
    if (tp->snd_nxt != tp->fin_seq)
      return;
    if (!tcp_transmit_segment(sk, tp->fin_seq, TCPHDR_ACK | TCPHDR_FIN, 0, 0)) {
      if (!tp->retransmit_at)
        tcp_rearm_retransmit(sk);
      return;
    }
    tp->snd_nxt = tp->fin_seq + 1U;
    if (SEQ_GT(tp->snd_nxt, tp->snd_max))
      tp->snd_max = tp->snd_nxt;
    if (sk->state == TCP_ESTABLISHED)
      tcp_set_state(sk, TCP_FIN_WAIT1);
    else if (sk->state == TCP_CLOSE_WAIT)
      tcp_set_state(sk, TCP_LAST_ACK);
    if (!tp->retransmit_at)
      tcp_rearm_retransmit(sk);
  }
}

void tcp_send_fin(struct sock *sk) {
  struct tcp_sock *tp = tcp_sk(sk);
  tp->fin_queued = true;
  tcp_write_xmit(sk);
}

void tcp_retransmit_head(struct sock *sk) {
  struct tcp_sock *tp = tcp_sk(sk);
  uint32_t flight = tcp_in_flight(tp);
  if (!flight)
    return;
  NET_INC(tcp_statistics, RetransSegs);
  tp->total_retrans++;
  tp->rtt_active = false;
  uint32_t data_in_flight = flight;
  if (tp->fin_sent && SEQ_GT(tp->snd_nxt, tp->fin_seq))
    data_in_flight--;
  uint32_t length = min_u32(min_u32(tp->tx.length, tp->mss), data_in_flight);
  if (length) {
    (void)tcp_transmit_segment(sk, tp->snd_una, TCPHDR_ACK, 0, length);
    return;
  }
  if (tp->fin_sent)
    (void)tcp_transmit_segment(sk, tp->fin_seq, TCPHDR_ACK | TCPHDR_FIN, 0, 0);
}
