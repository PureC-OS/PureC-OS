// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 */
#pragma once
#include <net/netdevice.h>
#include <stdbool.h>
#include <stdint.h>

#define ETH_ALEN 6
#define ETH_HLEN 14
#define ETH_ZLEN 60
#define ETH_P_IP 0x0800
#define ETH_P_ARP 0x0806
#define ETH_P_IPV6 0x86DD
#define ETH_P_802_3_MIN 0x0600

static inline bool is_zero_ether_addr(const uint8_t *address) {
  return !(address[0] | address[1] | address[2] | address[3] | address[4] |
           address[5]);
}
static inline bool is_multicast_ether_addr(const uint8_t *address) {
  return (address[0] & 1U) != 0;
}
static inline bool is_broadcast_ether_addr(const uint8_t *address) {
  return (address[0] & address[1] & address[2] & address[3] & address[4] &
          address[5]) == 0xFF;
}
static inline bool is_valid_ether_addr(const uint8_t *address) {
  return !is_multicast_ether_addr(address) && !is_zero_ether_addr(address);
}

void ether_setup(struct net_device *device);
uint16_t eth_type_trans(struct net_buffer *buffer, struct net_device *device);
bool eth_header(struct net_buffer *buffer, struct net_device *device,
                uint16_t type, const uint8_t *destination);
const uint8_t *eth_source(const struct net_buffer *buffer);
