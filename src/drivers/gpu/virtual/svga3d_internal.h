// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 *
 * Внутренности 3D-части VMware SVGA. Поток такой:
 * рисование -> команды в буфер (cmdbuf) -> карта -> screen target на экране.
 * Память, которую видит карта, называется MOB, поверх неё лежит surface.
 */
#pragma once
#include "svga3d_cmd.h"
#include <drivers/device.h>
#include <stdbool.h>
#include <stdint.h>

struct svga3d_state {
  bool started;
  bool active;     /* экран сейчас показываем мы, а не кадровый буфер */
  bool failed;     /* карта послала нас, больше ничего ей не шлём */
  bool dx_context; /* команды идут внутри DX-контекста */
  bool dx;         /* есть шейдеры, рисуем кадр на карте */
  uint32_t width;
  uint32_t height;
  struct dma_buffer front; /* сюда рисует ядро */
  uint32_t front_mob;
  uint32_t front_sid;
  const char *status;
};

extern struct svga3d_state svga3d;

struct svga3d_rect {
  uint32_t x, y, w, h;
};

/* svga3d_drv.c */
bool svga3d_dma_alloc(struct dma_buffer *buffer, uint64_t size);
void svga3d_dma_free(struct dma_buffer *buffer);

/* svga3d_cmdbuf.c */
bool svga3d_cmdbuf_start(void);
/* Место под команду, уже обнулённое. Не бывает 0: если карта сдохла, вернёт
 * помойку, куда можно писать без проверок. */
void *svga3d_command(uint32_t id, uint32_t size);
bool svga3d_cmdbuf_flush(bool wait);

/* svga3d_object.c */
bool svga3d_objects_init(void);
uint32_t svga3d_mob_create(uint64_t bus, uint64_t bytes);
void svga3d_mob_destroy(uint32_t mob);
uint32_t svga3d_surface_create(uint64_t flags, uint32_t format, uint32_t width,
                               uint32_t height, uint32_t mob);
void svga3d_surface_destroy(uint32_t sid);
void svga3d_surface_upload(uint32_t sid, uint32_t x, uint32_t y, uint32_t w,
                           uint32_t h);

/* svga3d_float.c */
uint32_t svga3d_f32_ratio(int64_t numerator, int64_t denominator);

/* svga3d_shader.c */
enum svga3d_shader { SVGA3D_VS, SVGA3D_PS_TEXTURE, SVGA3D_PS_MASK };
bool svga3d_shaders_init(void);

/* svga3d_context.c */
bool svga3d_context_init(void);
bool svga3d_stage(const char *what);

/* svga3d_texture.c */
#define TEX_FRONT 0u
#define TEX_WHITE 1u
#define TEX_FIRST_USER 2u
#define TEX_WHITE_SIDE 16u

struct svga3d_texture {
  bool used;
  uint32_t sid;
  uint32_t mob;
  uint32_t width;
  uint32_t height;
};

bool svga3d_textures_init(void);
const struct svga3d_texture *svga3d_texture_get(uint32_t index);
bool svga3d_texture_define(uint32_t index, uint64_t bus, uint32_t width,
                           uint32_t height, uint32_t format);
void svga3d_texture_release(uint32_t index);

/* svga3d_draw.c */
bool svga3d_draw_init(void);
/* Кадр целиком из картинки ядра, на экран только то, что изменилось. */
void svga3d_frame_present(void);

/* svga3d_damage.c */
bool svga3d_damage_take(struct svga3d_rect *out);
void svga3d_damage_drop(void);

/* svga3d_screen.c */
void svga3d_screen_update(uint32_t x, uint32_t y, uint32_t w, uint32_t h);
void svga3d_fail_to_legacy(void);
