// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 */
#pragma once
#include <kernel/klog.h>
#include <lib/kconfig.h>
#include <stdbool.h>
#include <stdint.h>

extern bool net_debug_enabled;

#define net_dbg(...)                                                           \
  do {                                                                         \
    if (IS_ENABLED(CONFIG_NET_DEBUG) &&                                        \
        __atomic_load_n(&net_debug_enabled, __ATOMIC_RELAXED))                 \
      klogf(KLOG_DEBUG, __VA_ARGS__);                                          \
  } while (0)

#define NET_IPV4_FMT "%u.%u.%u.%u"
#define NET_IPV4_ARGS(address)                                                 \
  (unsigned)(((address) >> 24) & 255U), (unsigned)(((address) >> 16) & 255U),  \
      (unsigned)(((address) >> 8) & 255U), (unsigned)((address) & 255U)
