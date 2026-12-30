// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 *
 * Экран для DRM поверх того, что уже завёл video.c: VMware SVGA или обычный
 * фреймбуфер от загрузчика. Сменить разрешение умеет только SVGA.
 */
#include <drivers/display/display_owner.h>
#include <drivers/display/gop/include/gop.h>
#include <drivers/gpu/virtual/svga.h>
#include <drivers/display/video.h>
#include <drivers/drm.h>
#include <kernel/init.h>
#include <lib/string.h>

static const struct drm_size common[] = {
    {640, 480},   {800, 600},   {1024, 768},  {1280, 720},  {1280, 800},
    {1280, 1024}, {1366, 768},  {1440, 900},  {1600, 900},  {1680, 1050},
    {1920, 1080}, {1920, 1200}, {2560, 1440}, {2560, 1600}, {3440, 1440},
    {3840, 2160}};

static struct drm_size current(void) {
  return (struct drm_size){gop_get_physical_width(), gop_get_physical_height()};
}

static bool mode(uint32_t index, struct drm_size *out) {
  for (uint32_t i = 0; i < sizeof(common) / sizeof(common[0]); i++) {
    if (!svga_mode_fits(common[i].width, common[i].height) || index--)
      continue;
    *out = common[i];
    return true;
  }
  return false;
}

static bool set_mode(struct drm_size size) {
  return video_set_mode(size.width, size.height) == 0;
}

static void write(uint32_t x, uint32_t y, const uint32_t *pixels,
                  uint32_t count) {
  uint32_t *front = gop_get_address();
  memcpy(front + (uint64_t)y * gop_get_pitch() + x, pixels,
         (uint64_t)count * sizeof(*pixels));
}

static void flush(const struct drm_rect *area) {
  gop_user_damage(area->x, area->y, area->width, area->height);
}

static const struct drm_driver screen = {
    .name = "purec",
    .description = "PureC OS screen",
    .current = current,
    .mode = mode,
    .set_mode = set_mode,
    .acquire = display_owner_claim,
    .release = display_owner_release,
    .write = write,
    .flush = flush,
};

static void screen_register(void) {
  if (gop_is_available() && gop_get_address() && gop_get_bpp() == 32)
    (void)drm_register(&screen);
}
driver_initcall(screen_register);
