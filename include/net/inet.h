// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 */
#pragma once
#include <net/sock.h>
#include <stdbool.h>
#include <stdint.h>

#define IPPROTO_IP 0
#define IPPROTO_ICMP 1
#define IPPROTO_IGMP 2
#define IPPROTO_TCP 6
#define IPPROTO_UDP 17
#define IPPROTO_IPV6 41
#define IPPROTO_RAW 255
#define SOL_IP 0
#define SOL_TCP 6
#define SOL_UDP 17
#define SOL_RAW 255

#define INADDR_ANY 0x00000000U
#define INADDR_BROADCAST 0xFFFFFFFFU
#define INADDR_LOOPBACK 0x7F000001U
#define INADDR_NONE 0xFFFFFFFFU

struct sockaddr_in {
  uint16_t sin_family;
  uint16_t sin_port;
  uint32_t sin_addr;
  uint8_t sin_zero[8];
};

struct inet_sock {
  struct sock sk;
  uint32_t saddr;
  uint32_t rcv_saddr;
  uint32_t daddr;
  uint16_t sport;
  uint16_t dport;
  uint8_t ttl;
  uint8_t tos;
  uint8_t mc_ttl;
  bool hdrincl;
  bool recverr;
  bool pktinfo;
  bool recvttl;
  bool recvtos;
  bool mc_loop;
  bool freebind;
  uint8_t pmtudisc;
  int32_t mc_index;
};

static inline struct inet_sock *inet_sk(struct sock *sk) {
  return (struct inet_sock *)sk;
}

static inline uint32_t inet_ntohl(uint32_t value) { return __builtin_bswap32(value); }
static inline uint32_t inet_htonl(uint32_t value) { return __builtin_bswap32(value); }
static inline uint16_t inet_ntohs(uint16_t value) { return __builtin_bswap16(value); }
static inline uint16_t inet_htons(uint16_t value) { return __builtin_bswap16(value); }

static inline bool ipv4_is_loopback(uint32_t address) { return (address >> 24) == 127; }
static inline bool ipv4_is_multicast(uint32_t address) { return (address >> 28) == 0xE; }
static inline bool ipv4_is_lbcast(uint32_t address) { return address == INADDR_BROADCAST; }
static inline bool ipv4_is_zeronet(uint32_t address) { return (address >> 24) == 0; }

struct inet_protosw {
  int16_t type;
  int16_t protocol;
  struct proto *prot;
  const struct proto_ops *ops;
  bool needs_raw;
};

extern const struct proto_ops inet_stream_ops;
extern const struct proto_ops inet_dgram_ops;
extern const struct proto_ops inet_sockraw_ops;

bool inet_init(void);
void inet_start(void);
int32_t inet_address_read(const void *address, uint32_t length,
                          uint32_t *host, uint16_t *port);
void inet_address_write(void *address, uint32_t *length, uint32_t host,
                        uint16_t port);
int32_t ip4_datagram_connect(struct sock *sk, const void *address,
                             uint32_t length, bool nonblock);
int32_t inet_bind_check(struct sock *sk, uint32_t address, uint16_t port);
bool inet_parse_address(const char *text, uint32_t *address);
