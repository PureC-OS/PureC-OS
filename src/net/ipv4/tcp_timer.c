// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 */
#include <drivers/interrupts/timer.h>
#include <net/debug.h>
#include <net/snmp.h>
#include <net/tcp.h>
#include <uapi/kernel/errno.h>

static uint32_t min_u32(uint32_t a, uint32_t b) { return a < b ? a : b; }
static uint32_t max_u32(uint32_t a, uint32_t b) { return a > b ? a : b; }

void tcp_rtt_sample(struct tcp_sock *tp, uint32_t sample) {
  if (!tp->rtt_valid) {
    tp->srtt_ms = sample;
    tp->rttvar_ms = sample / 2U;
    tp->rtt_valid = true;
  } else {
    uint32_t delta = sample > tp->srtt_ms ? sample - tp->srtt_ms : tp->srtt_ms - sample;
    tp->rttvar_ms = (3U * tp->rttvar_ms + delta) / 4U;
    tp->srtt_ms = (7U * tp->srtt_ms + sample) / 8U;
  }
  uint32_t rto = tp->srtt_ms + max_u32(4U * tp->rttvar_ms, 10U);
  if (rto < TCP_RTO_MIN_MS)
    rto = TCP_RTO_MIN_MS;
  if (rto > TCP_RTO_MAX_MS)
    rto = TCP_RTO_MAX_MS;
  tp->rto_ms = rto;
}

void tcp_rearm_retransmit(struct sock *sk) {
  struct tcp_sock *tp = tcp_sk(sk);
  tp->retransmit_at = timer_ticks() + tp->rto_ms;
}

void tcp_clear_xmit_timers(struct sock *sk) {
  struct tcp_sock *tp = tcp_sk(sk);
  tp->retransmit_at = 0;
  tp->delack_at = 0;
  tp->persist_at = 0;
  tp->keepalive_at = 0;
  tp->ack_pending = false;
}

void tcp_reset_keepalive(struct sock *sk) {
  struct tcp_sock *tp = tcp_sk(sk);
  tp->probes = 0;
  if (!sock_flag(sk, SOCK_KEEPALIVE_FLAG) || sk->state != TCP_ESTABLISHED) {
    tp->keepalive_at = 0;
    return;
  }
  uint32_t idle = tp->keepidle_s ? tp->keepidle_s : TCP_KEEPALIVE_TIME_S;
  tp->keepalive_at = timer_ticks() + (uint64_t)idle * 1000ULL;
}

void tcp_start_timewait(struct sock *sk) {
  struct tcp_sock *tp = tcp_sk(sk);
  tcp_set_state(sk, TCP_TIME_WAIT);
  tcp_clear_xmit_timers(sk);
  tp->timewait_at = timer_ticks() + TCP_TIMEWAIT_MS;
  if (sk->flags & SOCK_DEAD) {
    tcp_ring_free(&tp->tx);
    tcp_ring_free(&tp->rx);
    tcp_ranges_free(tp);
  }
  sk_wake(sk);
}

static bool out_of_retries(struct sock *sk, uint64_t now) {
  struct tcp_sock *tp = tcp_sk(sk);
  if (tp->user_timeout_ms && tp->first_retransmit_ms &&
      now - tp->first_retransmit_ms >= tp->user_timeout_ms)
    return true;
  uint32_t limit = TCP_RETRIES;
  if (sk->state == TCP_SYN_SENT)
    limit = tp->syn_retries ? tp->syn_retries : TCP_SYN_RETRIES;
  else if (sk->state == TCP_SYN_RECV)
    limit = TCP_SYNACK_RETRIES;
  else if (sk->flags & SOCK_DEAD)
    limit = 8U;
  return tp->retries > limit;
}

static void retransmit_timeout(struct sock *sk, uint64_t now) {
  struct tcp_sock *tp = tcp_sk(sk);
  bool handshake = sk->state == TCP_SYN_SENT || sk->state == TCP_SYN_RECV;
  if (!handshake && tp->snd_una == tp->snd_max) {
    tp->retransmit_at = 0;
    return;
  }
  if (!tp->first_retransmit_ms)
    tp->first_retransmit_ms = now;
  tp->retries++;
  if (out_of_retries(sk, now)) {
    NET_INC(tcp_statistics, Timeouts);
    if (sk->state == TCP_SYN_SENT)
      NET_INC(tcp_statistics, AttemptFails);
    int32_t soft = __atomic_load_n(&sk->err_soft, __ATOMIC_RELAXED);
    sk->err = soft ? soft : KERR_TIMEDOUT;
    net_dbg("tcp: %u -> " NET_IPV4_FMT ":%u timed out in state %s", inet_sk(sk)->sport,
            NET_IPV4_ARGS(inet_sk(sk)->daddr), inet_sk(sk)->dport, tcp_state_name(sk->state));
    if (!handshake)
      tcp_send_active_reset(sk);
    tcp_done(sk);
    return;
  }
  tp->rto_ms = min_u32(tp->rto_ms * 2U, TCP_RTO_MAX_MS);
  tp->backoff++;
  tp->rtt_active = false;
  NET_INC(tcp_statistics, Timeouts);
  tcp_rearm_retransmit(sk);
  if (handshake) {
    NET_INC(tcp_statistics, RetransSegs);
    tp->total_retrans++;
    tcp_send_syn(sk);
    return;
  }
  tcp_cong_on_timeout(tp);
  tp->snd_nxt = tp->snd_una;
  NET_INC(tcp_statistics, RetransSegs);
  tp->total_retrans++;
  tcp_write_xmit(sk);
  if (tp->snd_nxt == tp->snd_una)
    tcp_retransmit_head(sk);
}

static void persist_timeout(struct sock *sk, uint64_t now) {
  struct tcp_sock *tp = tcp_sk(sk);
  if (tp->snd_wnd || !tcp_unsent(tp) || tcp_in_flight(tp)) {
    tp->persist_at = 0;
    return;
  }
  NET_INC(tcp_statistics, ZeroWindowProbes);
  tcp_send_probe(sk);
  if (tp->probes < 16)
    tp->probes++;
  uint64_t interval = (uint64_t)tp->rto_ms << tp->probes;
  if (interval > TCP_RTO_MAX_MS)
    interval = TCP_RTO_MAX_MS;
  tp->persist_at = now + interval;
  if ((sk->flags & SOCK_DEAD) && tp->probes > 8) {
    tcp_send_active_reset(sk);
    tcp_done(sk);
  }
}

static void keepalive_timeout(struct sock *sk, uint64_t now) {
  struct tcp_sock *tp = tcp_sk(sk);
  if (sk->state != TCP_ESTABLISHED || !sock_flag(sk, SOCK_KEEPALIVE_FLAG)) {
    tp->keepalive_at = 0;
    return;
  }
  uint32_t count = tp->keepcnt ? tp->keepcnt : TCP_KEEPALIVE_PROBES;
  if (tp->probes >= count) {
    sk->err = KERR_TIMEDOUT;
    tcp_send_active_reset(sk);
    tcp_done(sk);
    return;
  }
  NET_INC(tcp_statistics, KeepAliveProbes);
  tcp_send_probe(sk);
  tp->probes++;
  uint32_t interval = tp->keepintvl_s ? tp->keepintvl_s : TCP_KEEPALIVE_INTVL_S;
  tp->keepalive_at = now + (uint64_t)interval * 1000ULL;
}

void tcp_timers_run(struct sock *sk, uint64_t now) {
  struct tcp_sock *tp = tcp_sk(sk);
  if (sk->state == TCP_CLOSE || sk->state == TCP_LISTEN)
    return;
  if (tp->timewait_at && now >= tp->timewait_at &&
      (sk->state == TCP_TIME_WAIT ||
       (sk->state == TCP_FIN_WAIT2 && (sk->flags & SOCK_DEAD)))) {
    tcp_done(sk);
    return;
  }
  if (tp->ack_pending)
    tcp_send_ack(sk);
  if (tp->delack_at && now >= tp->delack_at) {
    NET_INC(tcp_statistics, DelayedACKs);
    tcp_send_ack(sk);
  }
  if (tp->retransmit_at && now >= tp->retransmit_at)
    retransmit_timeout(sk, now);
  if (sk->state == TCP_CLOSE)
    return;
  if (tp->persist_at && now >= tp->persist_at)
    persist_timeout(sk, now);
  if (sk->state == TCP_CLOSE)
    return;
  if (tp->keepalive_at && now >= tp->keepalive_at)
    keepalive_timeout(sk, now);
  if (sk->state != TCP_CLOSE && tcp_unsent(tp))
    tcp_write_xmit(sk);
}
