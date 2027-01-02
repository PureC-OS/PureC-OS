// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 */
#pragma once
#include <net/netdevice.h>
#include <stdbool.h>

bool dhcp_start(struct net_device *device);
bool dhcp_stop(struct net_device *device);
bool dhcp_is_bound(struct net_device *device);
