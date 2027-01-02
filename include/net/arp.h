// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 */
#pragma once
#include <net/neighbour.h>
#include <stdbool.h>
#include <stdint.h>

#define ARPOP_REQUEST 1
#define ARPOP_REPLY 2

struct arp_stats {
  uint64_t requests_received;
  uint64_t replies_received;
  uint64_t requests_sent;
  uint64_t replies_sent;
  uint64_t malformed;
  uint64_t address_conflicts;
};

extern struct neigh_table arp_tbl;

void arp_init(void);
int32_t arp_output(struct net_device *device, uint32_t nexthop,
                   struct net_buffer *buffer);
void arp_announce(struct net_device *device, uint32_t address);
void arp_confirm(struct net_device *device, uint32_t address);
int32_t arp_set(struct net_device *device, uint32_t address, const uint8_t *ha,
                bool permanent);
int32_t arp_delete(struct net_device *device, uint32_t address);
bool arp_lookup(struct net_device *device, uint32_t address, uint8_t ha[6]);
void arp_get_stats(struct arp_stats *stats);
