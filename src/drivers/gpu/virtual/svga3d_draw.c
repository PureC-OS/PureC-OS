// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 *
 * VMware SVGA 3D: рисование кадра.
 * Квадраты и треугольники копим в буфер вершин и склеиваем в пачки с одинаковой
 * текстурой и режимом. Карте всё уходит разом в submit().
 */
#include "svga3d.h"
#include "svga3d_internal.h"

/* Размер буфера вершин на карте, отсюда и предел на кадр. */
#define VERTEX_BUFFER_BYTES 65536u
#define MAX_VERTICES (VERTEX_BUFFER_BYTES / sizeof(struct vertex))
#define MAX_BATCHES 256u
#define TOPOLOGY_TRIANGLES 1u

struct vertex {
  uint32_t x, y;
  uint32_t u, v;
  uint8_t r, g, b, a;
} PACKED;

struct batch {
  uint32_t first;
  uint32_t count;
  uint32_t texture;
  uint32_t mode;
  bool linear;
};

static struct dma_buffer vertices;
static uint32_t vertex_sid;
static uint32_t vertex_count;
static struct batch batches[MAX_BATCHES];
static uint32_t batch_count;
static bool in_frame;
static struct svga3d_rect frame_damage; /* пустой, если менялось всё */

bool svga3d_draw_init(void) {
  if (!svga3d_dma_alloc(&vertices, VERTEX_BUFFER_BYTES))
    return false;
  uint32_t mob = svga3d_mob_create(vertices.bus, VERTEX_BUFFER_BYTES);
  vertex_sid = svga3d_surface_create(
      SURF_BIND_VERTEX_BUFFER | SURF_HINT_VERTEXBUFFER | SURF_HINT_DYNAMIC,
      FMT_BUFFER, VERTEX_BUFFER_BYTES, 1, mob);
  return mob != INVALID_ID && vertex_sid != INVALID_ID;
}

/* Экран у карты от -1 до 1, и ось Y смотрит вверх. */
static void put_vertex(int32_t px, int32_t py, int64_t u, int64_t v,
                       uint32_t texture_width, uint32_t texture_height,
                       uint32_t argb) {
  struct vertex *out = (struct vertex *)vertices.cpu + vertex_count++;
  out->x = svga3d_f32_ratio(2 * (int64_t)px - svga3d.width, svga3d.width);
  out->y =
      svga3d_f32_ratio((int64_t)svga3d.height - 2 * (int64_t)py, svga3d.height);
  out->u = svga3d_f32_ratio(u, texture_width);
  out->v = svga3d_f32_ratio(v, texture_height);
  out->r = (uint8_t)(argb >> 16);
  out->g = (uint8_t)(argb >> 8);
  out->b = (uint8_t)argb;
  out->a = (uint8_t)(argb >> 24);
}

static struct batch *batch_for(uint32_t texture, uint32_t mode, bool linear,
                               uint32_t add) {
  if (!in_frame || vertex_count + add > MAX_VERTICES)
    return 0;
  if (batch_count) {
    struct batch *last = &batches[batch_count - 1];
    if (last->texture == texture && last->mode == mode &&
        last->linear == linear)
      return last;
  }
  if (batch_count >= MAX_BATCHES)
    return 0;
  struct batch *batch = &batches[batch_count++];
  *batch = (struct batch){.first = vertex_count,
                          .texture = texture,
                          .mode = mode,
                          .linear = linear};
  return batch;
}

void svga3d_quad(uint32_t texture, int32_t dx, int32_t dy, uint32_t dw,
                 uint32_t dh, uint32_t sx, uint32_t sy, uint32_t sw,
                 uint32_t sh, uint32_t argb, uint32_t mode) {
  const struct svga3d_texture *t = svga3d_texture_get(texture);
  if (!t || !dw || !dh)
    return;
  struct batch *batch = batch_for(texture, mode, dw != sw || dh != sh, 6);
  if (!batch)
    return;
  int32_t x1 = dx + (int32_t)dw;
  int32_t y1 = dy + (int32_t)dh;
  int64_t u1 = (int64_t)sx + sw;
  int64_t v1 = (int64_t)sy + sh;
  put_vertex(dx, dy, sx, sy, t->width, t->height, argb);
  put_vertex(x1, dy, u1, sy, t->width, t->height, argb);
  put_vertex(dx, y1, sx, v1, t->width, t->height, argb);
  put_vertex(dx, y1, sx, v1, t->width, t->height, argb);
  put_vertex(x1, dy, u1, sy, t->width, t->height, argb);
  put_vertex(x1, y1, u1, v1, t->width, t->height, argb);
  batch->count += 6;
}

void svga3d_triangle(int32_t x0, int32_t y0, uint32_t c0, int32_t x1,
                     int32_t y1, uint32_t c1, int32_t x2, int32_t y2,
                     uint32_t c2) {
  struct batch *batch = batch_for(TEX_WHITE, SVGA3D_MODE_BLEND, false, 3);
  if (!batch)
    return;
  uint32_t side = TEX_WHITE_SIDE, middle = TEX_WHITE_SIDE / 2;
  put_vertex(x0, y0, middle, middle, side, side, c0);
  put_vertex(x1, y1, middle, middle, side, side, c1);
  put_vertex(x2, y2, middle, middle, side, side, c2);
  batch->count += 3;
}

/* Каждый кадр начинается с картинки ядра, остальное ложится сверху. */
void svga3d_frame_begin(void) {
  if (!svga3d_gpu() || in_frame)
    return;
  in_frame = true;
  batch_count = 0;
  vertex_count = 0;
  frame_damage = (struct svga3d_rect){0};
  if (svga3d_damage_take(&frame_damage))
    svga3d_surface_upload(svga3d.front_sid, frame_damage.x, frame_damage.y,
                          frame_damage.w, frame_damage.h);
  svga3d_quad(TEX_FRONT, 0, 0, svga3d.width, svga3d.height, 0, 0, svga3d.width,
              svga3d.height, 0xFFFFFFFFu, SVGA3D_MODE_OPAQUE);
}

static void select_pipeline(const struct svga3d_rect *area) {
  uint32_t *c = svga3d_command(CMD_DX_SET_RENDERTARGETS, 8);
  c[0] = INVALID_ID;
  c = svga3d_command(CMD_DX_SET_VIEWPORTS, 28);
  c[3] = svga3d_f32_ratio(svga3d.width, 1);
  c[4] = svga3d_f32_ratio(svga3d.height, 1);
  c[6] = F32_ONE;
  c = svga3d_command(CMD_DX_SET_SCISSORRECTS, 20);
  c[1] = area->x;
  c[2] = area->y;
  c[3] = area->x + area->w;
  c[4] = area->y + area->h;
  c = svga3d_command(CMD_DX_SET_TOPOLOGY, 4);
  c[0] = TOPOLOGY_TRIANGLES;
  (void)svga3d_command(CMD_DX_SET_INPUT_LAYOUT, 4);
  c = svga3d_command(CMD_DX_SET_VERTEX_BUFFERS, 16);
  c[1] = vertex_sid;
  c[2] = sizeof(struct vertex);
  c = svga3d_command(CMD_DX_SET_SHADER, 8);
  c[0] = SVGA3D_VS;
  c[1] = SHADER_VS;
  (void)svga3d_command(CMD_DX_SET_DEPTHSTENCIL_STATE, 8);
  (void)svga3d_command(CMD_DX_SET_RASTERIZER_STATE, 4);
}

static void draw_batch(const struct batch *batch) {
  uint32_t *c = svga3d_command(CMD_DX_SET_SHADER, 8);
  c[0] = batch->mode == SVGA3D_MODE_MASK ? SVGA3D_PS_MASK : SVGA3D_PS_TEXTURE;
  c[1] = SHADER_PS;
  c = svga3d_command(CMD_DX_SET_BLEND_STATE, 24);
  c[0] = batch->mode == SVGA3D_MODE_BLEND ? 1 : 0;
  c[1] = F32_ONE;
  c[2] = F32_ONE;
  c[3] = F32_ONE;
  c[4] = F32_ONE;
  c[5] = 0xFFFFFFFFu;
  c = svga3d_command(CMD_DX_SET_SAMPLERS, 12);
  c[1] = SHADER_PS;
  c[2] = batch->linear ? 1 : 0;
  c = svga3d_command(CMD_DX_SET_SHADER_RESOURCES, 12);
  c[1] = SHADER_PS;
  c[2] = batch->texture;
  c = svga3d_command(CMD_DX_DRAW, 8);
  c[0] = batch->count;
  c[1] = batch->first;
}

static void submit(uint32_t x, uint32_t y, uint32_t w, uint32_t h, bool wait) {
  if (!in_frame)
    return;
  in_frame = false;
  struct svga3d_rect area = {x, y, w, h};
  if (x >= svga3d.width || y >= svga3d.height || !w || !h)
    area = (struct svga3d_rect){0, 0, svga3d.width, svga3d.height};
  if (area.w > svga3d.width - area.x)
    area.w = svga3d.width - area.x;
  if (area.h > svga3d.height - area.y)
    area.h = svga3d.height - area.y;
  select_pipeline(&area);
  svga3d_surface_upload(vertex_sid, 0, 0, VERTEX_BUFFER_BYTES, 1);
  for (uint32_t i = 0; i < batch_count; i++)
    if (batches[i].count)
      draw_batch(&batches[i]);
  svga3d_screen_update(area.x, area.y, area.w, area.h);
  svga3d_cmdbuf_flush(wait);
  if (svga3d.failed)
    svga3d_fail_to_legacy();
}

void svga3d_frame_end(uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
  submit(x, y, w, h, true);
}

void svga3d_frame_present(void) {
  svga3d_frame_begin();
  submit(frame_damage.x, frame_damage.y, frame_damage.w, frame_damage.h, false);
}
