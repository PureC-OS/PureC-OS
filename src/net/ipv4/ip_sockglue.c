// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 */
#include <lib/string.h>
#include <net/inet.h>
#include <net/ip.h>
#include <net/route.h>
#include <uapi/kernel/errno.h>

struct cmsg_header {
  uint64_t length;
  int32_t level;
  int32_t type;
};

struct in_pktinfo_k {
  int32_t ifindex;
  uint32_t spec_dst;
  uint32_t addr;
};

static int32_t read_value(const void *value, uint32_t length, int32_t *out) {
  if (length >= sizeof(int32_t)) {
    memcpy(out, value, sizeof(*out));
    return 0;
  }
  if (length == 1) {
    *out = *(const uint8_t *)value;
    return 0;
  }
  return -KERR_INVAL;
}

int32_t ip_setsockopt(struct sock *sk, int32_t name, const void *value,
                      uint32_t length) {
  struct inet_sock *inet = inet_sk(sk);
  if (name == IP_OPTIONS)
    return length ? -KERR_OPNOTSUPP : 0;
  if (name == IP_ADD_MEMBERSHIP || name == IP_DROP_MEMBERSHIP)
    return length >= 8 ? 0 : -KERR_INVAL;
  if (name == IP_MULTICAST_IF) {
    if (length >= 12) {
      int32_t index;
      memcpy(&index, (const uint8_t *)value + 8, sizeof(index));
      inet->mc_index = index;
    }
    return 0;
  }
  int32_t number;
  int32_t status = read_value(value, length, &number);
  if (status)
    return status;
  bool on = number != 0;
  switch (name) {
  case IP_TOS:
    inet->tos = (uint8_t)(number & 0xFC);
    return 0;
  case IP_TTL:
    if (number == -1) {
      inet->ttl = 0;
      return 0;
    }
    if (number < 1 || number > 255)
      return -KERR_INVAL;
    inet->ttl = (uint8_t)number;
    return 0;
  case IP_HDRINCL:
    if (sk->type != SOCK_RAW)
      return -KERR_NOPROTOOPT;
    inet->hdrincl = on;
    return 0;
  case IP_RECVERR:
    inet->recverr = on;
    return 0;
  case IP_PKTINFO:
    inet->pktinfo = on;
    return 0;
  case IP_RECVTTL:
    inet->recvttl = on;
    return 0;
  case IP_RECVTOS:
    inet->recvtos = on;
    return 0;
  case IP_MTU_DISCOVER:
    if (number < IP_PMTUDISC_DONT || number > IP_PMTUDISC_PROBE)
      return -KERR_INVAL;
    inet->pmtudisc = (uint8_t)number;
    return 0;
  case IP_FREEBIND:
    inet->freebind = on;
    return 0;
  case IP_MULTICAST_TTL:
    if (number == -1)
      number = 1;
    if (number < 0 || number > 255)
      return -KERR_INVAL;
    inet->mc_ttl = (uint8_t)number;
    return 0;
  case IP_MULTICAST_LOOP:
    inet->mc_loop = on;
    return 0;
  case IP_RECVOPTS:
  case IP_RETOPTS:
    return 0;
  default:
    return -KERR_NOPROTOOPT;
  }
}

int32_t ip_getsockopt(struct sock *sk, int32_t name, void *value,
                      uint32_t *length) {
  struct inet_sock *inet = inet_sk(sk);
  int32_t result;
  switch (name) {
  case IP_TOS:
    result = inet->tos;
    break;
  case IP_TTL:
    result = inet->ttl ? inet->ttl : IP_DEFAULT_TTL;
    break;
  case IP_HDRINCL:
    result = inet->hdrincl;
    break;
  case IP_RECVERR:
    result = inet->recverr;
    break;
  case IP_PKTINFO:
    result = inet->pktinfo;
    break;
  case IP_RECVTTL:
    result = inet->recvttl;
    break;
  case IP_RECVTOS:
    result = inet->recvtos;
    break;
  case IP_MTU_DISCOVER:
    result = inet->pmtudisc;
    break;
  case IP_FREEBIND:
    result = inet->freebind;
    break;
  case IP_MULTICAST_TTL:
    result = inet->mc_ttl ? inet->mc_ttl : 1;
    break;
  case IP_MULTICAST_LOOP:
    result = inet->mc_loop;
    break;
  case IP_MTU: {
    if (!inet->daddr)
      return -KERR_NOTCONN;
    struct rtable route;
    int32_t status = ip_route_output(inet->daddr, inet->saddr, sk->bound_dev_if, &route);
    if (status)
      return status;
    result = (int32_t)route.mtu;
    break;
  }
  default:
    return -KERR_NOPROTOOPT;
  }
  if (*length < sizeof(int32_t)) {
    if (!*length)
      return -KERR_INVAL;
    *(uint8_t *)value = (uint8_t)result;
    *length = 1;
    return 0;
  }
  memcpy(value, &result, sizeof(result));
  *length = sizeof(result);
  return 0;
}

static void put_cmsg(struct net_msghdr *msg, uint64_t *used, int32_t level,
                     int32_t type, const void *data, uint32_t length) {
  uint64_t space = (sizeof(struct cmsg_header) + length + 7U) & ~7ULL;
  if (!msg->control || *used + sizeof(struct cmsg_header) + length > msg->controllen) {
    msg->flags |= MSG_CTRUNC;
    return;
  }
  struct cmsg_header header = {sizeof(struct cmsg_header) + length, level, type};
  uint8_t *out = (uint8_t *)msg->control + *used;
  memcpy(out, &header, sizeof(header));
  memcpy(out + sizeof(header), data, length);
  *used += space <= msg->controllen - *used ? space : msg->controllen - *used;
}

void ip_cmsg_recv(struct net_msghdr *msg, struct sock *sk,
                  const struct net_buffer *buffer) {
  struct inet_sock *inet = inet_sk(sk);
  uint64_t used = 0;
  const struct ip_cb *cb = IPCB_CONST(buffer);
  if (inet->pktinfo) {
    struct in_pktinfo_k info = {cb->iif, inet_htonl(cb->destination),
                                inet_htonl(cb->destination)};
    put_cmsg(msg, &used, SOL_IP, IP_PKTINFO, &info, sizeof(info));
  }
  if (inet->recvttl) {
    int32_t ttl = cb->ttl;
    put_cmsg(msg, &used, SOL_IP, IP_TTL, &ttl, sizeof(ttl));
  }
  if (inet->recvtos) {
    uint8_t tos = cb->tos;
    put_cmsg(msg, &used, SOL_IP, IP_TOS, &tos, sizeof(tos));
  }
  msg->controllen = used;
}
