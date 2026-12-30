// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 *
 * VMware SVGA 3D: текстуры.
 * Две служебные: кадр ядра и белый квадратик для заливки цветом. Остальные
 * раздаются наружу.
 */
#include "svga3d.h"
#include "svga3d_internal.h"

/* Больше не влезет в таблицу SRV, см. COTABLE_SRVIEW_BYTES. */
#define MAX_TEXTURES 96u

static struct svga3d_texture textures[MAX_TEXTURES];
static struct dma_buffer white;

const struct svga3d_texture *svga3d_texture_get(uint32_t index) {
  return index < MAX_TEXTURES && textures[index].used ? &textures[index] : 0;
}

bool svga3d_texture_define(uint32_t index, uint64_t bus, uint32_t width,
                           uint32_t height, uint32_t format) {
  struct svga3d_texture *texture = &textures[index];
  texture->mob = svga3d_mob_create(bus, (uint64_t)width * height * 4);
  texture->sid =
      svga3d_surface_create(SURF_BIND_SHADER_RESOURCE | SURF_HINT_TEXTURE,
                            format, width, height, texture->mob);
  if (texture->mob == INVALID_ID || texture->sid == INVALID_ID) {
    svga3d_surface_destroy(texture->sid);
    svga3d_mob_destroy(texture->mob);
    return false;
  }
  svga3d_surface_upload(texture->sid, 0, 0, width, height);
  uint32_t *c = svga3d_command(CMD_DX_DEFINE_SRV, 32);
  c[0] = index;
  c[1] = texture->sid;
  c[2] = format;
  c[3] = RESOURCE_TEXTURE2D;
  c[6] = 1;
  c[7] = 1;
  texture->width = width;
  texture->height = height;
  texture->used = true;
  return true;
}

void svga3d_texture_release(uint32_t index) {
  struct svga3d_texture *texture = &textures[index];
  if (!texture->used)
    return;
  uint32_t *c = svga3d_command(CMD_DX_DESTROY_SRV, 4);
  c[0] = index;
  svga3d_surface_destroy(texture->sid);
  svga3d_mob_destroy(texture->mob);
  texture->used = false;
}

bool svga3d_textures_init(void) {
  uint32_t pixels = TEX_WHITE_SIDE * TEX_WHITE_SIDE;
  if (!svga3d_dma_alloc(&white, pixels * 4))
    return false;
  for (uint32_t i = 0; i < pixels; i++)
    ((uint32_t *)white.cpu)[i] = 0xFFFFFFFFu;
  return svga3d_texture_define(TEX_WHITE, white.bus, TEX_WHITE_SIDE,
                               TEX_WHITE_SIDE, FMT_B8G8R8A8_UNORM);
}

uint32_t svga3d_texture_create(uint64_t phys, uint32_t width, uint32_t height) {
  if (!svga3d_gpu() || !phys || !width || !height)
    return 0;
  for (uint32_t i = TEX_FIRST_USER; i < MAX_TEXTURES; i++)
    if (!textures[i].used)
      return svga3d_texture_define(i, phys, width, height, FMT_B8G8R8A8_UNORM)
                 ? i
                 : 0;
  return 0;
}

/* Ждём карту: после возврата вызывающий освободит память текстуры. */
void svga3d_texture_destroy(uint32_t texture) {
  if (!svga3d.started || svga3d.failed || texture < TEX_FIRST_USER ||
      texture >= MAX_TEXTURES)
    return;
  svga3d_texture_release(texture);
  svga3d_cmdbuf_flush(true);
}

void svga3d_texture_update(uint32_t index, uint32_t x, uint32_t y, uint32_t w,
                           uint32_t h) {
  const struct svga3d_texture *texture = svga3d_texture_get(index);
  if (!svga3d_gpu() || !texture || x >= texture->width ||
      y >= texture->height || !w || !h)
    return;
  if (w > texture->width - x)
    w = texture->width - x;
  if (h > texture->height - y)
    h = texture->height - y;
  svga3d_surface_upload(texture->sid, x, y, w, h);
}
