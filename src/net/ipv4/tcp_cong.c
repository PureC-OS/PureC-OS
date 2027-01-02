// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 */
#include <net/snmp.h>
#include <net/tcp.h>

static uint32_t max_u32(uint32_t a, uint32_t b) { return a > b ? a : b; }
static uint32_t min_u32(uint32_t a, uint32_t b) { return a < b ? a : b; }

void tcp_cong_init(struct tcp_sock *tp) {
  tp->cwnd = TCP_INIT_CWND * tp->mss;
  tp->ssthresh = 0xFFFFFFFFU;
  tp->dup_acks = 0;
  tp->in_recovery = false;
}

void tcp_cong_on_ack(struct tcp_sock *tp, uint32_t acked) {
  if (tp->cwnd < tp->ssthresh)
    tp->cwnd += min_u32(acked, tp->mss);
  else if (tp->cwnd)
    tp->cwnd += max_u32((tp->mss * tp->mss) / tp->cwnd, 1U);
}

void tcp_cong_enter_recovery(struct tcp_sock *tp) {
  uint32_t flight = tcp_in_flight(tp);
  tp->ssthresh = max_u32(flight / 2U, 2U * tp->mss);
  tp->cwnd = tp->ssthresh + 3U * tp->mss;
  tp->in_recovery = true;
  tp->recover = tp->snd_max;
  NET_INC(tcp_statistics, FastRetrans);
}

void tcp_cong_exit_recovery(struct tcp_sock *tp, bool partial) {
  tp->cwnd = tp->ssthresh;
  tp->in_recovery = partial;
}

void tcp_cong_on_dupack(struct tcp_sock *tp) {
  if (tp->dup_acks < UINT8_MAX)
    tp->dup_acks++;
  if (tp->in_recovery)
    tp->cwnd += tp->mss;
}

void tcp_cong_on_timeout(struct tcp_sock *tp) {
  uint32_t flight = tcp_in_flight(tp);
  tp->ssthresh = max_u32(flight / 2U, 2U * tp->mss);
  tp->cwnd = tp->mss;
  tp->dup_acks = 0;
  tp->in_recovery = false;
}
