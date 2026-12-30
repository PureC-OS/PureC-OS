// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 *
 * VMware SVGA: простые команды экрану через FIFO.
 * Без UPDATE карта не узнает, что мы что-то нарисовали в кадровом буфере.
 */
#include "svga.h"
#include "svga3d.h"
#include "svga_internal.h"
#include "svga_reg.h"

static bool clip(uint32_t x, uint32_t y, uint32_t *w, uint32_t *h) {
  if (!svga_card.ready || !*w || !*h || x >= svga_card.width ||
      y >= svga_card.height)
    return false;
  if (*w > svga_card.width - x)
    *w = svga_card.width - x;
  if (*h > svga_card.height - y)
    *h = svga_card.height - y;
  return true;
}

void svga_update(uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
  /* В 3D-режиме кадр живёт в нашей памяти, и показывает его уже svga3d. */
  if (svga3d_active()) {
    svga3d_front_dirty(x, y, w, h);
    return;
  }
  if (!clip(x, y, &w, &h))
    return;
  uint32_t args[] = {x, y, w, h};
  (void)svga_fifo_submit(&svga_card.fifo, SVGA_CMD_UPDATE, args, 4);
}

bool svga_fill(uint32_t color, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
  if (!(svga_card.caps & SVGA_CAP_RECT_FILL) || !clip(x, y, &w, &h))
    return false;
  uint32_t args[] = {color, x, y, w, h};
  return svga_fifo_submit(&svga_card.fifo, SVGA_CMD_RECT_FILL, args, 5);
}

bool svga_copy(uint32_t sx, uint32_t sy, uint32_t dx, uint32_t dy, uint32_t w,
               uint32_t h) {
  if (!svga_card.ready || !w || !h || !(svga_card.caps & SVGA_CAP_RECT_COPY))
    return false;
  uint32_t args[] = {sx, sy, dx, dy, w, h};
  return svga_fifo_submit(&svga_card.fifo, SVGA_CMD_RECT_COPY, args, 6);
}
