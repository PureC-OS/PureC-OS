// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 *
 * VMware SVGA 3D: объекты карты.
 * MOB это кусок нашей памяти, который карта видит под номером. Surface это
 * картинка или буфер вершин поверх MOB. Таблицы, где карта их помнит, тоже
 * лежат у нас.
 */
#include "svga3d_internal.h"
#include <kernel/klog.h>

#define OTABLE_COUNT 6u
#define OTABLE_SMALL 4096u
#define MAX_MOBS 512u
#define MAX_SURFACES 256u
#define OTABLE_MOB_ENTRY 16u
#define OTABLE_SURFACE_ENTRY 64u

static struct dma_buffer tables[OTABLE_COUNT];
static uint8_t mobs_used[MAX_MOBS / 8];
static uint8_t surfaces_used[MAX_SURFACES / 8];

static const uint32_t table_bytes[OTABLE_COUNT] = {
    MAX_MOBS * OTABLE_MOB_ENTRY, MAX_SURFACES * OTABLE_SURFACE_ENTRY,
    OTABLE_SMALL,                OTABLE_SMALL,
    OTABLE_SMALL,                OTABLE_SMALL};

static uint32_t id_alloc(uint8_t *map, uint32_t count) {
  for (uint32_t id = 0; id < count; id++) {
    uint8_t bit = (uint8_t)(1u << (id % 8));
    if (map[id / 8] & bit)
      continue;
    map[id / 8] |= bit;
    return id;
  }
  return INVALID_ID;
}

static void id_free(uint8_t *map, uint32_t count, uint32_t id) {
  if (id < count)
    map[id / 8] &= (uint8_t)~(1u << (id % 8));
}

bool svga3d_objects_init(void) {
  for (uint32_t i = 0; i < OTABLE_COUNT; i++) {
    if (!svga3d_dma_alloc(&tables[i], table_bytes[i])) {
      svga3d.failed = true;
      svga3d.status = "svga3d: no memory for object tables";
      return false;
    }
    struct cmd_otable *c = svga3d_command(CMD_SET_OTABLE_BASE64, sizeof(*c));
    c->type = i;
    c->base = tables[i].bus >> 12;
    c->size = table_bytes[i];
    c->depth = MOBFMT_RANGE;
  }
  if (svga3d_cmdbuf_flush(true))
    return true;
  klog(KLOG_WARN, "svga3d: object tables rejected");
  return false;
}

uint32_t svga3d_mob_create(uint64_t bus, uint64_t bytes) {
  uint32_t mob = id_alloc(mobs_used, MAX_MOBS);
  if (mob == INVALID_ID)
    return mob;
  struct cmd_mob *c = svga3d_command(CMD_DEFINE_GB_MOB64, sizeof(*c));
  c->mobid = mob;
  c->depth = MOBFMT_RANGE;
  c->base = bus >> 12;
  c->size = (uint32_t)bytes;
  return mob;
}

void svga3d_mob_destroy(uint32_t mob) {
  if (mob == INVALID_ID)
    return;
  uint32_t *c = svga3d_command(CMD_DESTROY_GB_MOB, 4);
  c[0] = mob;
  id_free(mobs_used, MAX_MOBS, mob);
}

static void surface_bind(uint32_t sid, uint32_t mob) {
  uint32_t *c = svga3d_command(CMD_BIND_GB_SURFACE, 8);
  c[0] = sid;
  c[1] = mob;
}

uint32_t svga3d_surface_create(uint64_t flags, uint32_t format, uint32_t width,
                               uint32_t height, uint32_t mob) {
  uint32_t sid = id_alloc(surfaces_used, MAX_SURFACES);
  if (sid == INVALID_ID)
    return sid;
  struct cmd_surface_v3 *c =
      svga3d_command(CMD_DEFINE_GB_SURFACE_V3, sizeof(*c));
  c->sid = sid;
  c->flags = flags;
  c->format = format;
  c->mips = 1;
  c->width = width;
  c->height = height;
  c->depth = 1;
  surface_bind(sid, mob);
  return sid;
}

/* Сначала отвязать память, потом убивать, иначе карта ещё может в неё лезть. */
void svga3d_surface_destroy(uint32_t sid) {
  if (sid == INVALID_ID)
    return;
  surface_bind(sid, INVALID_ID);
  uint32_t *c = svga3d_command(CMD_DESTROY_GB_SURFACE, 4);
  c[0] = sid;
  id_free(surfaces_used, MAX_SURFACES, sid);
}

void svga3d_surface_upload(uint32_t sid, uint32_t x, uint32_t y, uint32_t w,
                           uint32_t h) {
  struct cmd_update_image *c = svga3d_command(CMD_UPDATE_GB_IMAGE, sizeof(*c));
  c->sid = sid;
  c->x = x;
  c->y = y;
  c->w = w;
  c->h = h;
  c->d = 1;
}
