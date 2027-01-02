// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 */
#include <drivers/interrupts/timer.h>
#include <kernel/sync/spinlock.h>
#include <lib/string.h>
#include <mm/kmalloc.h>
#include <net/arp.h>
#include <net/debug.h>
#include <net/inet.h>
#include <net/inetdevice.h>
#include <net/route.h>
#include <uapi/kernel/errno.h>

static spinlock_t devinet_lock = SPINLOCK_INIT;

uint32_t inet_prefix_mask(uint8_t prefixlen) {
  return prefixlen ? 0xFFFFFFFFU << (32U - prefixlen) : 0;
}

uint8_t inet_mask_prefix(uint32_t mask) {
  uint8_t bits = 0;
  while (bits < 32 && (mask & (0x80000000U >> bits)))
    bits++;
  return bits;
}

struct in_device *in_dev_get(struct net_device *device) {
  if (!device)
    return 0;
  struct in_device *existing = __atomic_load_n(&device->ip_ptr, __ATOMIC_ACQUIRE);
  if (existing)
    return existing;
  struct in_device *fresh = kzalloc(sizeof(*fresh));
  if (!fresh)
    return 0;
  fresh->device = device;
  struct in_device *expected = 0;
  if (__atomic_compare_exchange_n(&device->ip_ptr, &expected, fresh, false,
                                  __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
    return fresh;
  kfree(fresh);
  return expected;
}

static void add_routes(struct net_device *device, const struct in_ifaddr *ifa) {
  bool loopback = netif_is_loopback(device);
  struct fib_route local = {
      .destination = loopback ? (ifa->local & ifa->mask) : ifa->local,
      .prefixlen = loopback ? ifa->prefixlen : 32,
      .prefsrc = ifa->local,
      .device = device,
      .type = RTN_LOCAL,
      .table = RT_TABLE_LOCAL,
      .protocol = RTPROT_KERNEL,
      .scope = RT_SCOPE_HOST};
  (void)fib_add(&local);
  if (loopback || ifa->prefixlen >= 31)
    return;
  struct fib_route broadcast = local;
  broadcast.destination = ifa->broadcast;
  broadcast.type = RTN_BROADCAST;
  broadcast.scope = RT_SCOPE_LINK;
  (void)fib_add(&broadcast);
  struct fib_route network = {.destination = ifa->local & ifa->mask,
                              .prefixlen = ifa->prefixlen,
                              .prefsrc = ifa->local,
                              .device = device,
                              .type = RTN_UNICAST,
                              .table = RT_TABLE_MAIN,
                              .protocol = RTPROT_KERNEL,
                              .scope = RT_SCOPE_LINK};
  (void)fib_add(&network);
}

static void remove_routes(struct net_device *device, const struct in_ifaddr *ifa) {
  bool loopback = netif_is_loopback(device);
  struct fib_route local = {
      .destination = loopback ? (ifa->local & ifa->mask) : ifa->local,
      .prefixlen = loopback ? ifa->prefixlen : 32,
      .device = device,
      .table = RT_TABLE_LOCAL};
  (void)fib_del(&local);
  if (loopback || ifa->prefixlen >= 31)
    return;
  struct fib_route broadcast = {.destination = ifa->broadcast,
                                .prefixlen = 32,
                                .device = device,
                                .table = RT_TABLE_LOCAL};
  (void)fib_del(&broadcast);
  struct fib_route network = {.destination = ifa->local & ifa->mask,
                              .prefixlen = ifa->prefixlen,
                              .device = device,
                              .table = RT_TABLE_MAIN,
                              .protocol = RTPROT_KERNEL};
  (void)fib_del(&network);
}

int32_t inet_addr_add(struct net_device *device, uint32_t address,
                      uint8_t prefixlen, uint8_t flags) {
  if (!device || !address || prefixlen > 32 || ipv4_is_multicast(address) ||
      address == INADDR_BROADCAST)
    return -KERR_INVAL;
  struct in_device *in = in_dev_get(device);
  struct in_ifaddr *ifa = kzalloc(sizeof(*ifa));
  if (!in || !ifa) {
    kfree(ifa);
    return -KERR_NOMEM;
  }
  ifa->local = address;
  ifa->prefixlen = prefixlen;
  ifa->mask = inet_prefix_mask(prefixlen);
  ifa->broadcast = prefixlen >= 31 ? 0 : (address | ~ifa->mask);
  ifa->flags = flags;
  ifa->created_ms = timer_ticks();
  uint64_t irq = spin_lock_irqsave(&devinet_lock);
  for (struct in_ifaddr *e = in->addresses; e; e = e->next)
    if (e->local == address) {
      spin_unlock_irqrestore(&devinet_lock, irq);
      kfree(ifa);
      return -KERR_EXIST;
    }
  struct in_ifaddr **tail = &in->addresses;
  while (*tail)
    tail = &(*tail)->next;
  __atomic_store_n(tail, ifa, __ATOMIC_RELEASE);
  spin_unlock_irqrestore(&devinet_lock, irq);
  add_routes(device, ifa);
  net_dbg("devinet: %s add " NET_IPV4_FMT "/%u", device->name,
          NET_IPV4_ARGS(address), prefixlen);
  if (!netif_is_loopback(device))
    arp_announce(device, address);
  return 0;
}

int32_t inet_addr_del(struct net_device *device, uint32_t address) {
  struct in_device *in = device ? device->ip_ptr : 0;
  if (!in)
    return -KERR_NODEV;
  struct in_ifaddr *victim = 0;
  uint64_t irq = spin_lock_irqsave(&devinet_lock);
  for (struct in_ifaddr **link = &in->addresses; *link; link = &(*link)->next)
    if ((*link)->local == address) {
      victim = *link;
      *link = victim->next;
      break;
    }
  bool empty = in->addresses == 0;
  spin_unlock_irqrestore(&devinet_lock, irq);
  if (!victim)
    return -KERR_NOENT;
  remove_routes(device, victim);
  kfree(victim);
  if (empty) {
    fib_flush_device(device);
    neigh_flush_device(&arp_tbl, device);
    in->gateway = 0;
  }
  return 0;
}

void inet_addr_flush(struct net_device *device) {
  struct in_device *in = device ? device->ip_ptr : 0;
  if (!in)
    return;
  uint64_t irq = spin_lock_irqsave(&devinet_lock);
  struct in_ifaddr *list = in->addresses;
  in->addresses = 0;
  spin_unlock_irqrestore(&devinet_lock, irq);
  while (list) {
    struct in_ifaddr *next = list->next;
    kfree(list);
    list = next;
  }
  fib_flush_device(device);
  neigh_flush_device(&arp_tbl, device);
  in->gateway = 0;
}

bool inet_dev_has_address(struct net_device *device) {
  struct in_device *in = device ? __atomic_load_n(&device->ip_ptr, __ATOMIC_ACQUIRE) : 0;
  return in && __atomic_load_n(&in->addresses, __ATOMIC_ACQUIRE) != 0;
}

uint32_t inet_select_addr(struct net_device *device, uint32_t destination) {
  uint32_t chosen = 0;
  uint64_t irq = spin_lock_irqsave(&devinet_lock);
  struct in_device *in = device ? device->ip_ptr : 0;
  for (struct in_ifaddr *ifa = in ? in->addresses : 0; ifa; ifa = ifa->next) {
    if (!chosen)
      chosen = ifa->local;
    if (destination && ((destination ^ ifa->local) & ifa->mask) == 0) {
      chosen = ifa->local;
      break;
    }
  }
  if (!chosen && !(device && netif_is_loopback(device))) {
    for (struct net_device *d = net_device_first(); d && !chosen; d = net_device_next(d)) {
      if (netif_is_loopback(d) || !d->ip_ptr)
        continue;
      if (d->ip_ptr->addresses)
        chosen = d->ip_ptr->addresses->local;
    }
  }
  spin_unlock_irqrestore(&devinet_lock, irq);
  return chosen;
}

bool inet_addr_on_device(struct net_device *device, uint32_t address) {
  bool found = false;
  uint64_t irq = spin_lock_irqsave(&devinet_lock);
  struct in_device *in = device ? device->ip_ptr : 0;
  for (struct in_ifaddr *ifa = in ? in->addresses : 0; ifa && !found; ifa = ifa->next)
    found = ifa->local == address;
  spin_unlock_irqrestore(&devinet_lock, irq);
  return found;
}

struct net_device *inet_dev_for_local(uint32_t address) {
  struct net_device *found = 0;
  uint64_t irq = spin_lock_irqsave(&devinet_lock);
  for (struct net_device *d = net_device_first(); d && !found; d = net_device_next(d))
    for (struct in_ifaddr *ifa = d->ip_ptr ? d->ip_ptr->addresses : 0; ifa;
         ifa = ifa->next)
      if (ifa->local == address) {
        found = d;
        break;
      }
  spin_unlock_irqrestore(&devinet_lock, irq);
  return found;
}

static enum inet_address_type classify_locked(struct net_device *only,
                                              uint32_t address) {
  if (ipv4_is_lbcast(address))
    return RTN_BROADCAST;
  if (ipv4_is_multicast(address))
    return RTN_MULTICAST;
  for (struct net_device *d = net_device_first(); d; d = net_device_next(d))
    for (struct in_ifaddr *ifa = d->ip_ptr ? d->ip_ptr->addresses : 0; ifa;
         ifa = ifa->next) {
      if (ifa->local == address)
        return RTN_LOCAL;
      if (netif_is_loopback(d) && ((address ^ ifa->local) & ifa->mask) == 0)
        return RTN_LOCAL;
      if ((!only || only == d) && ifa->broadcast && ifa->broadcast == address)
        return RTN_BROADCAST;
    }
  return RTN_UNICAST;
}

enum inet_address_type inet_addr_type(uint32_t address) {
  uint64_t irq = spin_lock_irqsave(&devinet_lock);
  enum inet_address_type type = classify_locked(0, address);
  spin_unlock_irqrestore(&devinet_lock, irq);
  return type;
}

enum inet_address_type inet_dev_addr_type(struct net_device *device,
                                          uint32_t address) {
  uint64_t irq = spin_lock_irqsave(&devinet_lock);
  enum inet_address_type type = classify_locked(device, address);
  spin_unlock_irqrestore(&devinet_lock, irq);
  return type;
}

bool ipv4_configure(struct net_device *device, uint32_t address,
                    uint32_t netmask, uint32_t gateway) {
  if (!device || !device->registered || !address || !netmask)
    return false;
  struct ipv4_interface_config current;
  bool same = ipv4_get_config(device, &current) && current.address == address &&
              current.netmask == netmask && !current.device->ip_ptr->addresses->next;
  if (same && current.gateway == gateway)
    return true;
  if (same) {
    struct fib_route old = {.prefixlen = 0, .device = device, .table = RT_TABLE_MAIN,
                            .gateway = current.gateway};
    if (current.gateway)
      (void)fib_del(&old);
  } else {
    inet_addr_flush(device);
    if (inet_addr_add(device, address, inet_mask_prefix(netmask), IFA_F_DYNAMIC))
      return false;
  }
  struct in_device *in = in_dev_get(device);
  if (in)
    in->gateway = gateway;
  if (gateway && !netif_is_loopback(device)) {
    struct fib_route route = {.destination = 0,
                              .prefixlen = 0,
                              .gateway = gateway,
                              .prefsrc = address,
                              .metric = (uint32_t)device->ifindex,
                              .device = device,
                              .type = RTN_UNICAST,
                              .table = RT_TABLE_MAIN,
                              .protocol = RTPROT_DHCP,
                              .scope = RT_SCOPE_UNIVERSE};
    (void)fib_add(&route);
  }
  return true;
}

bool ipv4_unconfigure(struct net_device *device) {
  if (!device || !device->ip_ptr)
    return false;
  inet_addr_flush(device);
  device->ip_ptr->dns = 0;
  return true;
}

bool ipv4_get_config(struct net_device *device,
                     struct ipv4_interface_config *config) {
  if (!device || !config)
    return false;
  bool found = false;
  uint64_t irq = spin_lock_irqsave(&devinet_lock);
  struct in_device *in = device->ip_ptr;
  struct in_ifaddr *ifa = in ? in->addresses : 0;
  if (ifa) {
    config->device = device;
    config->address = ifa->local;
    config->netmask = ifa->mask;
    config->gateway = in->gateway;
    config->configured = true;
    found = true;
  }
  spin_unlock_irqrestore(&devinet_lock, irq);
  return found;
}

bool inet_set_dns(struct net_device *device, uint32_t server) {
  struct in_device *in = in_dev_get(device);
  if (!in || !server)
    return false;
  __atomic_store_n(&in->dns, server, __ATOMIC_RELEASE);
  return true;
}

uint32_t inet_get_dns(struct net_device *device) {
  struct in_device *in = device ? __atomic_load_n(&device->ip_ptr, __ATOMIC_ACQUIRE) : 0;
  return in ? __atomic_load_n(&in->dns, __ATOMIC_ACQUIRE) : 0;
}

void devinet_init(void) {}
