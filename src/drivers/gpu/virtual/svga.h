// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 *
 * VMware SVGA II: то, что видно снаружи драйвера.
 * Выключили CONFIG_VMSVGA, остались заглушки, и вызывающим #ifdef не нужен.
 */
#pragma once
#include <drivers/display/video.h>
#include <stdbool.h>
#include <stdint.h>

extern const struct video_driver svga_video_driver;

#ifdef CONFIG_VMSVGA
bool svga_is_available(void);
void *svga_fb_virt(void);
uint32_t svga_pitch_pixels(void);
bool svga_mode_fits(uint32_t width, uint32_t height);
/* actual_* это то, что карта включила на самом деле. */
bool svga_set_mode(uint32_t width, uint32_t height, uint32_t *actual_width,
                   uint32_t *actual_height);
bool svga_fill(uint32_t color, uint32_t x, uint32_t y, uint32_t w, uint32_t h);
bool svga_copy(uint32_t sx, uint32_t sy, uint32_t dx, uint32_t dy, uint32_t w,
               uint32_t h);
void svga_sync(void);
#else
static inline bool svga_is_available(void) { return false; }
static inline void *svga_fb_virt(void) { return 0; }
static inline uint32_t svga_pitch_pixels(void) { return 0; }
static inline bool svga_mode_fits(uint32_t width, uint32_t height) { return false; }
static inline bool svga_set_mode(uint32_t width, uint32_t height, uint32_t *actual_width, uint32_t *actual_height) { return false; }
static inline bool svga_fill(uint32_t color, uint32_t x, uint32_t y, uint32_t w, uint32_t h) { return false; }
static inline bool svga_copy(uint32_t sx, uint32_t sy, uint32_t dx, uint32_t dy, uint32_t w, uint32_t h) { return false; }
static inline void svga_sync(void) {}
#endif
