// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 *
 * Драйвер экрана для DRM.
 * Вся возня с буферами, режимами, правами и событиями в src/drivers/drm.
 * От драйвера нужно немного: какие размеры умеет, как их включить и как
 * показать готовые пиксели.
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>

struct drm_size {
  uint32_t width;
  uint32_t height;
};

struct drm_rect {
  uint32_t x;
  uint32_t y;
  uint32_t width;
  uint32_t height;
};

struct drm_driver {
  const char *name;
  const char *description;
  /* Размер, который экран показывает прямо сейчас. */
  struct drm_size (*current)(void);
  /* Режим номер index. false, когда режимы кончились. */
  bool (*mode)(uint32_t index, struct drm_size *out);
  bool (*set_mode)(struct drm_size size);
  /* Забрать экран у консоли для процесса pid и вернуть обратно. */
  int32_t (*acquire)(uint32_t pid);
  void (*release)(uint32_t pid);
  /* Строка пикселей XRGB8888, потом flush() для всего прямоугольника. */
  void (*write)(uint32_t x, uint32_t y, const uint32_t *pixels, uint32_t count);
  void (*flush)(const struct drm_rect *area);
};

bool drm_register(const struct drm_driver *driver);
