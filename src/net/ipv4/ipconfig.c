// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 */
#include <drivers/interrupts/timer.h>
#include <kernel/klog.h>
#include <kernel/sync/spinlock.h>
#include <lib/string.h>
#include <mm/kmalloc.h>
#include <net/checksum.h>
#include <net/debug.h>
#include <net/inet.h>
#include <net/inetdevice.h>
#include <net/ipconfig.h>
#include <net/net.h>
#include <net/udp.h>

#define DHCP_CLIENT_PORT 68
#define DHCP_SERVER_PORT 67
#define DHCP_PACKET_CAPACITY 576U
#define DHCP_MAGIC_COOKIE 0x63825363U
#define DHCP_RETRY_MS 4000ULL
#define DHCP_MAX_RETRIES 5

#define DHCP_DISCOVER 1
#define DHCP_OFFER 2
#define DHCP_REQUEST 3
#define DHCP_ACK 5
#define DHCP_NAK 6

enum dhcp_state {
  DHCP_STATE_INIT = 0,
  DHCP_STATE_SELECTING = 1,
  DHCP_STATE_REQUESTING = 2,
  DHCP_STATE_BOUND = 3
};

struct dhcp_client {
  struct dhcp_client *next;
  struct net_device *device;
  enum dhcp_state state;
  uint32_t transaction;
  uint32_t offered_address;
  uint32_t server;
  uint32_t netmask;
  uint32_t gateway;
  uint32_t dns;
  uint32_t lease_seconds;
  uint64_t last_send_ms;
  uint64_t lease_start_ms;
  uint8_t retries;
};

static spinlock_t clients_lock = SPINLOCK_INIT;
static struct dhcp_client *clients;

static struct dhcp_client *find_locked(struct net_device *device) {
  for (struct dhcp_client *c = clients; c; c = c->next)
    if (c->device == device)
      return c;
  return 0;
}

static bool append_option(uint8_t *packet, uint32_t *offset, uint8_t code,
                          const void *value, uint8_t length) {
  if (*offset + 2U + length >= DHCP_PACKET_CAPACITY)
    return false;
  packet[(*offset)++] = code;
  packet[(*offset)++] = length;
  memcpy(packet + *offset, value, length);
  *offset += length;
  return true;
}

static void send_message(const struct dhcp_client *client, uint8_t type) {
  uint8_t packet[DHCP_PACKET_CAPACITY];
  memset(packet, 0, sizeof(packet));
  packet[0] = 1;
  packet[1] = 1;
  packet[2] = 6;
  net_write_be32(packet + 4, client->transaction);
  net_write_be16(packet + 10, 0x8000);
  memcpy(packet + 28, client->device->mac, 6);
  net_write_be32(packet + 236, DHCP_MAGIC_COOKIE);
  uint32_t offset = 240;
  if (!append_option(packet, &offset, 53, &type, 1))
    return;
  if (type == DHCP_DISCOVER) {
    static const uint8_t parameters[4] = {1, 3, 6, 51};
    if (!append_option(packet, &offset, 55, parameters, sizeof(parameters)))
      return;
  } else {
    uint8_t address[4];
    net_write_be32(address, client->offered_address);
    if (!append_option(packet, &offset, 50, address, 4))
      return;
    net_write_be32(address, client->server);
    if (!append_option(packet, &offset, 54, address, 4))
      return;
  }
  packet[offset++] = 255;
  (void)udp_kernel_send(client->device, 0, INADDR_BROADCAST, DHCP_CLIENT_PORT,
                        DHCP_SERVER_PORT, packet, offset);
}

static void parse_options(struct dhcp_client *client, const uint8_t *packet,
                          uint32_t length, uint8_t *type) {
  uint32_t offset = 240;
  while (offset < length) {
    uint8_t code = packet[offset++];
    if (code == 255)
      break;
    if (code == 0)
      continue;
    if (offset >= length)
      break;
    uint8_t size = packet[offset++];
    if (offset + size > length)
      break;
    if (code == 53 && size == 1)
      *type = packet[offset];
    else if (code == 54 && size == 4)
      client->server = net_read_be32(packet + offset);
    else if (code == 1 && size == 4)
      client->netmask = net_read_be32(packet + offset);
    else if (code == 3 && size >= 4)
      client->gateway = net_read_be32(packet + offset);
    else if (code == 6 && size >= 4)
      client->dns = net_read_be32(packet + offset);
    else if (code == 51 && size == 4)
      client->lease_seconds = net_read_be32(packet + offset);
    offset += size;
  }
}

struct bound_result {
  struct net_device *device;
  uint32_t address;
  uint32_t netmask;
  uint32_t gateway;
  uint32_t dns;
};

static void receive_message(struct net_buffer *buffer, const struct udp_skb_cb *cb) {
  if (cb->source_port != DHCP_SERVER_PORT || buffer->length < 241U)
    return;
  const uint8_t *packet = buffer->data;
  struct net_device *device = dev_get_by_index(cb->iif);
  struct bound_result bound = {0};
  bool send_request = false;
  struct dhcp_client snapshot;
  uint64_t irq = spin_lock_irqsave(&clients_lock);
  struct dhcp_client *client = find_locked(device);
  if (!client || packet[0] != 2 || packet[1] != 1 || packet[2] != 6 ||
      net_read_be32(packet + 4) != client->transaction ||
      net_read_be32(packet + 236) != DHCP_MAGIC_COOKIE ||
      memcmp(packet + 28, client->device->mac, 6) != 0) {
    spin_unlock_irqrestore(&clients_lock, irq);
    return;
  }
  uint8_t type = 0;
  parse_options(client, packet, buffer->length, &type);
  if (type == DHCP_OFFER && client->state == DHCP_STATE_SELECTING) {
    client->offered_address = net_read_be32(packet + 16);
    if (client->offered_address && client->server) {
      client->state = DHCP_STATE_REQUESTING;
      client->retries = 0;
      client->last_send_ms = timer_ticks();
      snapshot = *client;
      send_request = true;
    }
  } else if (type == DHCP_ACK && client->state == DHCP_STATE_REQUESTING) {
    uint32_t address = net_read_be32(packet + 16);
    bound.device = client->device;
    bound.address = address ? address : client->offered_address;
    bound.netmask = client->netmask ? client->netmask : 0xFFFFFF00U;
    bound.gateway = client->gateway;
    bound.dns = client->dns;
    client->lease_start_ms = timer_ticks();
    client->state = DHCP_STATE_BOUND;
  } else if (type == DHCP_NAK) {
    client->state = DHCP_STATE_INIT;
    client->retries = 0;
  }
  spin_unlock_irqrestore(&clients_lock, irq);
  if (send_request)
    send_message(&snapshot, DHCP_REQUEST);
  if (!bound.device)
    return;
  if (!ipv4_configure(bound.device, bound.address, bound.netmask, bound.gateway))
    return;
  if (bound.dns)
    (void)inet_set_dns(bound.device, bound.dns);
  klogf(KLOG_OK, "dhcp: %s address=" NET_IPV4_FMT " gateway=" NET_IPV4_FMT,
        bound.device->name, NET_IPV4_ARGS(bound.address), NET_IPV4_ARGS(bound.gateway));
}

bool dhcp_start(struct net_device *device) {
  if (!device || !device->registered)
    return false;
  struct dhcp_client *fresh = kzalloc(sizeof(*fresh));
  uint64_t irq = spin_lock_irqsave(&clients_lock);
  struct dhcp_client *existing = find_locked(device);
  if (existing) {
    uint32_t transaction = existing->transaction + 1U;
    struct dhcp_client *next = existing->next;
    memset(existing, 0, sizeof(*existing));
    existing->next = next;
    existing->device = device;
    existing->transaction = transaction;
    spin_unlock_irqrestore(&clients_lock, irq);
    kfree(fresh);
    return true;
  }
  bool first = clients == 0;
  if (fresh) {
    fresh->device = device;
    fresh->transaction = 0x50430000U | ((uint32_t)device->mac[4] << 8) | device->mac[5];
    fresh->next = clients;
    clients = fresh;
  }
  spin_unlock_irqrestore(&clients_lock, irq);
  if (!fresh)
    return false;
  if (first && !udp_kernel_port_bound(DHCP_CLIENT_PORT) &&
      !udp_kernel_bind(DHCP_CLIENT_PORT, receive_message)) {
    (void)dhcp_stop(device);
    return false;
  }
  return true;
}

bool dhcp_stop(struct net_device *device) {
  struct dhcp_client *victim = 0;
  uint64_t irq = spin_lock_irqsave(&clients_lock);
  for (struct dhcp_client **link = &clients; *link; link = &(*link)->next)
    if ((*link)->device == device) {
      victim = *link;
      *link = victim->next;
      break;
    }
  bool empty = clients == 0;
  spin_unlock_irqrestore(&clients_lock, irq);
  kfree(victim);
  if (empty)
    (void)udp_kernel_unbind(DHCP_CLIENT_PORT);
  return victim != 0;
}

bool dhcp_is_bound(struct net_device *device) {
  uint64_t irq = spin_lock_irqsave(&clients_lock);
  struct dhcp_client *client = find_locked(device);
  bool bound = client && client->state == DHCP_STATE_BOUND;
  spin_unlock_irqrestore(&clients_lock, irq);
  return bound;
}

static void dhcp_poll(uint64_t now) {
  for (;;) {
    struct dhcp_client snapshot;
    uint8_t type = 0;
    bool send = false;
    uint64_t irq = spin_lock_irqsave(&clients_lock);
    for (struct dhcp_client *c = clients; c && !send; c = c->next) {
      if (!netif_carrier_ok(c->device))
        continue;
      if (c->state == DHCP_STATE_BOUND) {
        if (c->lease_seconds &&
            now - c->lease_start_ms >= (uint64_t)c->lease_seconds * 1000ULL) {
          c->state = DHCP_STATE_INIT;
          c->retries = 0;
        }
        continue;
      }
      if (c->state != DHCP_STATE_INIT && now - c->last_send_ms < DHCP_RETRY_MS)
        continue;
      if (c->retries >= DHCP_MAX_RETRIES) {
        c->state = DHCP_STATE_INIT;
        c->retries = 0;
        continue;
      }
      type = c->state == DHCP_STATE_REQUESTING ? DHCP_REQUEST : DHCP_DISCOVER;
      if (c->state == DHCP_STATE_INIT)
        c->state = DHCP_STATE_SELECTING;
      c->last_send_ms = now;
      c->retries++;
      snapshot = *c;
      send = true;
    }
    spin_unlock_irqrestore(&clients_lock, irq);
    if (!send)
      return;
    send_message(&snapshot, type);
  }
}

static struct net_periodic dhcp_periodic = {.name = "dhcp", .run = dhcp_poll,
                                            .period_ms = 100};

void ipconfig_init(void) { net_register_periodic(&dhcp_periodic); }

void ipconfig_start_all(void) {
  for (struct net_device *d = net_device_first(); d; d = net_device_next(d)) {
    if (netif_is_loopback(d) || strncmp(d->name, "wlan", 4) == 0)
      continue;
    (void)dhcp_start(d);
  }
}
