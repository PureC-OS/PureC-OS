// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 */
#include <kernel/klog.h>
#include <lib/string.h>
#include <net/ethernet.h>
#include <net/inet.h>
#include <net/inetdevice.h>
#include <net/loopback.h>
#include <net/netdevice.h>

#define LOOPBACK_MTU 65535U

static struct net_device loopback;

static bool loopback_transmit(void *context, struct net_buffer *buffer) {
  (void)context;
  (void)net_device_receive(&loopback, buffer);
  return true;
}

static void loopback_poll(void *context, uint32_t budget) {
  (void)context;
  (void)budget;
}

static bool loopback_link_up(void *context) {
  (void)context;
  return true;
}

static const struct net_device_ops loopback_ops = {
    .transmit = loopback_transmit,
    .poll = loopback_poll,
    .link_up = loopback_link_up,
};

bool loopback_init(void) {
  memset(&loopback, 0, sizeof(loopback));
  strncpy(loopback.name, "lo", sizeof(loopback.name) - 1);
  loopback.mac[0] = 0x02;
  loopback.mac[5] = 0x01;
  loopback.ops = &loopback_ops;
  ether_setup(&loopback);
  loopback.type = ARPHRD_LOOPBACK;
  loopback.flags = IFF_LOOPBACK | IFF_NOARP;
  loopback.cached_link_up = true;
  if (!net_device_register(&loopback)) {
    klog(KLOG_WARN, "net: cannot register loopback device");
    return false;
  }
  if (inet_addr_add(&loopback, INADDR_LOOPBACK, 8, IFA_F_PERMANENT)) {
    klog(KLOG_WARN, "net: cannot configure 127.0.0.1 on lo");
    return false;
  }
  klog(KLOG_OK, "net: lo 127.0.0.1/8 up");
  return true;
}
