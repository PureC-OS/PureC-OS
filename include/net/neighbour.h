// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 */
#pragma once
#include <kernel/sync/spinlock.h>
#include <net/buffer.h>
#include <net/netdevice.h>
#include <stdbool.h>
#include <stdint.h>

#define NUD_INCOMPLETE 0x01U
#define NUD_REACHABLE 0x02U
#define NUD_STALE 0x04U
#define NUD_DELAY 0x08U
#define NUD_PROBE 0x10U
#define NUD_FAILED 0x20U
#define NUD_NOARP 0x40U
#define NUD_PERMANENT 0x80U
#define NUD_NONE 0x00U
#define NUD_VALID                                                              \
  (NUD_PERMANENT | NUD_NOARP | NUD_REACHABLE | NUD_PROBE | NUD_STALE | NUD_DELAY)
#define NUD_CONNECTED (NUD_PERMANENT | NUD_NOARP | NUD_REACHABLE)

#define NEIGH_UPDATE_F_OVERRIDE 0x1U
#define NEIGH_UPDATE_F_ADMIN 0x2U
#define NEIGH_UPDATE_F_CREATE 0x4U

#define NEIGH_KEY_MAX 16

struct neigh_table;

struct neighbour {
  struct neighbour *next;
  struct neighbour *work_next;
  uint32_t refcnt;
  struct neigh_table *table;
  struct net_device *device;
  uint8_t key[NEIGH_KEY_MAX];
  uint8_t ha[6];
  uint8_t state;
  uint8_t probes;
  uint64_t updated_ms;
  uint64_t confirmed_ms;
  uint64_t used_ms;
  uint64_t next_probe_ms;
  struct net_buffer_queue pending;
};

struct neigh_stats {
  uint64_t allocs;
  uint64_t destroys;
  uint64_t lookups;
  uint64_t hits;
  uint64_t res_failed;
  uint64_t unresolved_discards;
  uint64_t solicits;
  uint64_t updates;
};

struct neigh_table {
  const char *name;
  uint32_t key_len;
  uint16_t protocol;
  uint32_t reachable_ms;
  uint32_t retrans_ms;
  uint32_t delay_probe_ms;
  uint32_t gc_stale_ms;
  uint32_t ucast_probes;
  uint32_t mcast_probes;
  uint32_t queue_bytes;
  void (*solicit)(struct net_device *device, const uint8_t *key,
                  const uint8_t *unicast, const struct net_buffer *trigger);
  void (*error_report)(struct net_buffer *buffer);
  spinlock_t lock;
  struct neighbour **buckets;
  uint32_t bucket_count;
  uint32_t entries;
  struct neigh_stats stats;
};

struct neigh_snapshot {
  struct net_device *device;
  uint8_t key[NEIGH_KEY_MAX];
  uint8_t ha[6];
  uint8_t state;
  uint64_t age_ms;
};

void neigh_table_init(struct neigh_table *table);
int32_t neigh_output(struct neigh_table *table, struct net_device *device,
                     const void *key, struct net_buffer *buffer);
int32_t neigh_update(struct neigh_table *table, struct net_device *device,
                     const void *key, const uint8_t *ha, uint8_t state,
                     uint32_t flags);
bool neigh_lookup_ha(struct neigh_table *table, struct net_device *device,
                     const void *key, uint8_t ha[6], uint8_t *state);
bool neigh_exists(struct neigh_table *table, struct net_device *device,
                  const void *key);
void neigh_confirm(struct neigh_table *table, struct net_device *device,
                   const void *key);
int32_t neigh_delete(struct neigh_table *table, struct net_device *device,
                     const void *key);
void neigh_flush_device(struct neigh_table *table, struct net_device *device);
void neigh_periodic(struct neigh_table *table, uint64_t now_ms);
uint32_t neigh_snapshot(struct neigh_table *table, struct neigh_snapshot **out);
uint32_t neigh_count(struct neigh_table *table);
