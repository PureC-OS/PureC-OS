// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 */
#include <lib/format.h>
#include <lib/string.h>
#include <mm/kmalloc.h>
#include <net/arp.h>
#include <net/checksum.h>
#include <net/debug.h>
#include <net/ethernet.h>
#include <net/inet.h>
#include <net/inetdevice.h>
#include <net/ip.h>
#include <net/net.h>
#include <net/proc.h>
#include <uapi/kernel/errno.h>

#define ARP_HARDWARE_ETHERNET 1
#define ARP_PACKET_LENGTH 28U

static struct arp_stats counters;

static void count(uint64_t *counter) {
  __atomic_fetch_add(counter, 1, __ATOMIC_RELAXED);
}

static void key_of(uint32_t address, uint8_t key[4]) { memcpy(key, &address, 4); }

static uint32_t address_of(const uint8_t *key) {
  uint32_t address;
  memcpy(&address, key, 4);
  return address;
}

static bool arp_send(struct net_device *device, uint16_t operation,
                     uint32_t sender, const uint8_t *target_ha, uint32_t target,
                     const uint8_t *destination) {
  struct net_buffer *buffer = net_buffer_alloc(ARP_PACKET_LENGTH);
  if (!buffer)
    return false;
  uint8_t *packet = net_buffer_append(buffer, ARP_PACKET_LENGTH);
  memset(packet, 0, ARP_PACKET_LENGTH);
  net_write_be16(packet, ARP_HARDWARE_ETHERNET);
  net_write_be16(packet + 2, ETH_P_IP);
  packet[4] = ETH_ALEN;
  packet[5] = 4;
  net_write_be16(packet + 6, operation);
  memcpy(packet + 8, device->mac, ETH_ALEN);
  net_write_be32(packet + 14, sender);
  if (target_ha)
    memcpy(packet + 18, target_ha, ETH_ALEN);
  net_write_be32(packet + 24, target);
  if (!eth_header(buffer, device, ETH_P_ARP, destination ? destination : device->broadcast)) {
    net_buffer_release(buffer);
    return false;
  }
  count(operation == ARPOP_REQUEST ? &counters.requests_sent : &counters.replies_sent);
  return dev_queue_xmit(buffer);
}

static void arp_solicit(struct net_device *device, const uint8_t *key,
                        const uint8_t *unicast, const struct net_buffer *trigger) {
  (void)trigger;
  uint32_t target = address_of(key);
  uint32_t sender = inet_select_addr(device, target);
  if (!sender && inet_dev_has_address(device))
    return;
  net_dbg("arp: %s who-has " NET_IPV4_FMT " tell " NET_IPV4_FMT "%s", device->name,
          NET_IPV4_ARGS(target), NET_IPV4_ARGS(sender), unicast ? " (unicast)" : "");
  (void)arp_send(device, ARPOP_REQUEST, sender, 0, target, unicast);
}

static void arp_error_report(struct net_buffer *buffer) {
  ip_local_error(buffer, KERR_HOSTUNREACH);
}

struct neigh_table arp_tbl = {
    .name = "arp",
    .key_len = 4,
    .protocol = ETH_P_IP,
    .reachable_ms = 30000,
    .retrans_ms = 1000,
    .delay_probe_ms = 5000,
    .gc_stale_ms = 60000,
    .ucast_probes = 3,
    .mcast_probes = 3,
    .queue_bytes = 64U * 1024U,
    .solicit = arp_solicit,
    .error_report = arp_error_report,
};

static void arp_rcv(struct net_buffer *buffer, struct net_device *device,
                    struct packet_type *type) {
  (void)type;
  const uint8_t *packet = buffer->data;
  if (buffer->length < ARP_PACKET_LENGTH ||
      net_read_be16(packet) != ARP_HARDWARE_ETHERNET ||
      net_read_be16(packet + 2) != ETH_P_IP || packet[4] != ETH_ALEN ||
      packet[5] != 4) {
    count(&counters.malformed);
    return;
  }
  uint16_t operation = net_read_be16(packet + 6);
  const uint8_t *sender_ha = packet + 8;
  uint32_t sender = net_read_be32(packet + 14);
  uint32_t target = net_read_be32(packet + 24);
  if ((operation != ARPOP_REQUEST && operation != ARPOP_REPLY) ||
      !is_valid_ether_addr(sender_ha) || ipv4_is_multicast(target) ||
      ipv4_is_loopback(target) || ipv4_is_multicast(sender) ||
      ipv4_is_loopback(sender)) {
    count(&counters.malformed);
    return;
  }
  count(operation == ARPOP_REQUEST ? &counters.requests_received
                                   : &counters.replies_received);
  uint8_t key[4];
  if (sender && inet_addr_on_device(device, sender) &&
      memcmp(sender_ha, device->mac, ETH_ALEN) != 0) {
    count(&counters.address_conflicts);
    klogf(KLOG_WARN, "arp: %s address " NET_IPV4_FMT " is also used by %02x:%02x:%02x:%02x:%02x:%02x",
          device->name, NET_IPV4_ARGS(sender), sender_ha[0], sender_ha[1],
          sender_ha[2], sender_ha[3], sender_ha[4], sender_ha[5]);
    return;
  }
  bool for_us = target && inet_addr_on_device(device, target);
  if (operation == ARPOP_REQUEST && for_us) {
    if (sender) {
      key_of(sender, key);
      (void)neigh_update(&arp_tbl, device, key, sender_ha, NUD_STALE,
                         NEIGH_UPDATE_F_OVERRIDE | NEIGH_UPDATE_F_CREATE);
    }
    (void)arp_send(device, ARPOP_REPLY, target, sender_ha, sender, sender_ha);
    return;
  }
  if (!sender)
    return;
  key_of(sender, key);
  bool gratuitous = sender == target;
  if (operation == ARPOP_REPLY && !gratuitous &&
      buffer->pkt_type == PACKET_HOST)
    (void)neigh_update(&arp_tbl, device, key, sender_ha, NUD_REACHABLE,
                       NEIGH_UPDATE_F_OVERRIDE);
  else if (neigh_exists(&arp_tbl, device, key))
    (void)neigh_update(&arp_tbl, device, key, sender_ha, NUD_STALE,
                       gratuitous ? NEIGH_UPDATE_F_OVERRIDE : 0);
}

int32_t arp_output(struct net_device *device, uint32_t nexthop,
                   struct net_buffer *buffer) {
  uint8_t key[4];
  key_of(nexthop, key);
  return neigh_output(&arp_tbl, device, key, buffer);
}

void arp_announce(struct net_device *device, uint32_t address) {
  if (device->flags & IFF_NOARP)
    return;
  (void)arp_send(device, ARPOP_REQUEST, address, 0, address, 0);
}

void arp_confirm(struct net_device *device, uint32_t address) {
  uint8_t key[4];
  key_of(address, key);
  neigh_confirm(&arp_tbl, device, key);
}

int32_t arp_set(struct net_device *device, uint32_t address, const uint8_t *ha,
                bool permanent) {
  if (!device || !ha || !is_valid_ether_addr(ha))
    return -KERR_INVAL;
  uint8_t key[4];
  key_of(address, key);
  return neigh_update(&arp_tbl, device, key, ha,
                      permanent ? NUD_PERMANENT : NUD_REACHABLE,
                      NEIGH_UPDATE_F_ADMIN | NEIGH_UPDATE_F_OVERRIDE |
                          NEIGH_UPDATE_F_CREATE);
}

int32_t arp_delete(struct net_device *device, uint32_t address) {
  uint8_t key[4];
  key_of(address, key);
  return neigh_delete(&arp_tbl, device, key);
}

bool arp_lookup(struct net_device *device, uint32_t address, uint8_t ha[6]) {
  uint8_t key[4];
  key_of(address, key);
  return neigh_lookup_ha(&arp_tbl, device, key, ha, 0);
}

void arp_get_stats(struct arp_stats *stats) {
  if (stats)
    *stats = counters;
}

static const char *state_name(uint8_t state) {
  switch (state) {
  case NUD_INCOMPLETE:
    return "INCOMPLETE";
  case NUD_REACHABLE:
    return "REACHABLE";
  case NUD_STALE:
    return "STALE";
  case NUD_DELAY:
    return "DELAY";
  case NUD_PROBE:
    return "PROBE";
  case NUD_FAILED:
    return "FAILED";
  case NUD_NOARP:
    return "NOARP";
  case NUD_PERMANENT:
    return "PERMANENT";
  default:
    return "NONE";
  }
}

static void show_arp(struct seq_out *out) {
  struct neigh_snapshot *list;
  uint32_t total = neigh_snapshot(&arp_tbl, &list);
  seq_printf(out, "IP address       HW type     Flags       HW address            Mask     Device     State       Age\n");
  for (uint32_t i = 0; i < total; i++) {
    const struct neigh_snapshot *s = &list[i];
    uint32_t address = address_of(s->key);
    uint32_t flags = (s->state & NUD_VALID) ? 0x2U : 0U;
    if (s->state & NUD_PERMANENT)
      flags |= 0x4U;
    char ip[20];
    kformat(ip, sizeof(ip), NET_IPV4_FMT, NET_IPV4_ARGS(address));
    seq_printf(out, "%-16s 0x1         0x%-9x %02x:%02x:%02x:%02x:%02x:%02x     *        %-10s %-11s %llu\n",
               ip, flags, s->ha[0], s->ha[1], s->ha[2], s->ha[3], s->ha[4], s->ha[5],
               s->device->name, state_name(s->state),
               (unsigned long long)(s->age_ms / 1000ULL));
  }
  kfree(list);
  struct neigh_stats *st = &arp_tbl.stats;
  seq_printf(out, "# entries %u lookups %llu hits %llu solicits %llu failed %llu discards %llu\n",
             neigh_count(&arp_tbl), (unsigned long long)st->lookups,
             (unsigned long long)st->hits, (unsigned long long)st->solicits,
             (unsigned long long)st->res_failed,
             (unsigned long long)st->unresolved_discards);
  seq_printf(out, "# requests in %llu out %llu replies in %llu out %llu malformed %llu conflicts %llu\n",
             (unsigned long long)counters.requests_received,
             (unsigned long long)counters.requests_sent,
             (unsigned long long)counters.replies_received,
             (unsigned long long)counters.replies_sent,
             (unsigned long long)counters.malformed,
             (unsigned long long)counters.address_conflicts);
}

static void arp_periodic_run(uint64_t now) { neigh_periodic(&arp_tbl, now); }

static struct packet_type arp_packet_type = {.type = ETH_P_ARP, .func = arp_rcv};
static struct proc_dir_entry arp_entry = {.name = "arp", .show = show_arp};
static struct net_periodic arp_periodic = {.name = "arp", .run = arp_periodic_run,
                                           .period_ms = 100};

void arp_init(void) {
  neigh_table_init(&arp_tbl);
  dev_add_pack(&arp_packet_type);
  proc_net_register(&arp_entry);
  net_register_periodic(&arp_periodic);
}
