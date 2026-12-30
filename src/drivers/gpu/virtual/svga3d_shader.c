// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 *
 * VMware SVGA 3D: шейдеры.
 * Готовые токены SM4, компилятора в ядре нет и не будет. Второе слово это длина
 * в словах: поменял токены, поправь и её.
 */
#include "svga3d_internal.h"
#include <lib/string.h>

#define SHADER_SLOT 512u
#define SHADER_MEMORY 4096u

static const uint32_t shader_vs[] = {
  0x00010040, 45,
  0x0300005F, 0x00101032, 0,
  0x0300005F, 0x00101032, 1,
  0x0300005F, 0x001010F2, 2,
  0x04000067, 0x001020F2, 0, 1,
  0x03000065, 0x00102032, 1,
  0x03000065, 0x001020F2, 2,
  0x05000036, 0x00102032, 0, 0x00101046, 0,
  0x08000036, 0x001020C2, 0, 0x00004002, 0, 0, 0, F32_ONE,
  0x05000036, 0x00102032, 1, 0x00101046, 1,
  0x05000036, 0x001020F2, 2, 0x00101E46, 2,
  0x0100003E};

static const uint32_t shader_ps_tex[] = {
  0x00000040, 41,
  0x0300005A, 0x00106000, 0,
  0x04001858, 0x00107000, 0, 0x00005555,
  0x04002064, 0x001010F2, 0, 1,
  0x03001062, 0x00101032, 1,
  0x03001062, 0x001010F2, 2,
  0x03000065, 0x001020F2, 0,
  0x02000068, 1,
  0x09000045, 0x001000F2, 0, 0x00101046, 1, 0x00107E46, 0, 0x00106000, 0,
  0x07000038, 0x001020F2, 0, 0x00100E46, 0, 0x00101E46, 2,
  0x0100003E};

static const uint32_t shader_ps_mask[] = {
  0x00000040, 49,
  0x0300005A, 0x00106000, 0,
  0x04001858, 0x00107000, 0, 0x00005555,
  0x04002064, 0x001010F2, 0, 1,
  0x03001062, 0x00101032, 1,
  0x03001062, 0x001010F2, 2,
  0x03000065, 0x001020F2, 0,
  0x02000068, 1,
  0x09000045, 0x001000F2, 0, 0x00101046, 1, 0x00107E46, 0, 0x00106000, 0,
  0x0300000D, 0x0010003A, 0,
  0x05000036, 0x00100082, 0, 0x00004001, F32_ONE,
  0x07000038, 0x001020F2, 0, 0x00100E46, 0, 0x00101E46, 2,
  0x0100003E};

static const struct {
  const uint32_t *tokens;
  uint32_t size;
  uint32_t type;
} shaders[] = {
    [SVGA3D_VS] = {shader_vs, sizeof(shader_vs), SHADER_VS},
    [SVGA3D_PS_TEXTURE] = {shader_ps_tex, sizeof(shader_ps_tex), SHADER_PS},
    [SVGA3D_PS_MASK] = {shader_ps_mask, sizeof(shader_ps_mask), SHADER_PS},
};

static struct dma_buffer memory;

bool svga3d_shaders_init(void) {
  if (!svga3d_dma_alloc(&memory, SHADER_MEMORY))
    return false;
  uint32_t mob = svga3d_mob_create(memory.bus, SHADER_MEMORY);
  if (mob == INVALID_ID)
    return false;
  for (uint32_t i = 0; i < sizeof(shaders) / sizeof(shaders[0]); i++) {
    memcpy((uint8_t *)memory.cpu + i * SHADER_SLOT, shaders[i].tokens,
           shaders[i].size);
    uint32_t *c = svga3d_command(CMD_DX_DEFINE_SHADER, 12);
    c[0] = i;
    c[1] = shaders[i].type;
    c[2] = shaders[i].size;
    c = svga3d_command(CMD_DX_BIND_SHADER, 16);
    c[1] = i;
    c[2] = mob;
    c[3] = i * SHADER_SLOT;
  }
  return svga3d_stage("shaders");
}
