// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 *
 * Команды и форматы 3D-части VMware SVGA (VGPU10).
 * Всё это читает карта, поэтому структуры упакованы и порядок полей не трогать.
 */
#pragma once
#include <stdint.h>

#define PACKED __attribute__((packed))
#define INVALID_ID 0xFFFFFFFFu
#define F32_ONE 0x3F800000u

#define CB_STATUS_NONE 0
#define CB_STATUS_COMPLETED 1
#define CB_FLAG_NO_IRQ 1u
#define CB_FLAG_DX_CONTEXT 2u
#define CB_CONTEXT_0 0u
#define CB_CONTEXT_DEVICE 0x3Fu
#define DC_CMD_START_STOP_CONTEXT 1u

#define CMD_DESTROY_GB_MOB 1094
#define CMD_DESTROY_GB_SURFACE 1098
#define CMD_BIND_GB_SURFACE 1099
#define CMD_UPDATE_GB_IMAGE 1101
#define CMD_SET_OTABLE_BASE64 1115
#define CMD_DEFINE_GB_SCREENTARGET 1124
#define CMD_DESTROY_GB_SCREENTARGET 1125
#define CMD_BIND_GB_SCREENTARGET 1126
#define CMD_UPDATE_GB_SCREENTARGET 1127
#define CMD_DEFINE_GB_MOB64 1135
#define CMD_DEFINE_GB_SURFACE_V3 1239
#define CMD_DX_DEFINE_CONTEXT 1143
#define CMD_DX_BIND_CONTEXT 1145
#define CMD_DX_SET_SHADER_RESOURCES 1149
#define CMD_DX_SET_SHADER 1150
#define CMD_DX_SET_SAMPLERS 1151
#define CMD_DX_DRAW 1152
#define CMD_DX_SET_INPUT_LAYOUT 1157
#define CMD_DX_SET_VERTEX_BUFFERS 1158
#define CMD_DX_SET_TOPOLOGY 1160
#define CMD_DX_SET_RENDERTARGETS 1161
#define CMD_DX_SET_BLEND_STATE 1162
#define CMD_DX_SET_DEPTHSTENCIL_STATE 1163
#define CMD_DX_SET_RASTERIZER_STATE 1164
#define CMD_DX_SET_VIEWPORTS 1174
#define CMD_DX_SET_SCISSORRECTS 1175
#define CMD_DX_DEFINE_SRV 1185
#define CMD_DX_DESTROY_SRV 1186
#define CMD_DX_DEFINE_RTV 1187
#define CMD_DX_DESTROY_RTV 1188
#define CMD_DX_DEFINE_ELEMENTLAYOUT 1191
#define CMD_DX_DEFINE_BLEND_STATE 1193
#define CMD_DX_DEFINE_DEPTHSTENCIL_STATE 1195
#define CMD_DX_DEFINE_RASTERIZER_STATE 1197
#define CMD_DX_DEFINE_SAMPLER_STATE 1199
#define CMD_DX_DEFINE_SHADER 1201
#define CMD_DX_BIND_SHADER 1203
#define CMD_DX_SET_COTABLE 1207

#define FMT_BUFFER 37u
#define FMT_R8G8B8A8_UNORM 68u
#define FMT_R32G32_FLOAT 125u
#define FMT_B8G8R8A8_UNORM 141u
#define SURF_HINT_DYNAMIC (1ULL << 2)
#define SURF_HINT_VERTEXBUFFER (1ULL << 4)
#define SURF_BIND_VERTEX_BUFFER (1ULL << 20)
#define RESOURCE_TEXTURE2D 3u
#define SHADER_VS 1u
#define SHADER_PS 2u
#define COTABLE_COUNT 12u
#define COTABLE_SRVIEW 2u
#define MOBFMT_RANGE 3u

#define FMT_B8G8R8X8_UNORM 142u
#define SURF_HINT_TEXTURE (1ULL << 5)
#define SURF_HINT_RENDERTARGET (1ULL << 6)
#define SURF_SCREENTARGET (1ULL << 16)
#define SURF_BIND_SHADER_RESOURCE (1ULL << 23)
#define SURF_BIND_RENDER_TARGET (1ULL << 24)

struct cb_header {
  volatile uint32_t status;
  volatile uint32_t error_offset;
  uint64_t id;
  uint32_t flags;
  uint32_t length;
  uint64_t pa;
  uint32_t offset;
  uint32_t dx_context;
  uint32_t zero[6];
} PACKED;

struct cmd_otable {
  uint32_t type;
  uint64_t base;
  uint32_t size;
  uint32_t valid;
  uint32_t depth;
} PACKED;

struct cmd_mob {
  uint32_t mobid;
  uint32_t depth;
  uint64_t base;
  uint32_t size;
} PACKED;

struct cmd_surface_v3 {
  uint32_t sid;
  uint64_t flags;
  uint32_t format;
  uint32_t mips;
  uint32_t samples;
  uint32_t ms_pattern;
  uint32_t ms_quality;
  uint32_t autogen;
  uint32_t width;
  uint32_t height;
  uint32_t depth;
  uint32_t array_size;
} PACKED;

struct cmd_update_image {
  uint32_t sid;
  uint32_t face;
  uint32_t mip;
  uint32_t x, y, z, w, h, d;
} PACKED;

struct cmd_define_st {
  uint32_t stid;
  uint32_t width;
  uint32_t height;
  int32_t xroot;
  int32_t yroot;
  uint32_t flags;
  uint32_t dpi;
} PACKED;

struct cmd_bind_st {
  uint32_t stid;
  uint32_t sid;
  uint32_t face;
  uint32_t mip;
} PACKED;

struct cmd_update_st {
  uint32_t stid;
  uint32_t x, y, w, h;
} PACKED;
