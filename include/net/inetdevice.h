// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 */
#pragma once
#include <net/netdevice.h>
#include <stdbool.h>
#include <stdint.h>

#define IFA_F_PERMANENT 0x80U
#define IFA_F_DYNAMIC 0x01U

struct in_ifaddr {
  struct in_ifaddr *next;
  uint32_t local;
  uint32_t mask;
  uint32_t broadcast;
  uint8_t prefixlen;
  uint8_t flags;
  uint64_t created_ms;
};

struct in_device {
  struct net_device *device;
  struct in_ifaddr *addresses;
  uint32_t dns;
  uint32_t gateway;
  bool forwarding;
};

enum inet_address_type {
  RTN_UNSPEC = 0,
  RTN_UNICAST = 1,
  RTN_LOCAL = 2,
  RTN_BROADCAST = 3,
  RTN_MULTICAST = 5,
  RTN_UNREACHABLE = 7,
};

struct ipv4_interface_config {
  struct net_device *device;
  uint32_t address;
  uint32_t netmask;
  uint32_t gateway;
  bool configured;
};

void devinet_init(void);
struct in_device *in_dev_get(struct net_device *device);
int32_t inet_addr_add(struct net_device *device, uint32_t address,
                      uint8_t prefixlen, uint8_t flags);
int32_t inet_addr_del(struct net_device *device, uint32_t address);
void inet_addr_flush(struct net_device *device);
uint32_t inet_select_addr(struct net_device *device, uint32_t destination);
bool inet_addr_on_device(struct net_device *device, uint32_t address);
struct net_device *inet_dev_for_local(uint32_t address);
enum inet_address_type inet_addr_type(uint32_t address);
enum inet_address_type inet_dev_addr_type(struct net_device *device,
                                          uint32_t address);
bool inet_dev_has_address(struct net_device *device);
uint32_t inet_prefix_mask(uint8_t prefixlen);
uint8_t inet_mask_prefix(uint32_t mask);

bool ipv4_configure(struct net_device *device, uint32_t address,
                    uint32_t netmask, uint32_t gateway);
bool ipv4_unconfigure(struct net_device *device);
bool ipv4_get_config(struct net_device *device,
                     struct ipv4_interface_config *config);
bool inet_set_dns(struct net_device *device, uint32_t server);
uint32_t inet_get_dns(struct net_device *device);
