// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 *
 * Поток событий ввода из /dev/input.
 */
#pragma once
#include <stdint.h>

#define INPUT_RECORD_KEY 1
#define INPUT_RECORD_MOUSE 2

struct input_record {
  uint32_t type;
  uint32_t time_ms;
  int32_t x;
  int32_t y;
  int32_t dx;
  int32_t dy;
  int32_t wheel;
  uint32_t buttons;
  uint16_t scancode;
  uint8_t pressed;
  uint8_t repeat;
  uint8_t mods;
  uint8_t reserved[3];
};
