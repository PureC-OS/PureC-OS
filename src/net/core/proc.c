// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 */
#include <net/debug.h>
#include <net/netdevice.h>
#include <net/proc.h>

bool net_debug_enabled;

static struct proc_dir net_dir = {.name = "net"};

void proc_net_register(struct proc_dir_entry *entry) {
  proc_dir_add(&net_dir, entry);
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

static struct proc_dir_entry dev_entry = {.name = "dev", .show = show_dev};
static struct proc_dir_entry debug_entry = {
    .name = "debug", .show = show_debug, .write = write_debug};

void net_proc_init(void) {
  proc_net_register(&dev_entry);
  proc_net_register(&debug_entry);
}
