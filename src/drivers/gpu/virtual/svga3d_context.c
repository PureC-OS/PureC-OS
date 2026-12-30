// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 *
 * VMware SVGA 3D: DX-контекст и всё неизменное состояние.
 * Создаём один раз при запуске, а при рисовании только выбираем по номеру.
 */
#include "svga3d_internal.h"
#include <kernel/klog.h>

#define CONTEXT_BYTES 65536u
#define COTABLE_BYTES 8192u
#define COTABLE_SRVIEW_BYTES 16384u

static struct dma_buffer context_memory;
static struct dma_buffer cotable_memory[COTABLE_COUNT];

/* Дождаться карты и сказать, на каком шаге она нас послала. Провал DX не
 * смертелен: без шейдеров остаётся простой screen target. */
bool svga3d_stage(const char *what) {
  if (svga3d_cmdbuf_flush(true))
    return true;
  klogf(KLOG_WARN, "svga3d: DX setup failed at %s", what);
  svga3d.failed = false;
  return false;
}

static bool create_context(void) {
  if (!svga3d_dma_alloc(&context_memory, CONTEXT_BYTES))
    return false;
  uint32_t mob = svga3d_mob_create(context_memory.bus, CONTEXT_BYTES);
  (void)svga3d_command(CMD_DX_DEFINE_CONTEXT, 4);
  uint32_t *c = svga3d_command(CMD_DX_BIND_CONTEXT, 12);
  c[1] = mob;
  if (mob == INVALID_ID || !svga3d_stage("context"))
    return false;
  svga3d.dx_context = true;
  return true;
}

/* COTable: память, где карта держит состояние каждого вида. */
static bool create_cotables(void) {
  for (uint32_t i = 0; i < COTABLE_COUNT; i++) {
    uint32_t bytes = i == COTABLE_SRVIEW ? COTABLE_SRVIEW_BYTES : COTABLE_BYTES;
    if (!svga3d_dma_alloc(&cotable_memory[i], bytes))
      return false;
    uint32_t mob = svga3d_mob_create(cotable_memory[i].bus, bytes);
    if (mob == INVALID_ID)
      return false;
    uint32_t *c = svga3d_command(CMD_DX_SET_COTABLE, 16);
    c[1] = mob;
    c[2] = i;
  }
  return svga3d_stage("cotables");
}

static void define_vertex_layout(void) {
  uint32_t *c = svga3d_command(CMD_DX_DEFINE_ELEMENTLAYOUT, 4 + 3 * 24);
  c[0] = 0;
  static const uint32_t layout[3][3] = {{0, FMT_R32G32_FLOAT, 0},
                      {8, FMT_R32G32_FLOAT, 1},
                      {16, FMT_R8G8B8A8_UNORM, 2}};
  for (uint32_t i = 0; i < 3; i++) {
    uint32_t *e = c + 1 + i * 6;
    e[1] = layout[i][0];
    e[2] = layout[i][1];
    e[5] = layout[i][2];
  }
}

/* 0: рисуем как есть, 1: смешиваем по альфе. */
static void define_blend_states(void) {
  for (uint32_t id = 0; id < 2; id++) {
    uint8_t *b = svga3d_command(CMD_DX_DEFINE_BLEND_STATE, 104);
    *(uint32_t *)b = id;
    for (uint32_t rt = 0; rt < 8; rt++) {
      uint8_t *r = b + 8 + rt * 12;
      r[0] = (uint8_t)(id && rt == 0);
      r[1] = id ? 5 : 2;
      r[2] = id ? 6 : 1;
      r[3] = 1;
      r[4] = 2;
      r[5] = id ? 6 : 1;
      r[6] = 1;
      r[7] = 0x0F;
    }
  }
}

static void define_depth_state(void) {
  uint8_t *ds = svga3d_command(CMD_DX_DEFINE_DEPTHSTENCIL_STATE, 20);
  ds[6] = 8;
  ds[10] = 0xFF;
  ds[11] = 0xFF;
  ds[12] = 1;
  ds[13] = 1;
  ds[14] = 1;
  ds[15] = 8;
  ds[16] = 1;
  ds[17] = 1;
  ds[18] = 1;
  ds[19] = 8;
}

static void define_rasterizer_state(void) {
  uint8_t *rs = svga3d_command(CMD_DX_DEFINE_RASTERIZER_STATE, 32);
  rs[4] = 3;
  rs[5] = 1;
  rs[20] = 1;
  rs[21] = 1;
  *(uint32_t *)(rs + 24) = F32_ONE;
}

/* 0: точка в точку, 1: со сглаживанием при растяжении. */
static void define_samplers(void) {
  for (uint32_t id = 0; id < 2; id++) {
    uint8_t *sm = svga3d_command(CMD_DX_DEFINE_SAMPLER_STATE, 44);
    *(uint32_t *)sm = id;
    *(uint32_t *)(sm + 4) = id ? 0x14u : 0u;
    sm[8] = 3;
    sm[9] = 3;
    sm[10] = 3;
    sm[16] = 1;
    sm[17] = 1;
    *(uint32_t *)(sm + 40) = 0x7F7FFFFFu;
  }
}

bool svga3d_context_init(void) {
  if (!create_context() || !create_cotables() || !svga3d_shaders_init())
    return false;
  define_vertex_layout();
  define_blend_states();
  define_depth_state();
  define_rasterizer_state();
  define_samplers();
  return svga3d_stage("state objects") && svga3d_draw_init() &&
         svga3d_textures_init() && svga3d_stage("buffers");
}
