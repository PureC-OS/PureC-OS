// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 */
#pragma once
#include <net/inetdevice.h>
#include <stdbool.h>
#include <stdint.h>

#define RT_TABLE_MAIN 254
#define RT_TABLE_LOCAL 255

#define RTPROT_KERNEL 2
#define RTPROT_BOOT 3
#define RTPROT_STATIC 4
#define RTPROT_DHCP 16

#define RT_SCOPE_UNIVERSE 0
#define RT_SCOPE_LINK 253
#define RT_SCOPE_HOST 254

struct fib_route {
  struct fib_route *next;
  uint32_t destination;
  uint32_t gateway;
  uint32_t prefsrc;
  uint32_t metric;
  struct net_device *device;
  uint8_t prefixlen;
  uint8_t type;
  uint8_t table;
  uint8_t protocol;
  uint8_t scope;
};

struct rtable {
  struct net_device *device;
  uint32_t destination;
  uint32_t gateway;
  uint32_t source;
  uint32_t mtu;
  uint8_t type;
};

void ip_route_init(void);
int32_t fib_add(const struct fib_route *route);
int32_t fib_del(const struct fib_route *route);
void fib_flush_device(struct net_device *device);
int32_t ip_route_output(uint32_t destination, uint32_t source, int32_t oif,
                        struct rtable *result);
enum inet_address_type ip_route_input_type(uint32_t destination,
                                           struct net_device *device);
uint32_t ip_route_nexthop(const struct rtable *route);
void ipv4_update_pmtu(uint32_t destination, uint32_t mtu);
uint32_t ipv4_pmtu(uint32_t destination, struct net_device *device);
uint32_t fib_snapshot(struct fib_route **out);
