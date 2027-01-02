// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 */
#include <drivers/interrupts/timer.h>
#include <kernel/sync/spinlock.h>
#include <lib/string.h>
#include <mm/kmalloc.h>
#include <net/debug.h>
#include <net/inet.h>
#include <net/ip.h>
#include <net/net.h>
#include <net/proc.h>
#include <net/route.h>
#include <uapi/kernel/errno.h>

#define PMTU_EXPIRE_MS (10ULL * 60ULL * 1000ULL)
#define PMTU_CACHE_SOFT 1024U

struct pmtu_entry {
  struct pmtu_entry *next;
  uint32_t destination;
  uint32_t mtu;
  uint64_t expires_ms;
};

static spinlock_t fib_lock = SPINLOCK_INIT;
static struct fib_route *routes;
static uint32_t route_count;
static struct pmtu_entry *pmtu_list;
static uint32_t pmtu_count;

static bool same_route(const struct fib_route *a, const struct fib_route *b) {
  return a->table == b->table && a->destination == b->destination &&
         a->prefixlen == b->prefixlen && a->metric == b->metric &&
         a->device == b->device && a->gateway == b->gateway;
}

int32_t fib_add(const struct fib_route *route) {
  if (!route || route->prefixlen > 32 || !route->device)
    return -KERR_INVAL;
  struct fib_route *fresh = kmalloc(sizeof(*fresh));
  if (!fresh)
    return -KERR_NOMEM;
  *fresh = *route;
  fresh->destination &= inet_prefix_mask(route->prefixlen);
  if (!fresh->table)
    fresh->table = RT_TABLE_MAIN;
  if (!fresh->type)
    fresh->type = RTN_UNICAST;
  uint64_t irq = spin_lock_irqsave(&fib_lock);
  for (struct fib_route *r = routes; r; r = r->next)
    if (same_route(r, fresh)) {
      spin_unlock_irqrestore(&fib_lock, irq);
      kfree(fresh);
      return -KERR_EXIST;
    }
  struct fib_route **link = &routes;
  while (*link && ((*link)->prefixlen > fresh->prefixlen ||
                   ((*link)->prefixlen == fresh->prefixlen &&
                    (*link)->metric <= fresh->metric)))
    link = &(*link)->next;
  fresh->next = *link;
  *link = fresh;
  route_count++;
  spin_unlock_irqrestore(&fib_lock, irq);
  net_dbg("route: add " NET_IPV4_FMT "/%u via " NET_IPV4_FMT " dev %s table %u",
          NET_IPV4_ARGS(fresh->destination), fresh->prefixlen,
          NET_IPV4_ARGS(fresh->gateway), fresh->device->name, fresh->table);
  return 0;
}

static bool matches_template(const struct fib_route *r, const struct fib_route *t) {
  if (r->destination != (t->destination & inet_prefix_mask(t->prefixlen)) ||
      r->prefixlen != t->prefixlen)
    return false;
  if (t->table && r->table != t->table)
    return false;
  if (t->device && r->device != t->device)
    return false;
  if (t->gateway && r->gateway != t->gateway)
    return false;
  if (t->protocol && r->protocol != t->protocol)
    return false;
  if (t->metric && r->metric != t->metric)
    return false;
  return true;
}

int32_t fib_del(const struct fib_route *route) {
  struct fib_route *victim = 0;
  uint64_t irq = spin_lock_irqsave(&fib_lock);
  for (struct fib_route **link = &routes; *link; link = &(*link)->next)
    if (matches_template(*link, route)) {
      victim = *link;
      *link = victim->next;
      route_count--;
      break;
    }
  spin_unlock_irqrestore(&fib_lock, irq);
  if (!victim)
    return -KERR_NOENT;
  kfree(victim);
  return 0;
}

void fib_flush_device(struct net_device *device) {
  struct fib_route *dead = 0;
  uint64_t irq = spin_lock_irqsave(&fib_lock);
  struct fib_route **link = &routes;
  while (*link) {
    struct fib_route *r = *link;
    if (r->device != device) {
      link = &r->next;
      continue;
    }
    *link = r->next;
    route_count--;
    r->next = dead;
    dead = r;
  }
  spin_unlock_irqrestore(&fib_lock, irq);
  while (dead) {
    struct fib_route *next = dead->next;
    kfree(dead);
    dead = next;
  }
}

static struct net_device *loopback_device(void) {
  for (struct net_device *d = net_device_first(); d; d = net_device_next(d))
    if (netif_is_loopback(d))
      return d;
  return 0;
}

static bool route_usable(const struct fib_route *r, uint32_t destination,
                         int32_t oif) {
  if (((destination ^ r->destination) & inet_prefix_mask(r->prefixlen)) != 0)
    return false;
  if (oif && r->device->ifindex != oif)
    return false;
  return netif_running(r->device);
}

static const struct fib_route *lookup_locked(uint8_t table, uint32_t destination,
                                             int32_t oif) {
  for (const struct fib_route *r = routes; r; r = r->next)
    if (r->table == table && route_usable(r, destination, oif))
      return r;
  return 0;
}

uint32_t ipv4_pmtu(uint32_t destination, struct net_device *device) {
  uint32_t mtu = device ? device->mtu : 0;
  uint64_t now = timer_ticks();
  uint64_t irq = spin_lock_irqsave(&fib_lock);
  for (struct pmtu_entry *p = pmtu_list; p; p = p->next)
    if (p->destination == destination && p->expires_ms > now && p->mtu < mtu)
      mtu = p->mtu;
  spin_unlock_irqrestore(&fib_lock, irq);
  return mtu;
}

void ipv4_update_pmtu(uint32_t destination, uint32_t mtu) {
  if (mtu < IP_MIN_MTU)
    mtu = IP_MIN_MTU;
  struct pmtu_entry *fresh = kmalloc(sizeof(*fresh));
  struct pmtu_entry *evicted = 0;
  uint64_t now = timer_ticks();
  uint64_t irq = spin_lock_irqsave(&fib_lock);
  for (struct pmtu_entry *p = pmtu_list; p; p = p->next)
    if (p->destination == destination) {
      if (mtu < p->mtu || p->expires_ms <= now)
        p->mtu = mtu;
      p->expires_ms = now + PMTU_EXPIRE_MS;
      spin_unlock_irqrestore(&fib_lock, irq);
      kfree(fresh);
      return;
    }
  if (fresh) {
    fresh->destination = destination;
    fresh->mtu = mtu;
    fresh->expires_ms = now + PMTU_EXPIRE_MS;
    fresh->next = pmtu_list;
    pmtu_list = fresh;
    pmtu_count++;
    if (pmtu_count > PMTU_CACHE_SOFT) {
      struct pmtu_entry **link = &pmtu_list;
      struct pmtu_entry **oldest = link;
      while (*link) {
        if ((*link)->expires_ms < (*oldest)->expires_ms)
          oldest = link;
        link = &(*link)->next;
      }
      evicted = *oldest;
      *oldest = evicted->next;
      pmtu_count--;
    }
  }
  spin_unlock_irqrestore(&fib_lock, irq);
  kfree(evicted);
  net_dbg("route: pmtu " NET_IPV4_FMT " = %u", NET_IPV4_ARGS(destination), mtu);
}

static void pmtu_expire(uint64_t now) {
  struct pmtu_entry *dead = 0;
  uint64_t irq = spin_lock_irqsave(&fib_lock);
  struct pmtu_entry **link = &pmtu_list;
  while (*link) {
    struct pmtu_entry *p = *link;
    if (p->expires_ms > now) {
      link = &p->next;
      continue;
    }
    *link = p->next;
    pmtu_count--;
    p->next = dead;
    dead = p;
  }
  spin_unlock_irqrestore(&fib_lock, irq);
  while (dead) {
    struct pmtu_entry *next = dead->next;
    kfree(dead);
    dead = next;
  }
}

static int32_t fill_local(uint32_t destination, uint32_t source,
                          struct rtable *result) {
  struct net_device *lo = loopback_device();
  if (!lo)
    return -KERR_NETUNREACH;
  result->device = lo;
  result->destination = destination;
  result->gateway = 0;
  result->source = source ? source : destination;
  result->mtu = lo->mtu;
  result->type = RTN_LOCAL;
  return 0;
}

int32_t ip_route_output(uint32_t destination, uint32_t source, int32_t oif,
                        struct rtable *result) {
  memset(result, 0, sizeof(*result));
  if (!destination)
    destination = source ? source : INADDR_LOOPBACK;
  if (source && !ipv4_is_loopback(source) && inet_addr_type(source) != RTN_LOCAL)
    return -KERR_ADDRNOTAVAIL;
  struct net_device *forced = oif ? dev_get_by_index(oif) : 0;
  if (oif && !forced)
    return -KERR_NODEV;
  if (ipv4_is_lbcast(destination) || ipv4_is_multicast(destination)) {
    struct net_device *device = forced;
    if (!device && source)
      device = inet_dev_for_local(source);
    if (!device) {
      uint64_t irq = spin_lock_irqsave(&fib_lock);
      const struct fib_route *r = lookup_locked(RT_TABLE_MAIN, destination, 0);
      if (!r)
        r = lookup_locked(RT_TABLE_MAIN, 0, 0);
      device = r ? r->device : 0;
      spin_unlock_irqrestore(&fib_lock, irq);
    }
    if (!device)
      device = net_device_default();
    if (!device)
      return -KERR_NETUNREACH;
    result->device = device;
    result->destination = destination;
    result->source = source ? source : inet_select_addr(device, 0);
    result->mtu = device->mtu;
    result->type = ipv4_is_lbcast(destination) ? RTN_BROADCAST : RTN_MULTICAST;
    return 0;
  }
  if (!forced || netif_is_loopback(forced)) {
    enum inet_address_type type = inet_addr_type(destination);
    if (type == RTN_LOCAL || ipv4_is_loopback(destination))
      return fill_local(destination, source, result);
  }
  if (source && ipv4_is_loopback(source))
    return -KERR_INVAL;
  uint64_t irq = spin_lock_irqsave(&fib_lock);
  const struct fib_route *r = lookup_locked(RT_TABLE_MAIN, destination, oif);
  struct fib_route chosen;
  bool found = r != 0;
  if (found)
    chosen = *r;
  spin_unlock_irqrestore(&fib_lock, irq);
  if (!found) {
    if (!forced)
      return -KERR_NETUNREACH;
    memset(&chosen, 0, sizeof(chosen));
    chosen.device = forced;
    chosen.type = RTN_UNICAST;
  }
  if (chosen.type == RTN_UNREACHABLE)
    return -KERR_HOSTUNREACH;
  result->device = chosen.device;
  result->destination = destination;
  result->gateway = chosen.gateway;
  result->source = source ? source
                   : chosen.prefsrc
                       ? chosen.prefsrc
                       : inet_select_addr(chosen.device,
                                          chosen.gateway ? chosen.gateway : destination);
  result->type = inet_dev_addr_type(chosen.device, destination) == RTN_BROADCAST
                     ? RTN_BROADCAST
                     : RTN_UNICAST;
  result->mtu = ipv4_pmtu(destination, chosen.device);
  return 0;
}

enum inet_address_type ip_route_input_type(uint32_t destination,
                                           struct net_device *device) {
  enum inet_address_type type = inet_dev_addr_type(device, destination);
  if (type != RTN_UNICAST)
    return type;
  if (!inet_dev_has_address(device) && !netif_is_loopback(device))
    return RTN_LOCAL;
  return RTN_UNICAST;
}

uint32_t ip_route_nexthop(const struct rtable *route) {
  return route->gateway ? route->gateway : route->destination;
}

uint32_t fib_snapshot(struct fib_route **out) {
  *out = 0;
  uint32_t capacity = __atomic_load_n(&route_count, __ATOMIC_RELAXED) + 8U;
  struct fib_route *list = kmalloc(capacity * sizeof(*list));
  if (!list)
    return 0;
  uint32_t total = 0;
  uint64_t irq = spin_lock_irqsave(&fib_lock);
  for (struct fib_route *r = routes; r && total < capacity; r = r->next)
    list[total++] = *r;
  spin_unlock_irqrestore(&fib_lock, irq);
  *out = list;
  return total;
}

static void show_route(struct seq_out *out) {
  struct fib_route *list;
  uint32_t total = fib_snapshot(&list);
  seq_printf(out, "Iface\tDestination\tGateway \tFlags\tRefCnt\tUse\tMetric\tMask\t\tMTU\tWindow\tIRTT\n");
  for (uint32_t i = 0; i < total; i++) {
    const struct fib_route *r = &list[i];
    if (r->table != RT_TABLE_MAIN)
      continue;
    uint32_t flags = 0x1U | (r->gateway ? 0x2U : 0U) | (r->prefixlen == 32 ? 0x4U : 0U);
    seq_printf(out, "%s\t%08X\t%08X\t%04X\t0\t0\t%u\t%08X\t0\t0\t0\n",
               r->device->name, inet_htonl(r->destination), inet_htonl(r->gateway),
               flags, r->metric, inet_htonl(inet_prefix_mask(r->prefixlen)));
  }
  kfree(list);
}

static void show_fib(struct seq_out *out) {
  static const char *types[] = {"unspec", "unicast", "local", "broadcast", "anycast",
                                "multicast", "blackhole", "unreachable"};
  struct fib_route *list;
  uint32_t total = fib_snapshot(&list);
  for (uint32_t i = 0; i < total; i++) {
    const struct fib_route *r = &list[i];
    seq_printf(out, "%s %s " NET_IPV4_FMT "/%u", r->table == RT_TABLE_LOCAL ? "local" : "main",
               r->type < 8 ? types[r->type] : "?", NET_IPV4_ARGS(r->destination),
               r->prefixlen);
    if (r->gateway)
      seq_printf(out, " via " NET_IPV4_FMT, NET_IPV4_ARGS(r->gateway));
    seq_printf(out, " dev %s", r->device->name);
    if (r->prefsrc)
      seq_printf(out, " src " NET_IPV4_FMT, NET_IPV4_ARGS(r->prefsrc));
    seq_printf(out, " metric %u proto %u scope %u\n", r->metric, r->protocol, r->scope);
  }
  kfree(list);
}

static struct proc_net_entry route_entry = {.name = "route", .show = show_route};
static struct proc_net_entry fib_entry = {.name = "fib_trie", .show = show_fib};
static struct net_periodic pmtu_periodic = {.name = "pmtu", .run = pmtu_expire,
                                            .period_ms = 10000};

void ip_route_init(void) {
  proc_net_register(&route_entry);
  proc_net_register(&fib_entry);
  net_register_periodic(&pmtu_periodic);
}
