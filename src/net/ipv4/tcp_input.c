// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 */
#include <drivers/interrupts/timer.h>
#include <lib/string.h>
#include <mm/kmalloc.h>
#include <net/arp.h>
#include <net/checksum.h>
#include <net/debug.h>
#include <net/ip.h>
#include <net/snmp.h>
#include <net/tcp.h>
#include <uapi/kernel/errno.h>

static uint32_t min_u32(uint32_t a, uint32_t b) { return a < b ? a : b; }

bool tcp_parse_segment(struct net_buffer *buffer, struct tcp_segment *segment) {
  if (buffer->length < TCP_HEADER_LENGTH)
    return false;
  const uint8_t *header = buffer->data;
  uint32_t header_length = (uint32_t)(header[12] >> 4) * 4U;
  if (header_length < TCP_HEADER_LENGTH || header_length > buffer->length)
    return false;
  memset(segment, 0, sizeof(*segment));
  segment->seq = net_read_be32(header + 4);
  segment->ack = net_read_be32(header + 8);
  segment->flags = header[13];
  segment->window = net_read_be16(header + 14);
  segment->data = header + header_length;
  segment->data_length = buffer->length - header_length;
  segment->mss = TCP_DEFAULT_MSS;
  uint32_t position = TCP_HEADER_LENGTH;
  while (position < header_length) {
    uint8_t kind = header[position];
    if (kind == TCPOPT_EOL)
      break;
    if (kind == TCPOPT_NOP) {
      position++;
      continue;
    }
    if (position + 1 >= header_length)
      break;
    uint8_t length = header[position + 1];
    if (length < 2 || position + length > header_length)
      break;
    const uint8_t *value = header + position + 2;
    bool syn = (segment->flags & TCPHDR_SYN) != 0;
    if (kind == TCPOPT_MSS && length == 4 && syn) {
      uint32_t mss = net_read_be16(value);
      segment->mss = mss < TCP_MIN_MSS ? TCP_DEFAULT_MSS : mss;
    } else if (kind == TCPOPT_WINDOW && length == 3 && syn) {
      segment->wscale_ok = true;
      segment->wscale = value[0] > TCP_MAX_WSCALE ? TCP_MAX_WSCALE : value[0];
    } else if (kind == TCPOPT_SACK_PERM && length == 2 && syn) {
      segment->sack_ok = true;
    } else if (kind == TCPOPT_SACK && length >= 10 && (length - 2) % 8 == 0) {
      uint32_t blocks = (length - 2U) / 8U;
      for (uint32_t i = 0; i < blocks && segment->sack_blocks < TCP_SACK_BLOCKS_MAX; i++) {
        segment->sack[segment->sack_blocks][0] = net_read_be32(value + i * 8U);
        segment->sack[segment->sack_blocks][1] = net_read_be32(value + i * 8U + 4U);
        segment->sack_blocks++;
      }
    }
    position += length;
  }
  return true;
}

static bool ranges_add(struct tcp_sock *tp, uint32_t start, uint32_t end) {
  struct tcp_range **link = &tp->ranges;
  while (*link && SEQ_LT((*link)->end, start))
    link = &(*link)->next;
  struct tcp_range *range = *link;
  if (!range || SEQ_GT(range->start, end)) {
    struct tcp_range *fresh = kmalloc(sizeof(*fresh));
    if (!fresh)
      return false;
    *fresh = (struct tcp_range){range, start, end};
    *link = fresh;
    return true;
  }
  if (SEQ_LT(start, range->start))
    range->start = start;
  if (SEQ_GT(end, range->end))
    range->end = end;
  while (range->next && SEQ_LEQ(range->next->start, range->end)) {
    struct tcp_range *merged = range->next;
    if (SEQ_GT(merged->end, range->end))
      range->end = merged->end;
    range->next = merged->next;
    kfree(merged);
  }
  return true;
}

static void receive_advance(struct tcp_sock *tp, uint32_t length) {
  tp->rx.length += length;
  tp->rcv_nxt += length;
}

static bool receive_data(struct tcp_sock *tp, uint32_t sequence, const uint8_t *data,
                         uint32_t length) {
  uint32_t offset = sequence - tp->rcv_nxt;
  uint32_t space = tp->rx.capacity - tp->rx.length;
  if (offset >= space) {
    NET_INC(tcp_statistics, OfoDrop);
    return false;
  }
  uint32_t take = min_u32(length, space - offset);
  if (offset) {
    NET_INC(tcp_statistics, OfoQueue);
    if (!ranges_add(tp, sequence, sequence + take))
      return false;
    tp->recent_sequence = sequence;
    tcp_ring_write(&tp->rx, tp->rx.length + offset, data, take);
    return false;
  }
  tcp_ring_write(&tp->rx, tp->rx.length, data, take);
  receive_advance(tp, take);
  bool filled = tp->ranges != 0;
  while (tp->ranges && SEQ_LEQ(tp->ranges->start, tp->rcv_nxt)) {
    struct tcp_range *range = tp->ranges;
    if (SEQ_GT(range->end, tp->rcv_nxt))
      receive_advance(tp, range->end - tp->rcv_nxt);
    tp->ranges = range->next;
    kfree(range);
  }
  return !filled;
}

static bool can_receive(const struct sock *sk) {
  return sk->state == TCP_ESTABLISHED || sk->state == TCP_FIN_WAIT1 ||
         sk->state == TCP_FIN_WAIT2;
}

static void tcp_reset(struct sock *sk) {
  int32_t error = KERR_CONNRESET;
  if (sk->state == TCP_SYN_SENT)
    error = KERR_CONNREFUSED;
  else if (sk->state == TCP_CLOSE_WAIT)
    error = KERR_PIPE;
  if (sk->state == TCP_ESTABLISHED || sk->state == TCP_CLOSE_WAIT)
    NET_INC(tcp_statistics, EstabResets);
  sk->err = error;
  tcp_done(sk);
}

static void become_established(struct sock *sk) {
  struct tcp_sock *tp = tcp_sk(sk);
  tcp_set_state(sk, TCP_ESTABLISHED);
  tp->retries = 0;
  tp->backoff = 0;
  tp->retransmit_at = 0;
  tcp_sync_mss(sk, tp->route.mtu ? tp->route.mtu : 576U);
  tcp_cong_init(tp);
  if (!tcp_ring_reserve(&tp->rx, TCP_RING_MIN))
    sk->err_soft = KERR_NOMEM;
  tp->rcv_space_stamp = timer_ticks();
  tcp_reset_keepalive(sk);
  sk_wake(sk);
}

static void negotiate(struct tcp_sock *tp, const struct tcp_segment *segment) {
  uint32_t peer = segment->mss;
  tp->mss = min_u32(tp->advmss, peer);
  tp->wscale_ok = segment->wscale_ok;
  tp->snd_wscale = segment->wscale_ok ? segment->wscale : 0;
  if (!segment->wscale_ok)
    tp->rcv_wscale = 0;
  tp->sack_ok = segment->sack_ok;
}

static void confirm_route(struct tcp_sock *tp) {
  if (tp->route_valid && tp->route.device && !netif_is_loopback(tp->route.device))
    arp_confirm(tp->route.device, ip_route_nexthop(&tp->route));
}

static void handle_ack(struct sock *sk, const struct tcp_segment *segment) {
  struct tcp_sock *tp = tcp_sk(sk);
  uint32_t ack = segment->ack;
  uint32_t window = segment->window << (tp->wscale_ok ? tp->snd_wscale : 0);
  if (segment->sack_blocks)
    NET_INC(tcp_statistics, SackRecv);
  if (SEQ_LT(tp->snd_una, ack) && SEQ_LEQ(ack, tp->snd_max)) {
    uint32_t acked = ack - tp->snd_una;
    bool partial = tp->in_recovery && SEQ_LT(ack, tp->recover);
    bool fin_acked = tp->fin_sent && SEQ_GT(ack, tp->fin_seq);
    uint32_t data_acked = acked - (fin_acked ? 1U : 0U);
    if (data_acked > tp->tx.length)
      data_acked = tp->tx.length;
    if (tp->tx.capacity)
      tp->tx.start = (tp->tx.start + data_acked) & (tp->tx.capacity - 1U);
    tp->tx.length -= data_acked;
    tp->snd_una = ack;
    if (SEQ_LT(tp->snd_nxt, ack))
      tp->snd_nxt = ack;
    if (tp->rtt_active && SEQ_LEQ(tp->rtt_seq, ack)) {
      tcp_rtt_sample(tp, (uint32_t)(timer_ticks() - tp->rtt_start));
      tp->rtt_active = false;
    }
    if (tp->in_recovery)
      tcp_cong_exit_recovery(tp, partial);
    else
      tcp_cong_on_ack(tp, data_acked);
    tp->dup_acks = 0;
    tp->retries = 0;
    tp->backoff = 0;
    tp->first_retransmit_ms = 0;
    if (tp->snd_una == tp->snd_max)
      tp->retransmit_at = 0;
    else
      tcp_rearm_retransmit(sk);
    if (partial)
      tcp_retransmit_head(sk);
    confirm_route(tp);
    if (data_acked)
      sk_wake(sk);
    if (fin_acked) {
      if (sk->state == TCP_FIN_WAIT1) {
        tcp_set_state(sk, TCP_FIN_WAIT2);
        if (sk->flags & SOCK_DEAD)
          tp->timewait_at = timer_ticks() + (tp->linger2_ms ? tp->linger2_ms : TCP_FIN_TIMEOUT_MS);
      } else if (sk->state == TCP_CLOSING) {
        tcp_start_timewait(sk);
      } else if (sk->state == TCP_LAST_ACK) {
        tcp_done(sk);
        return;
      }
    }
  } else if (ack == tp->snd_una && !segment->data_length &&
             !(segment->flags & (TCPHDR_SYN | TCPHDR_FIN)) && tp->snd_una != tp->snd_max &&
             window == tp->snd_wnd) {
    tcp_cong_on_dupack(tp);
    if (!tp->in_recovery && tp->dup_acks == 3) {
      tcp_cong_enter_recovery(tp);
      tcp_retransmit_head(sk);
    }
  }
  if (SEQ_LT(tp->snd_wl1, segment->seq) ||
      (tp->snd_wl1 == segment->seq && SEQ_LEQ(tp->snd_wl2, ack))) {
    tp->snd_wnd = window;
    tp->snd_wl1 = segment->seq;
    tp->snd_wl2 = ack;
    if (window > tp->max_window)
      tp->max_window = window;
    if (window) {
      tp->persist_at = 0;
      tp->probes = 0;
    }
  }
}

static bool process_fin(struct sock *sk, uint32_t fin_sequence, bool fin) {
  struct tcp_sock *tp = tcp_sk(sk);
  bool acknowledge = false;
  if (fin && can_receive(sk) && SEQ_LEQ(tp->rcv_nxt, fin_sequence)) {
    tp->early_fin = true;
    tp->early_fin_seq = fin_sequence;
    acknowledge = true;
  }
  if (!tp->early_fin || tp->early_fin_seq != tp->rcv_nxt || !can_receive(sk))
    return acknowledge;
  tp->early_fin = false;
  tp->rcv_nxt++;
  tp->fin_received = true;
  sk->shutdown |= RCV_SHUTDOWN;
  if (sk->state == TCP_ESTABLISHED) {
    tcp_set_state(sk, TCP_CLOSE_WAIT);
  } else if (sk->state == TCP_FIN_WAIT1) {
    if (tp->fin_sent && SEQ_GT(tp->snd_una, tp->fin_seq))
      tcp_start_timewait(sk);
    else
      tcp_set_state(sk, TCP_CLOSING);
  } else {
    tcp_start_timewait(sk);
  }
  sk_wake(sk);
  return true;
}

void tcp_rcv_segment(struct sock *sk, struct net_buffer *buffer,
                     const struct tcp_segment *segment, bool *established) {
  struct tcp_sock *tp = tcp_sk(sk);
  const struct ip_cb *cb = IPCB(buffer);
  bool syn = segment->flags & TCPHDR_SYN;
  bool fin = segment->flags & TCPHDR_FIN;
  bool rst = segment->flags & TCPHDR_RST;
  bool has_ack = segment->flags & TCPHDR_ACK;
  tp->last_received_ms = timer_ticks();

  if (sk->state == TCP_SYN_SENT) {
    if (has_ack && (SEQ_LEQ(segment->ack, tp->iss) || SEQ_GT(segment->ack, tp->snd_max))) {
      if (!rst)
        tcp_v4_send_reset(buffer->device, cb->destination, cb->source, inet_sk(sk)->sport,
                          inet_sk(sk)->dport, segment->ack, 0, TCPHDR_RST);
      return;
    }
    if (rst) {
      if (has_ack)
        tcp_reset(sk);
      return;
    }
    if (!syn)
      return;
    tp->irs = segment->seq;
    tp->rcv_nxt = segment->seq + 1U;
    negotiate(tp, segment);
    tp->snd_wnd = segment->window;
    tp->snd_wl1 = segment->seq;
    tp->snd_wl2 = segment->ack;
    if (has_ack) {
      tp->snd_una = segment->ack;
      if (!tp->retries && tp->rtt_start)
        tcp_rtt_sample(tp, (uint32_t)(timer_ticks() - tp->rtt_start));
      tp->rtt_active = false;
      become_established(sk);
      tcp_send_ack(sk);
      tcp_write_xmit(sk);
    } else {
      tcp_set_state(sk, TCP_SYN_RECV);
      tp->retransmit_at = 0;
      tcp_send_syn(sk);
      tcp_rearm_retransmit(sk);
    }
    return;
  }

  if (sk->state == TCP_TIME_WAIT) {
    if (rst) {
      tcp_done(sk);
      return;
    }
    if (fin || segment->data_length) {
      tcp_send_ack(sk);
      tp->timewait_at = timer_ticks() + TCP_TIMEWAIT_MS;
    }
    return;
  }

  uint32_t window = tp->rcv_wnd ? tp->rcv_wnd : 1U;
  uint32_t segment_length = segment->data_length + (fin ? 1U : 0U);
  bool acceptable;
  if (!segment_length)
    acceptable = segment->seq == tp->rcv_nxt ||
                 (SEQ_GT(segment->seq, tp->rcv_nxt) &&
                  SEQ_LT(segment->seq, tp->rcv_nxt + window));
  else
    acceptable = SEQ_LT(segment->seq, tp->rcv_nxt + window) &&
                 SEQ_GT(segment->seq + segment_length, tp->rcv_nxt);
  if (rst) {
    if (segment->seq == tp->rcv_nxt) {
      if (sk->state == TCP_SYN_RECV && tp->parent) {
        tcp_done(sk);
        return;
      }
      tcp_reset(sk);
    } else if (acceptable) {
      tcp_send_ack(sk);
    }
    return;
  }
  if (!acceptable) {
    tcp_send_ack(sk);
    return;
  }
  if (syn) {
    if (sk->state == TCP_SYN_RECV && segment->seq == tp->irs)
      tcp_send_syn(sk);
    else
      tcp_send_ack(sk);
    return;
  }
  if (!has_ack)
    return;
  tcp_reset_keepalive(sk);

  if (sk->state == TCP_SYN_RECV) {
    if (!(SEQ_LT(tp->snd_una, segment->ack) && SEQ_LEQ(segment->ack, tp->snd_max))) {
      tcp_v4_send_reset(buffer->device, cb->destination, cb->source, inet_sk(sk)->sport,
                        inet_sk(sk)->dport, segment->ack, 0, TCPHDR_RST);
      return;
    }
    tp->snd_una = segment->ack;
    tp->snd_wnd = segment->window << (tp->wscale_ok ? tp->snd_wscale : 0);
    tp->snd_wl1 = segment->seq;
    tp->snd_wl2 = segment->ack;
    if (!tp->retries && tp->rtt_start)
      tcp_rtt_sample(tp, (uint32_t)(timer_ticks() - tp->rtt_start));
    tp->rtt_active = false;
    become_established(sk);
    if (tp->parent)
      *established = true;
  }

  handle_ack(sk, segment);
  if (sk->state == TCP_CLOSE)
    return;

  uint32_t sequence = segment->seq;
  const uint8_t *data = segment->data;
  uint32_t data_length = segment->data_length;
  uint32_t fin_sequence = sequence + data_length;
  if (SEQ_LT(sequence, tp->rcv_nxt)) {
    uint32_t overlap = tp->rcv_nxt - sequence;
    if (overlap >= data_length) {
      data += data_length;
      data_length = 0;
    } else {
      data += overlap;
      data_length -= overlap;
    }
    sequence = tp->rcv_nxt;
  }
  bool ack_now = false, ack_later = false;
  if (data_length && can_receive(sk)) {
    if ((sk->flags & SOCK_DEAD) && (sk->shutdown & RCV_SHUTDOWN) && !tp->fin_received) {
      tcp_send_active_reset(sk);
      tcp_done(sk);
      return;
    }
    if (receive_data(tp, sequence, data, data_length)) {
      tp->unacked_segments++;
      ack_later = true;
    } else {
      ack_now = true;
    }
    sk_wake(sk);
  } else if (segment->data_length) {
    ack_now = true;
  }
  if (process_fin(sk, fin_sequence, fin))
    ack_now = true;
  tcp_write_xmit(sk);
  if (ack_now)
    tcp_send_ack(sk);
  else if (ack_later)
    tcp_send_delayed_ack(sk);
}
