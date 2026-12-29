// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 *
 * Фреймбуфер, масштаб, блит, консоль.
 */
#pragma once
#include <stdint.h>

struct fb_map_info {
  uint64_t address;
  uint64_t bytes;
  uint32_t width;
  uint32_t height;
  uint32_t pitch_bytes;
  uint32_t bpp;
  uint32_t generation;
  uint32_t reserved;
};

struct framebuffer_info {
  uint32_t width;
  uint32_t height;
  uint32_t pitch;
  uint64_t size_bytes;
  uint8_t bpp;
  uint8_t available;
  char protocol_name[16];
};

struct display_scale_info {
  uint32_t physical_width;
  uint32_t physical_height;
  uint32_t scale_percent;
  uint32_t reserved;
};

struct framebuffer_scroll_request {
  uint32_t x;
  uint32_t y;
  uint32_t w;
  uint32_t h;
  uint32_t amount;
  uint32_t fill_color;
};

struct framebuffer_console_request {
  uint32_t x;
  uint32_t y;
  uint32_t width;
  uint32_t height;
  uint32_t foreground;
  uint32_t background;
};

#define FB_BLIT_KEEP_ALPHA 1u

struct fb_blit_request {
  uint64_t pixels;
  uint32_t stride;
  uint32_t width;
  uint32_t height;
  int32_t x;
  int32_t y;
  uint32_t flags;
};
