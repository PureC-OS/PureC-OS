// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 */
#pragma once
#include <net/buffer.h>
#include <net/inet.h>
#include <net/route.h>
#include <net/snmp.h>
#include <stdbool.h>
#include <stdint.h>

#define IP_HEADER_MIN 20U
#define IP_HEADER_MAX 60U
#define IP_MAX_PACKET 65535U
#define IP_DEFAULT_TTL 64U
#define IP_CE 0x8000U
#define IP_DF 0x4000U
#define IP_MF 0x2000U
#define IP_OFFSET 0x1FFFU
#define IP_MIN_MTU 68U

#define IP_TOS 1
#define IP_TTL 2
#define IP_HDRINCL 3
#define IP_OPTIONS 4
#define IP_RECVOPTS 6
#define IP_RETOPTS 7
#define IP_PKTINFO 8
#define IP_MTU_DISCOVER 10
#define IP_RECVERR 11
#define IP_RECVTTL 12
#define IP_RECVTOS 13
#define IP_MTU 14
#define IP_FREEBIND 15
#define IP_MULTICAST_IF 32
#define IP_MULTICAST_TTL 33
#define IP_MULTICAST_LOOP 34
#define IP_ADD_MEMBERSHIP 35
#define IP_DROP_MEMBERSHIP 36

#define IP_PMTUDISC_DONT 0
#define IP_PMTUDISC_WANT 1
#define IP_PMTUDISC_DO 2
#define IP_PMTUDISC_PROBE 3

struct ip_cb {
  uint32_t source;
  uint32_t destination;
  int32_t iif;
  uint16_t header_length;
  uint16_t total_length;
  uint8_t protocol;
  uint8_t ttl;
  uint8_t tos;
  uint8_t route_type;
};

static inline struct ip_cb *IPCB(struct net_buffer *buffer) {
  return (struct ip_cb *)buffer->cb;
}
static inline const struct ip_cb *IPCB_CONST(const struct net_buffer *buffer) {
  return (const struct ip_cb *)buffer->cb;
}

struct ip_send_args {
  uint32_t source;
  uint32_t destination;
  int32_t oif;
  uint8_t protocol;
  uint8_t ttl;
  uint8_t tos;
  uint8_t pmtudisc;
  bool hdrincl;
  bool dontroute;
  bool broadcast_ok;
  const struct rtable *route;
};

void ip_init(void);
int32_t ip_send(struct net_buffer *buffer, const struct ip_send_args *args);
int32_t ip_send_sk(struct sock *sk, struct net_buffer *buffer, uint32_t destination,
                   uint8_t protocol, const struct rtable *route);
void ip_local_error(struct net_buffer *buffer, int32_t error);
struct net_buffer *ip_defrag(struct net_buffer *buffer);
void ip_frag_init(void);
uint32_t ip_frag_memory(void);
int32_t ip_setsockopt(struct sock *sk, int32_t name, const void *value,
                      uint32_t length);
int32_t ip_getsockopt(struct sock *sk, int32_t name, void *value,
                      uint32_t *length);
void ip_cmsg_recv(struct net_msghdr *msg, struct sock *sk,
                  const struct net_buffer *buffer);
uint8_t ip_sock_ttl(const struct sock *sk, uint32_t destination);
uint32_t ip_sock_mtu(const struct sock *sk, const struct rtable *route);
