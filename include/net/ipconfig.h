// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 */
#pragma once
#include <lib/kconfig.h>
#include <net/netdevice.h>
#include <stdbool.h>

#if IS_ENABLED(CONFIG_IP_PNP_DHCP)
void ipconfig_init(void);
void ipconfig_start_all(void);
bool dhcp_start(struct net_device *device);
bool dhcp_stop(struct net_device *device);
bool dhcp_is_bound(struct net_device *device);
#else
static inline void ipconfig_init(void) {}
static inline void ipconfig_start_all(void) {}
static inline bool dhcp_start(struct net_device *device) {
  (void)device;
  return false;
}
static inline bool dhcp_stop(struct net_device *device) {
  (void)device;
  return false;
}
static inline bool dhcp_is_bound(struct net_device *device) {
  (void)device;
  return false;
}
#endif
