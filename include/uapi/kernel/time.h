// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 *
 * Часы, таймзона и плавная подводка времени для ntpd.
 */
#pragma once
#include <stdint.h>

#define TIME_ZONE_GET 0
#define TIME_ZONE_SET 1

#define CLOCK_ADJ_STEP 0
#define CLOCK_ADJ_SLEW 1
#define CLOCK_ADJ_QUERY 2
#define CLOCK_ADJ_SAVE_RTC 3

struct time_info {
  int64_t unix_seconds;
  uint32_t millis;
  int32_t tz_minutes;
  uint64_t uptime_ms;
  uint32_t source;
  uint32_t reserved;
};
