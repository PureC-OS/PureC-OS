// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 *
 * Выбор видеокарты и связь её с gop.
 * Драйверы лежат в секции .drivers.display, берём первый, который завёлся.
 * Не завёлся никто, остаёмся на кадровом буфере от загрузчика.
 */
#include "video.h"
#include "gop/include/gop.h"
#include "vbe.h"
#include "../mouse/ps2_mouse.h"
#include <drivers/display.h>
#include <kernel/klog.h>
#include <uapi/kernel/errno.h>

#define MODE_WIDTH_MIN 640u
#define MODE_WIDTH_MAX 7680u
#define MODE_HEIGHT_MIN 400u
#define MODE_HEIGHT_MAX 4320u

extern int boot_video_pref_get(void);

extern const struct display_driver *const __display_drivers_start[];
extern const struct display_driver *const __display_drivers_end[];

static const struct display_driver *active;
static uint16_t vbe_probe_id = 0xFFFFu;

static void log_vbe_probe(void) {
  vbe_probe_id = vbe_debug_id();
  bool alive = vbe_probe_id >= 0xB0C0 && vbe_probe_id <= 0xB0C5;
  klogf(alive ? KLOG_INFO : KLOG_WARN, "vbe: dispi probe id=0x%x %s",
        vbe_probe_id, alive ? "VBE_ALIVE" : "VBE_SILENT");
}

static bool show(const struct display_surface *surface) {
  return gop_apply_live(surface->address, surface->width, surface->height,
                        surface->pitch_pixels, surface->bpp);
}

static bool try_driver(const struct display_driver *driver, int pref) {
  if (driver->probe && !driver->probe())
    return false;
  if (gop_is_available()) {
    gop_clear(0x1E1E2E);
    gop_present_forced();
  }
  struct display_surface surface = {0};
  if (!driver->start(pref != VIDEO_PREF_2D, &surface))
    return false;
  /* gop_apply_live уже рисует, поэтому драйвер должен быть на месте до неё. */
  active = driver;
  if (!show(&surface)) {
    active = 0;
    klogf(KLOG_WARN, "video: %s started but the screen switch failed, keep GOP",
          driver->name);
    return false;
  }
  klogf(KLOG_OK, "video: %s active", surface.label ? surface.label : driver->name);
  return true;
}

static void pick_driver(int pref) {
  if (pref == VIDEO_PREF_GOP) {
    klog(KLOG_INFO, "video: GOP forced by cmdline (video=gop)");
    return;
  }
  for (const struct display_driver *const *entry = __display_drivers_start;
       entry < __display_drivers_end; entry++)
    if (try_driver(*entry, pref))
      return;
  if (pref == VIDEO_PREF_GPU)
    klog(KLOG_WARN, "video: GPU requested but no driver started, keep GOP (safe)");
  else
    klog(KLOG_INFO, "video: no GPU driver, GOP fallback");
}

void video_init(void) {
  log_vbe_probe();
  pick_driver(boot_video_pref_get());
  if (gop_is_available() && gop_get_width() && gop_get_height())
    mouse_set_bounds((int32_t)gop_get_width(), (int32_t)gop_get_height());
}

bool video_has_driver(void) { return active != 0; }

void video_update(uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
  if (active && active->update && w && h)
    active->update(x, y, w, h);
}

bool video_mode_fits(uint32_t width, uint32_t height) {
  return active && active->mode_fits && active->mode_fits(width, height);
}

int32_t video_set_mode(uint32_t width, uint32_t height) {
  if (width < MODE_WIDTH_MIN || width > MODE_WIDTH_MAX ||
      height < MODE_HEIGHT_MIN || height > MODE_HEIGHT_MAX)
    return -KERR_INVAL;
  if (!active || !active->set_mode)
    return -KERR_NODEV;
  struct display_surface surface = {0};
  bool changed = active->set_mode(width, height, &surface);
  if (surface.address && !show(&surface))
    return -KERR_NODEV;
  if (!changed)
    return -KERR_INVAL;
  mouse_set_bounds((int32_t)surface.width, (int32_t)surface.height);
  klogf(KLOG_OK, "display: mode %ux%u", surface.width, surface.height);
  return 0;
}

void display_front_moved(void *address, uint32_t pitch_pixels) {
  gop_retarget_front(address, pitch_pixels);
}

void video_panic(void) {
  if (active && active->panic)
    active->panic();
}

void video_log_status(void) {
  klogf(KLOG_INFO, "video late: active=%s vbe=0x%x",
        active ? active->name : "gop", vbe_probe_id);
  for (const struct display_driver *const *entry = __display_drivers_start;
       entry < __display_drivers_end; entry++)
    if ((*entry)->log_status)
      (*entry)->log_status();
}
