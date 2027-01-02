// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 */
#pragma once
#include <net/buffer.h>
#include <net/inet.h>
#include <net/protocol.h>
#include <net/route.h>
#include <net/sock.h>
#include <stdbool.h>
#include <stdint.h>

enum {
  TCP_ESTABLISHED = 1,
  TCP_SYN_SENT = 2,
  TCP_SYN_RECV = 3,
  TCP_FIN_WAIT1 = 4,
  TCP_FIN_WAIT2 = 5,
  TCP_TIME_WAIT = 6,
  TCP_CLOSE = 7,
  TCP_CLOSE_WAIT = 8,
  TCP_LAST_ACK = 9,
  TCP_LISTEN = 10,
  TCP_CLOSING = 11,
};

#define TCP_NODELAY 1
#define TCP_MAXSEG 2
#define TCP_CORK 3
#define TCP_KEEPIDLE 4
#define TCP_KEEPINTVL 5
#define TCP_KEEPCNT 6
#define TCP_SYNCNT 7
#define TCP_LINGER2 8
#define TCP_DEFER_ACCEPT 9
#define TCP_WINDOW_CLAMP 10
#define TCP_INFO 11
#define TCP_QUICKACK 12
#define TCP_CONGESTION 13
#define TCP_USER_TIMEOUT 18
#define TCP_FASTOPEN 23
#define TCP_NOTSENT_LOWAT 25

#define TCPHDR_FIN 0x01U
#define TCPHDR_SYN 0x02U
#define TCPHDR_RST 0x04U
#define TCPHDR_PSH 0x08U
#define TCPHDR_ACK 0x10U
#define TCPHDR_URG 0x20U

#define TCPOPT_EOL 0
#define TCPOPT_NOP 1
#define TCPOPT_MSS 2
#define TCPOPT_WINDOW 3
#define TCPOPT_SACK_PERM 4
#define TCPOPT_SACK 5
#define TCPOPT_TIMESTAMP 8

#define TCP_HEADER_LENGTH 20U
#define TCP_OPTIONS_MAX 40U
#define TCP_SACK_BLOCKS_MAX 4U
#define TCP_DEFAULT_MSS 536U
#define TCP_MIN_MSS 88U
#define TCP_MAX_WSCALE 14U
#define TCP_INIT_CWND 10U
#define TCP_RING_MIN (64U * 1024U)
#define TCP_RMEM_MAX (6U * 1024U * 1024U)
#define TCP_WMEM_MAX (4U * 1024U * 1024U)
#define TCP_TIMEOUT_INIT_MS 1000U
#define TCP_RTO_MIN_MS 200U
#define TCP_RTO_MAX_MS 120000U
#define TCP_DELACK_MS 40U
#define TCP_RETRIES 15U
#define TCP_SYN_RETRIES 6U
#define TCP_SYNACK_RETRIES 5U
#define TCP_TIMEWAIT_MS 60000U
#define TCP_FIN_TIMEOUT_MS 60000U
#define TCP_KEEPALIVE_TIME_S 7200U
#define TCP_KEEPALIVE_INTVL_S 75U
#define TCP_KEEPALIVE_PROBES 9U
#define TCP_BACKLOG_MAX 4096U

#define SEQ_LT(a, b) ((int32_t)((a) - (b)) < 0)
#define SEQ_LEQ(a, b) ((int32_t)((a) - (b)) <= 0)
#define SEQ_GT(a, b) ((int32_t)((a) - (b)) > 0)
#define SEQ_GEQ(a, b) ((int32_t)((a) - (b)) >= 0)

struct tcp_ring {
  uint8_t *data;
  uint32_t capacity;
  uint32_t start;
  uint32_t length;
};

struct tcp_range {
  struct tcp_range *next;
  uint32_t start;
  uint32_t end;
};

struct tcp_sock {
  struct inet_sock inet;
  struct rtable route;
  bool route_valid;

  uint32_t iss;
  uint32_t snd_una;
  uint32_t snd_nxt;
  uint32_t snd_max;
  uint32_t snd_wnd;
  uint32_t snd_wl1;
  uint32_t snd_wl2;
  uint32_t max_window;
  uint32_t irs;
  uint32_t rcv_nxt;
  uint32_t rcv_wnd;
  uint32_t rcv_adv;
  uint8_t snd_wscale;
  uint8_t rcv_wscale;
  bool wscale_ok;
  bool sack_ok;
  uint32_t mss;
  uint32_t advmss;
  uint32_t user_mss;

  uint32_t cwnd;
  uint32_t ssthresh;
  uint8_t dup_acks;
  bool in_recovery;
  uint32_t recover;

  uint32_t srtt_ms;
  uint32_t rttvar_ms;
  uint32_t rto_ms;
  bool rtt_valid;
  bool rtt_active;
  uint32_t rtt_seq;
  uint64_t rtt_start;

  uint64_t retransmit_at;
  uint64_t delack_at;
  uint64_t keepalive_at;
  uint64_t timewait_at;
  uint64_t persist_at;
  uint64_t last_received_ms;
  uint64_t first_retransmit_ms;
  uint8_t retries;
  uint8_t probes;
  uint8_t backoff;

  bool fin_queued;
  bool fin_sent;
  uint32_t fin_seq;
  bool fin_received;
  bool early_fin;
  uint32_t early_fin_seq;

  struct tcp_ring rx;
  struct tcp_range *ranges;
  uint32_t recent_sequence;
  struct tcp_ring tx;

  uint32_t unacked_segments;
  bool ack_pending;
  bool quickack;
  bool nodelay;
  bool cork;
  uint32_t keepidle_s;
  uint32_t keepintvl_s;
  uint32_t keepcnt;
  uint32_t user_timeout_ms;
  uint32_t syn_retries;
  uint32_t linger2_ms;
  uint32_t window_clamp;
  uint32_t total_retrans;
  uint32_t notsent_lowat;

  struct tcp_sock *parent;
  struct tcp_sock *accept_head;
  struct tcp_sock *accept_tail;
  struct tcp_sock *accept_next;
  uint32_t accept_count;
  uint32_t syn_count;
  uint32_t backlog;
  bool counted_syn;

  struct tcp_sock *bind_next;
  struct tcp_sock *all_next;
  struct tcp_sock *all_prev;
  bool hashed;
  bool bound;
  bool autobind;

  uint64_t rcv_space_stamp;
  uint32_t rcv_space_copied;
};

static inline struct tcp_sock *tcp_sk(struct sock *sk) { return (struct tcp_sock *)sk; }
static inline struct sock *tcp_to_sk(struct tcp_sock *tp) { return &tp->inet.sk; }

struct tcp_segment {
  uint32_t seq;
  uint32_t ack;
  uint32_t window;
  uint8_t flags;
  uint32_t data_length;
  const uint8_t *data;
  uint32_t mss;
  uint8_t wscale;
  bool wscale_ok;
  bool sack_ok;
  uint32_t sack_blocks;
  uint32_t sack[TCP_SACK_BLOCKS_MAX][2];
};

struct tcp_sock_info {
  uint8_t state;
  uint32_t local_address;
  uint32_t remote_address;
  uint16_t local_port;
  uint16_t remote_port;
  uint32_t rx_queue;
  uint32_t tx_queue;
  uint32_t cwnd;
  uint32_t rto_ms;
  uint32_t srtt_ms;
  uint32_t retransmits;
  uint32_t owner_pid;
  uint32_t owner_uid;
  int32_t socket_id;
  bool orphan;
  uint32_t flags;
  uint32_t accept_count;
  uint32_t backlog;
};

extern struct proto tcp_prot;

void tcp_init(void);
uint32_t tcp_snapshot(struct tcp_sock_info **out);
const char *tcp_state_name(uint8_t state);

void tcp_set_state(struct sock *sk, uint8_t state);
void tcp_done(struct sock *sk);
void tcp_hash(struct sock *sk);
void tcp_unhash(struct sock *sk);
bool tcp_rehash_connected(struct sock *sk);
int32_t tcp_bind_port(struct sock *sk, uint16_t port);
int32_t tcp_v4_connect(struct sock *sk, uint32_t address, uint16_t port);
void tcp_v4_send_reset(struct net_device *device, uint32_t local, uint32_t remote,
                       uint16_t local_port, uint16_t remote_port, uint32_t seq,
                       uint32_t ack, uint8_t flags);
uint32_t secure_tcp_seq(uint32_t saddr, uint32_t daddr, uint16_t sport,
                        uint16_t dport);
uint32_t secure_port_offset(uint32_t saddr, uint32_t daddr, uint16_t dport);

void tcp_rcv_segment(struct sock *sk, struct net_buffer *buffer,
                     const struct tcp_segment *segment, bool *established);
struct sock *tcp_listen_rcv(struct sock *listener, struct net_buffer *buffer,
                            const struct tcp_segment *segment);
bool tcp_parse_segment(struct net_buffer *buffer, struct tcp_segment *segment);

bool tcp_transmit_segment(struct sock *sk, uint32_t seq, uint8_t flags,
                          uint32_t offset, uint32_t length);
void tcp_write_xmit(struct sock *sk);
void tcp_send_ack(struct sock *sk);
void tcp_send_delayed_ack(struct sock *sk);
void tcp_send_syn(struct sock *sk);
void tcp_send_fin(struct sock *sk);
void tcp_send_active_reset(struct sock *sk);
void tcp_send_probe(struct sock *sk);
void tcp_retransmit_head(struct sock *sk);
uint32_t tcp_receive_window(struct sock *sk);
uint32_t tcp_unsent(const struct tcp_sock *tp);
uint32_t tcp_in_flight(const struct tcp_sock *tp);
uint32_t tcp_mss_for_route(const struct rtable *route);
void tcp_sync_mss(struct sock *sk, uint32_t pmtu);
bool tcp_ring_reserve(struct tcp_ring *ring, uint32_t capacity);
void tcp_ring_write(struct tcp_ring *ring, uint32_t offset, const uint8_t *data,
                    uint32_t length);
void tcp_ring_read(const struct tcp_ring *ring, uint32_t offset, uint8_t *out,
                   uint32_t length);
void tcp_ring_free(struct tcp_ring *ring);
void tcp_ranges_free(struct tcp_sock *tp);

void tcp_rearm_retransmit(struct sock *sk);
void tcp_clear_xmit_timers(struct sock *sk);
void tcp_reset_keepalive(struct sock *sk);
void tcp_start_timewait(struct sock *sk);
void tcp_timers_run(struct sock *sk, uint64_t now);
void tcp_rtt_sample(struct tcp_sock *tp, uint32_t sample);

void tcp_cong_init(struct tcp_sock *tp);
void tcp_cong_on_ack(struct tcp_sock *tp, uint32_t acked);
void tcp_cong_enter_recovery(struct tcp_sock *tp);
void tcp_cong_on_timeout(struct tcp_sock *tp);
void tcp_cong_on_dupack(struct tcp_sock *tp);
void tcp_cong_exit_recovery(struct tcp_sock *tp, bool partial);

void tcp_err(const struct icmp_error_info *error);
void tcp_v4_init(void);
void tcp_child_established(struct sock *child);
int32_t tcp_init_sock(struct sock *sk);
uint8_t tcp_select_wscale(struct sock *sk);
