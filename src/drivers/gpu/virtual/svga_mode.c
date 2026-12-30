// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 *
 * VMware SVGA: разрешение экрана.
 */
#include "svga.h"
#include "svga_internal.h"
#include "svga_reg.h"
#include <arch/x86_64/mmio.h>
#include <kernel/klog.h>

#define MODE_BPP 32u
#define MODE_WIDTH_MIN 640u
#define MODE_HEIGHT_MIN 400u
#define MODE_WIDTH_MAX 7680u
#define MODE_HEIGHT_MAX 4320u
#define GEOMETRY_MIN 64u
#define FB_MAP_MIN (16ULL << 20)

void svga_mode_program(uint32_t width, uint32_t height,
                       struct svga_geometry *out) {
  svga_reg_write(SVGA_REG_ENABLE, 0);
  svga_reg_write(SVGA_REG_WIDTH, width);
  svga_reg_write(SVGA_REG_HEIGHT, height);
  svga_reg_write(SVGA_REG_BPP, MODE_BPP);
  svga_reg_write(SVGA_REG_ENABLE, 1);
  if (!out)
    return;
  out->width = svga_reg_read(SVGA_REG_WIDTH);
  out->height = svga_reg_read(SVGA_REG_HEIGHT);
  out->bpp = svga_reg_read(SVGA_REG_BPP);
  out->bytes_per_line = svga_reg_read(SVGA_REG_BYTES_PER_LINE);
  out->fb_offset = svga_reg_read(SVGA_REG_FB_OFFSET);
}

bool svga_geometry_ok(const struct svga_geometry *geometry) {
  return geometry->width >= GEOMETRY_MIN && geometry->width <= MODE_WIDTH_MAX &&
         geometry->height >= GEOMETRY_MIN &&
         geometry->height <= MODE_HEIGHT_MAX && geometry->bpp == MODE_BPP &&
         geometry->bytes_per_line >= geometry->width * 4u;
}

/* Выйти из 3D-вывода обратно в обычный кадровый буфер. Карта переключается от
 * самой записи размеров, выключать её для этого не надо. */
bool svga_legacy_restore(uint32_t width, uint32_t height) {
  if (!svga_card.fb)
    return false;
  svga_reg_write(SVGA_REG_WIDTH, width);
  svga_reg_write(SVGA_REG_HEIGHT, height);
  svga_reg_write(SVGA_REG_BPP, MODE_BPP);
  svga_reg_write(SVGA_REG_ENABLE, 1);
  svga_reg_write(SVGA_REG_CONFIG_DONE, 1);
  return svga_reg_read(SVGA_REG_WIDTH) == width &&
         svga_reg_read(SVGA_REG_HEIGHT) == height;
}

static uint64_t vram_size(void) {
  uint64_t vram = svga_reg_read(SVGA_REG_VRAM_SIZE);
  return vram ? vram : svga_card.fb_size;
}

bool svga_mode_fits(uint32_t width, uint32_t height) {
  if (!svga_card.ready)
    return false;
  uint32_t max_width = svga_reg_read(SVGA_REG_MAX_WIDTH);
  uint32_t max_height = svga_reg_read(SVGA_REG_MAX_HEIGHT);
  return (!max_width || width <= max_width) &&
         (!max_height || height <= max_height) &&
         (uint64_t)width * height * 4 <= vram_size();
}

static volatile void *map_framebuffer(const struct svga_geometry *geometry,
                                      uint64_t vram) {
  uint64_t need =
      (uint64_t)geometry->height * geometry->bytes_per_line + geometry->fb_offset;
  if (need > vram)
    return 0;
  uint64_t least = vram < FB_MAP_MIN ? vram : FB_MAP_MIN;
  return mmio_map(svga_card.fb_phys, need < least ? least : need);
}

bool svga_set_mode(uint32_t width, uint32_t height, uint32_t *actual_width,
                   uint32_t *actual_height) {
  struct svga_card *card = &svga_card;
  *actual_width = 0;
  *actual_height = 0;
  if (!card->ready || width < MODE_WIDTH_MIN || width > MODE_WIDTH_MAX ||
      height < MODE_HEIGHT_MIN || height > MODE_HEIGHT_MAX)
    return false;
  uint32_t max_width = svga_reg_read(SVGA_REG_MAX_WIDTH);
  uint32_t max_height = svga_reg_read(SVGA_REG_MAX_HEIGHT);
  if (max_width && width > max_width)
    width = max_width;
  if (max_height && height > max_height)
    height = max_height;
  uint64_t vram = vram_size();
  if ((uint64_t)width * height * 4 > vram)
    return false;

  /* Пока режим меняется, в FIFO никто писать не должен. */
  card->ready = false;
  struct svga_geometry now;
  svga_reg_write(SVGA_REG_CONFIG_DONE, 0);
  svga_mode_program(width, height, &now);
  volatile void *fb = svga_geometry_ok(&now) ? map_framebuffer(&now, vram) : 0;
  if (!fb) {
    klogf(KLOG_WARN,
          "svga: mode %ux%u rejected (card %ux%ux%u bpl=%u), restoring %ux%u",
          width, height, now.width, now.height, now.bpp, now.bytes_per_line,
          card->width, card->height);
    svga_mode_program(card->width, card->height, 0);
    (void)svga_fifo_reset(&card->fifo);
    card->ready = true;
    return false;
  }
  card->fb = (volatile uint32_t *)((uintptr_t)fb + now.fb_offset);
  card->width = now.width;
  card->height = now.height;
  card->pitch_pixels = now.bytes_per_line / 4;
  bool fifo_ok = svga_fifo_reset(&card->fifo);
  card->ready = true;
  if (!fifo_ok)
    return false;
  *actual_width = now.width;
  *actual_height = now.height;
  svga_status_ok();
  klogf(KLOG_OK, "svga: mode %ux%u pitch=%u fboff=0x%x", now.width, now.height,
        card->pitch_pixels, now.fb_offset);
  return true;
}
