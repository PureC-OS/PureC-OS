// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 *
 * VMware SVGA 3D: screen target, то есть то, что карта показывает на экране.
 * Есть шейдеры: ядро рисует в front, карта собирает кадр в target и показывает
 * его. Нет шейдеров: показываем сам front. Сдохло всё: возвращаемся на обычный
 * кадровый буфер, чтобы человек не остался с чёрным экраном.
 */
#include "svga3d.h"
#include "svga3d_internal.h"
#include "svga_internal.h"
#include <drivers/display.h>
#include <kernel/klog.h>
#include <lib/string.h>

#define SCREEN_PRIMARY 1u
#define SURF_SCREEN                                                            \
  (SURF_SCREENTARGET | SURF_BIND_RENDER_TARGET | SURF_BIND_SHADER_RESOURCE |   \
   SURF_HINT_RENDERTARGET | SURF_HINT_TEXTURE)

static struct dma_buffer target_memory;
static uint32_t target_mob = INVALID_ID;
static uint32_t target_sid = INVALID_ID;
static bool screen_defined;

static void define_screen(uint32_t sid) {
  struct cmd_define_st *define =
      svga3d_command(CMD_DEFINE_GB_SCREENTARGET, sizeof(*define));
  define->width = svga3d.width;
  define->height = svga3d.height;
  define->flags = SCREEN_PRIMARY;
  struct cmd_bind_st *bind =
      svga3d_command(CMD_BIND_GB_SCREENTARGET, sizeof(*bind));
  bind->sid = sid;
}

void svga3d_screen_update(uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
  struct cmd_update_st *update =
      svga3d_command(CMD_UPDATE_GB_SCREENTARGET, sizeof(*update));
  update->x = x;
  update->y = y;
  update->w = w;
  update->h = h;
}

static void show_framebuffer(void) {
  void *fb = svga_fb_virt();
  if (fb)
    display_front_moved(fb, svga_card.pitch_pixels);
}

void svga3d_fail_to_legacy(void) {
  if (!svga3d.active)
    return;
  svga3d.active = false;
  uint8_t *fb = svga_fb_virt();
  if (!fb || !svga_legacy_restore(svga3d.width, svga3d.height))
    return;
  uint64_t row = (uint64_t)svga3d.width * 4;
  uint64_t pitch = (uint64_t)svga_card.pitch_pixels * 4;
  if (svga3d.front.cpu)
    for (uint32_t y = 0; y < svga3d.height; y++)
      memcpy(fb + y * pitch, (uint8_t *)svga3d.front.cpu + y * row, row);
  show_framebuffer();
  svga_update(0, 0, svga3d.width, svga3d.height);
  klogf(KLOG_WARN, "svga3d: disabled (%s), back to framebuffer mode",
        svga3d.status);
}

/* Паника: ни памяти, ни команд, только вернуть экран. */
void svga3d_panic(void) {
  if (!svga3d.active)
    return;
  svga3d.active = false;
  if (svga_legacy_restore(svga3d.width, svga3d.height))
    show_framebuffer();
}

static void destroy_front(void) {
  if (svga3d_texture_get(TEX_FRONT)) {
    svga3d_texture_release(TEX_FRONT);
  } else {
    svga3d_surface_destroy(svga3d.front_sid);
    svga3d_mob_destroy(svga3d.front_mob);
  }
  svga3d.front_sid = INVALID_ID;
  svga3d.front_mob = INVALID_ID;
}

static void destroy_target(void) {
  if (target_sid == INVALID_ID)
    return;
  (void)svga3d_command(CMD_DX_DESTROY_RTV, 4);
  svga3d_surface_destroy(target_sid);
  svga3d_mob_destroy(target_mob);
  target_sid = INVALID_ID;
  target_mob = INVALID_ID;
}

static void free_frames(void) {
  svga3d_dma_free(&svga3d.front);
  svga3d_dma_free(&target_memory);
}

void svga3d_screen_teardown(void) {
  if (!svga3d.started || svga3d.failed)
    return;
  svga3d_damage_drop();
  if (svga3d.active) {
    svga3d.active = false;
    show_framebuffer();
  }
  if (screen_defined) {
    (void)svga3d_command(CMD_DESTROY_GB_SCREENTARGET, 4);
    screen_defined = false;
  }
  destroy_front();
  destroy_target();
  /* Память отдаём только когда карта всё это прожевала. */
  svga3d_cmdbuf_flush(true);
  free_frames();
}

static bool create_target(uint64_t bytes) {
  target_mob = svga3d_mob_create(target_memory.bus, bytes);
  target_sid = svga3d_surface_create(SURF_SCREEN, FMT_B8G8R8X8_UNORM,
                                     svga3d.width, svga3d.height, target_mob);
  if (target_mob == INVALID_ID || target_sid == INVALID_ID ||
      !svga3d_texture_define(TEX_FRONT, svga3d.front.bus, svga3d.width,
                             svga3d.height, FMT_B8G8R8X8_UNORM))
    return false;
  uint32_t *c = svga3d_command(CMD_DX_DEFINE_RTV, 28);
  c[1] = target_sid;
  c[2] = FMT_B8G8R8X8_UNORM;
  c[3] = RESOURCE_TEXTURE2D;
  c[6] = 1;
  define_screen(target_sid);
  return svga3d_cmdbuf_flush(true);
}

/* Карта сама собирает кадр шейдерами. */
static bool setup_composited(uint64_t bytes) {
  if (create_target(bytes)) {
    const struct svga3d_texture *front = svga3d_texture_get(TEX_FRONT);
    svga3d.front_sid = front->sid;
    svga3d.front_mob = front->mob;
    screen_defined = true;
    svga3d.active = true;
    svga3d.status = "svga3d: GPU compositing active";
    svga3d_frame_begin();
    svga3d_frame_end(0, 0, svga3d.width, svga3d.height);
    if (!svga3d.failed)
      return true;
  }
  klogf(KLOG_WARN, "svga3d: render target %ux%u rejected", svga3d.width,
        svga3d.height);
  svga3d.active = false;
  svga3d.dx = false;
  screen_defined = false;
  return false;
}

/* Без шейдеров: показываем картинку ядра как есть. */
static bool setup_plain(uint64_t bytes) {
  svga3d.front_mob = svga3d_mob_create(svga3d.front.bus, bytes);
  svga3d.front_sid =
      svga3d_surface_create(SURF_SCREEN, FMT_B8G8R8X8_UNORM, svga3d.width,
                            svga3d.height, svga3d.front_mob);
  if (svga3d.front_mob == INVALID_ID || svga3d.front_sid == INVALID_ID) {
    svga3d.status = "svga3d: out of object ids";
    return false;
  }
  svga3d_surface_upload(svga3d.front_sid, 0, 0, svga3d.width, svga3d.height);
  define_screen(svga3d.front_sid);
  svga3d_screen_update(0, 0, svga3d.width, svga3d.height);
  if (!svga3d_cmdbuf_flush(true)) {
    klogf(KLOG_WARN, "svga3d: screen target %ux%u rejected", svga3d.width,
          svga3d.height);
    return false;
  }
  screen_defined = true;
  svga3d.active = true;
  svga3d.status = "svga3d: screen target active";
  return true;
}

void *svga3d_screen_setup(uint32_t width, uint32_t height) {
  if (!svga3d.started || svga3d.failed || !width || !height)
    return 0;
  svga3d_screen_teardown();
  if (svga3d.failed)
    return 0;
  uint64_t bytes = (uint64_t)width * height * 4;
  if (!svga3d_dma_alloc(&svga3d.front, bytes)) {
    svga3d.status = "svga3d: no memory for front buffer";
    return 0;
  }
  svga3d.width = width;
  svga3d.height = height;
  bool composited = svga3d.dx && svga3d_dma_alloc(&target_memory, bytes);
  if (composited ? setup_composited(bytes) : setup_plain(bytes))
    return svga3d.front.cpu;
  svga_legacy_restore(width, height);
  free_frames();
  return 0;
}
