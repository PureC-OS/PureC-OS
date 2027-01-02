// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 */
#include <kernel/klog.h>
#include <lib/format.h>
#include <lib/string.h>
#include <net/debug.h>
#include <net/ethernet.h>
#include <net/net.h>
#include <net/netdevice.h>

#define FRAME_MIN ETH_HLEN

static spinlock_t devices_lock = SPINLOCK_INIT;
static struct net_device *devices_head;
static struct net_device *devices_tail;
static int32_t next_ifindex = 1;
static uint32_t ethernet_count;
static struct netdev_notifier *notifiers;
static struct packet_type *handlers;
static struct packet_type *taps;

static void count(uint64_t *counter, uint64_t amount) {
  __atomic_fetch_add(counter, amount, __ATOMIC_RELAXED);
}

static void notify(struct net_device *device, enum netdev_event event) {
  for (struct netdev_notifier *n = __atomic_load_n(&notifiers, __ATOMIC_ACQUIRE);
       n; n = n->next)
    n->notify(device, event);
}

void register_netdevice_notifier(struct netdev_notifier *notifier) {
  uint64_t flags = spin_lock_irqsave(&devices_lock);
  notifier->next = notifiers;
  __atomic_store_n(&notifiers, notifier, __ATOMIC_RELEASE);
  spin_unlock_irqrestore(&devices_lock, flags);
  for (struct net_device *d = net_device_first(); d; d = net_device_next(d))
    notifier->notify(d, NETDEV_REGISTER);
}

void dev_add_pack(struct packet_type *type) {
  uint64_t flags = spin_lock_irqsave(&devices_lock);
  struct packet_type **list = type->type == ETH_P_ALL ? &taps : &handlers;
  type->next = *list;
  __atomic_store_n(list, type, __ATOMIC_RELEASE);
  spin_unlock_irqrestore(&devices_lock, flags);
}

struct net_device *net_device_first(void) {
  return __atomic_load_n(&devices_head, __ATOMIC_ACQUIRE);
}

struct net_device *net_device_next(const struct net_device *device) {
  return __atomic_load_n(&device->next, __ATOMIC_ACQUIRE);
}

uint32_t net_device_count(void) {
  uint32_t total = 0;
  for (struct net_device *d = net_device_first(); d; d = net_device_next(d))
    total++;
  return total;
}

struct net_device *net_device_get(uint32_t index) {
  for (struct net_device *d = net_device_first(); d; d = net_device_next(d))
    if (!index--)
      return d;
  return 0;
}

struct net_device *dev_get_by_name(const char *name) {
  if (!name)
    return 0;
  for (struct net_device *d = net_device_first(); d; d = net_device_next(d))
    if (strcmp(d->name, name) == 0)
      return d;
  return 0;
}

struct net_device *dev_get_by_index(int32_t ifindex) {
  for (struct net_device *d = net_device_first(); d; d = net_device_next(d))
    if (d->ifindex == ifindex)
      return d;
  return 0;
}

struct net_device *net_device_default(void) {
  for (struct net_device *d = net_device_first(); d; d = net_device_next(d))
    if (!netif_is_loopback(d) && netif_running(d) && netif_carrier_ok(d))
      return d;
  for (struct net_device *d = net_device_first(); d; d = net_device_next(d))
    if (!netif_is_loopback(d))
      return d;
  return 0;
}

static void carrier_flags(struct net_device *device, bool up) {
  if (up)
    __atomic_fetch_or(&device->flags, IFF_RUNNING | IFF_LOWER_UP,
                      __ATOMIC_RELAXED);
  else
    __atomic_fetch_and(&device->flags, ~(IFF_RUNNING | IFF_LOWER_UP),
                       __ATOMIC_RELAXED);
}

bool net_device_register(struct net_device *device) {
  if (!device || !device->ops || !device->ops->transmit || !device->ops->poll ||
      device->registered)
    return false;
  if (!device->mtu || device->mtu > NET_ETHERNET_MTU)
    device->mtu = NET_ETHERNET_MTU;
  if (!device->type)
    ether_setup(device);
  if (!device->tx_queue_len)
    device->tx_queue_len = NET_DEVICE_TX_QUEUE_LEN;
  device->flags |= IFF_UP;
  carrier_flags(device, device->cached_link_up);
  device->next = 0;
  uint64_t flags = spin_lock_irqsave(&devices_lock);
  device->ifindex = next_ifindex++;
  device->registered = true;
  if (devices_tail)
    __atomic_store_n(&devices_tail->next, device, __ATOMIC_RELEASE);
  else
    __atomic_store_n(&devices_head, device, __ATOMIC_RELEASE);
  devices_tail = device;
  spin_unlock_irqrestore(&devices_lock, flags);
  notify(device, NETDEV_REGISTER);
  notify(device, NETDEV_UP);
  return true;
}

bool netdev_register(struct device *parent, struct net_device *device) {
  const uint8_t *mac = device->mac;
  if (!is_valid_ether_addr(mac) || is_broadcast_ether_addr(mac)) {
    dev_err(parent, "invalid MAC address");
    return false;
  }
  uint32_t number = __atomic_fetch_add(&ethernet_count, 1, __ATOMIC_RELAXED);
  kformat(device->name, sizeof(device->name), "eth%u", number);
  device->cached_link_up =
      device->ops->link_up && device->ops->link_up(device->driver_context);
  if (!net_device_register(device)) {
    dev_err(parent, "cannot register %s", device->name);
    return false;
  }
  klogf(KLOG_OK, "%s: %s %02x:%02x:%02x:%02x:%02x:%02x link=%s", parent->name,
        device->name, mac[0], mac[1], mac[2], mac[3], mac[4], mac[5],
        device->cached_link_up ? "up" : "down");
  return true;
}

int32_t dev_change_flags(struct net_device *device, uint32_t flags) {
  uint32_t changeable = IFF_UP | IFF_DEBUG | IFF_PROMISC | IFF_NOARP;
  uint32_t old = __atomic_load_n(&device->flags, __ATOMIC_RELAXED);
  uint32_t fresh = (old & ~changeable) | (flags & changeable);
  __atomic_store_n(&device->flags, fresh, __ATOMIC_RELEASE);
  if ((old ^ fresh) & IFF_UP) {
    notify(device, (fresh & IFF_UP) ? NETDEV_UP : NETDEV_DOWN);
    if (!(fresh & IFF_UP)) {
      net_buffer_queue_clear(&device->tx_backlog);
      net_buffer_queue_clear(&device->rx_queue);
    }
  }
  return 0;
}

void netif_carrier_changed(struct net_device *device, bool up) {
  bool old = __atomic_exchange_n(&device->cached_link_up, up, __ATOMIC_ACQ_REL);
  carrier_flags(device, up);
  if (old != up) {
    net_dbg("net: %s carrier %s", device->name, up ? "up" : "down");
    notify(device, NETDEV_CHANGE);
  }
}

static bool frame_is_sane(const struct net_device *device,
                          const struct net_buffer *buffer) {
  return device && device->registered && buffer->length >= FRAME_MIN &&
         buffer->length <= NET_ETHERNET_MAX_FRAME_SIZE;
}

static void deliver_taps(struct net_buffer *buffer, struct net_device *device) {
  for (struct packet_type *t = __atomic_load_n(&taps, __ATOMIC_ACQUIRE); t;
       t = t->next)
    if (!t->device || t->device == device)
      t->func(buffer, device, t);
}

static bool hand_to_driver(struct net_device *device, struct net_buffer *buffer) {
  uint32_t length = buffer->length;
  if (!device->ops->transmit(device->driver_context, buffer))
    return false;
  count(&device->stats.tx_packets, 1);
  count(&device->stats.tx_bytes, length);
  return true;
}

static void drain_backlog_locked(struct net_device *device) {
  for (;;) {
    struct net_buffer *head = net_buffer_queue_peek(&device->tx_backlog);
    if (!head)
      return;
    net_buffer_release(head);
    if (!hand_to_driver(device, head))
      return;
    (void)net_buffer_queue_pop(&device->tx_backlog);
  }
}

bool dev_queue_xmit(struct net_buffer *buffer) {
  if (!buffer)
    return false;
  struct net_device *device = buffer->device;
  if (!frame_is_sane(device, buffer) || !netif_running(device)) {
    if (device)
      count(&device->stats.tx_dropped, 1);
    net_buffer_release(buffer);
    return false;
  }
  buffer->pkt_type = PACKET_OUTGOING;
  if (__atomic_load_n(&taps, __ATOMIC_ACQUIRE))
    deliver_taps(buffer, device);
  bool accepted = true;
  uint64_t flags = spin_lock_irqsave(&device->tx_lock);
  if (!net_buffer_queue_empty(&device->tx_backlog))
    drain_backlog_locked(device);
  if (net_buffer_queue_empty(&device->tx_backlog) &&
      hand_to_driver(device, buffer)) {
    spin_unlock_irqrestore(&device->tx_lock, flags);
    return true;
  }
  if (device->tx_backlog.count < device->tx_queue_len) {
    net_buffer_queue_push(&device->tx_backlog, buffer);
    count(&device->stats.tx_requeued, 1);
  } else {
    accepted = false;
  }
  spin_unlock_irqrestore(&device->tx_lock, flags);
  if (!accepted) {
    count(&device->stats.tx_dropped, 1);
    net_buffer_release(buffer);
  }
  return accepted;
}

bool net_device_transmit(struct net_device *device, struct net_buffer *buffer) {
  if (!buffer)
    return false;
  buffer->device = device;
  return dev_queue_xmit(buffer);
}

void net_tx_action(void) {
  for (struct net_device *d = net_device_first(); d; d = net_device_next(d)) {
    if (net_buffer_queue_empty(&d->tx_backlog))
      continue;
    uint64_t flags = spin_lock_irqsave(&d->tx_lock);
    drain_backlog_locked(d);
    spin_unlock_irqrestore(&d->tx_lock, flags);
  }
}

bool net_device_receive(struct net_device *device, struct net_buffer *buffer) {
  if (!buffer)
    return false;
  if (!frame_is_sane(device, buffer) || !netif_running(device)) {
    net_buffer_release(buffer);
    if (device)
      count(&device->stats.rx_errors, 1);
    return false;
  }
  buffer->device = device;
  count(&device->stats.rx_packets, 1);
  count(&device->stats.rx_bytes, buffer->length);
  net_buffer_queue_push(&device->rx_queue, buffer);
  net_wake_service();
  return true;
}

void net_device_poll_all(uint32_t budget_per_device) {
  if (!budget_per_device)
    return;
  for (struct net_device *d = net_device_first(); d; d = net_device_next(d)) {
    d->ops->poll(d->driver_context, budget_per_device);
    if (d->ops->link_up)
      netif_carrier_changed(d, d->ops->link_up(d->driver_context));
  }
}

static void receive_one(struct net_device *device, struct net_buffer *buffer) {
  uint16_t protocol = eth_type_trans(buffer, device);
  if (!protocol) {
    count(&device->stats.rx_errors, 1);
    return;
  }
  if (buffer->pkt_type == PACKET_MULTICAST || buffer->pkt_type == PACKET_BROADCAST)
    count(&device->stats.multicast, 1);
  if (__atomic_load_n(&taps, __ATOMIC_ACQUIRE))
    deliver_taps(buffer, device);
  for (struct packet_type *t = __atomic_load_n(&handlers, __ATOMIC_ACQUIRE); t;
       t = t->next) {
    if (t->type != protocol || (t->device && t->device != device))
      continue;
    t->func(buffer, device, t);
    return;
  }
  count(&device->stats.rx_nohandler, 1);
}

uint32_t net_rx_action(uint32_t budget) {
  uint32_t done = 0;
  for (struct net_device *d = net_device_first(); d; d = net_device_next(d)) {
    struct net_buffer *buffer;
    while (done < budget && (buffer = net_buffer_queue_pop(&d->rx_queue))) {
      receive_one(d, buffer);
      net_buffer_release(buffer);
      done++;
    }
  }
  return done;
}
