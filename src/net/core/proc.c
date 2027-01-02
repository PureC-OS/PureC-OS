// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 */
#include <kernel/sync/spinlock.h>
#include <lib/format.h>
#include <lib/string.h>
#include <net/debug.h>
#include <net/netdevice.h>
#include <net/proc.h>
#include <stdarg.h>

bool net_debug_enabled;

static spinlock_t entries_lock = SPINLOCK_INIT;
static struct proc_net_entry *entries_head;
static struct proc_net_entry *entries_tail;

void seq_printf(struct seq_out *out, const char *format, ...) {
  char line[256];
  va_list args;
  va_start(args, format);
  int32_t written = kvformat(line, sizeof(line), format, args);
  va_end(args);
  if (written <= 0)
    return;
  uint32_t length = (uint32_t)written < sizeof(line) ? (uint32_t)written
                                                     : (uint32_t)sizeof(line) - 1;
  out->write(out->context, line, length);
}

void proc_net_register(struct proc_net_entry *entry) {
  entry->next = 0;
  uint64_t flags = spin_lock_irqsave(&entries_lock);
  if (entries_tail)
    __atomic_store_n(&entries_tail->next, entry, __ATOMIC_RELEASE);
  else
    __atomic_store_n(&entries_head, entry, __ATOMIC_RELEASE);
  entries_tail = entry;
  spin_unlock_irqrestore(&entries_lock, flags);
}

struct proc_net_entry *proc_net_first(void) {
  return __atomic_load_n(&entries_head, __ATOMIC_ACQUIRE);
}

struct proc_net_entry *proc_net_find(const char *name) {
  for (struct proc_net_entry *e = proc_net_first(); e;
       e = __atomic_load_n(&e->next, __ATOMIC_ACQUIRE))
    if (strcmp(e->name, name) == 0)
      return e;
  return 0;
}

static void show_dev(struct seq_out *out) {
  seq_printf(out, "Inter-|   Receive                                    |  Transmit\n");
  seq_printf(out, " face |bytes    packets errs drop nohandler multicast|bytes    packets errs drop requeued\n");
  for (struct net_device *d = net_device_first(); d; d = net_device_next(d)) {
    const struct net_device_stats *s = &d->stats;
    seq_printf(out, "%6s: %llu %llu %llu %llu %llu %llu %llu %llu %llu %llu %llu\n",
               d->name, (unsigned long long)s->rx_bytes,
               (unsigned long long)s->rx_packets, (unsigned long long)s->rx_errors,
               (unsigned long long)s->rx_dropped,
               (unsigned long long)s->rx_nohandler,
               (unsigned long long)s->multicast, (unsigned long long)s->tx_bytes,
               (unsigned long long)s->tx_packets, (unsigned long long)s->tx_errors,
               (unsigned long long)s->tx_dropped,
               (unsigned long long)s->tx_requeued);
  }
}

static void show_debug(struct seq_out *out) {
  seq_printf(out, "%d\n", __atomic_load_n(&net_debug_enabled, __ATOMIC_RELAXED) ? 1 : 0);
}

static int32_t write_debug(const char *data, uint32_t length) {
  if (!length)
    return 0;
  __atomic_store_n(&net_debug_enabled, data[0] == '1', __ATOMIC_RELAXED);
  return (int32_t)length;
}

static struct proc_net_entry dev_entry = {.name = "dev", .show = show_dev};
static struct proc_net_entry debug_entry = {
    .name = "debug", .show = show_debug, .write = write_debug};

void net_proc_init(void) {
  proc_net_register(&dev_entry);
  proc_net_register(&debug_entry);
}
