// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 *
 * Батарея, температура, вентиляторы.
 */
#pragma once
#include <stdint.h>

struct battery_info {
  uint32_t present;
  uint32_t percent;
  uint32_t charging;
  uint32_t remaining_minutes;
  uint32_t voltage_mv;
  uint32_t current_ma;
  char name[32];
  char status_text[32];
};

struct thermal_info {
  uint32_t available;
  uint32_t thermal_zone_count;
  uint32_t fan_count;
  int32_t temperature_deci_c;
  uint32_t fan_rpm;
  char thermal_zone[32];
  char fan[32];
};

#define BATTERY_PERCENT_UNKNOWN 0xFFFFFFFFu
#define BATTERY_VALUE_UNKNOWN_U32 0u
