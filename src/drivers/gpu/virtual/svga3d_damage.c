// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 *
 * VMware SVGA 3D: что изменилось на экране.
 * Копим один общий прямоугольник. Рисует тот, кто первым взял render_busy,
 * остальные только расширяют прямоугольник и уходят.
 */
#include "svga3d.h"
#include "svga3d_internal.h"
#include <kernel/sync/spinlock.h>

static spinlock_t lock = SPINLOCK_INIT;
static volatile bool render_busy;
static bool pending;
static uint32_t left, top, right, bottom;
static void (*frame_request)(uint32_t x, uint32_t y, uint32_t w, uint32_t h);

static bool is_pending(void) {
  return __atomic_load_n(&pending, __ATOMIC_SEQ_CST);
}

static void set_pending(bool value) {
  __atomic_store_n(&pending, value, __ATOMIC_SEQ_CST);
}

bool svga3d_damage_take(struct svga3d_rect *out) {
  uint64_t flags = spin_lock_irqsave(&lock);
  bool have = pending;
  if (have) {
    *out = (struct svga3d_rect){left, top, right - left, bottom - top};
    set_pending(false);
  }
  spin_unlock_irqrestore(&lock, flags);
  return have;
}

void svga3d_damage_drop(void) {
  uint64_t flags = spin_lock_irqsave(&lock);
  set_pending(false);
  spin_unlock_irqrestore(&lock, flags);
}

static void damage_add(uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
  uint64_t flags = spin_lock_irqsave(&lock);
  if (!pending) {
    left = x;
    top = y;
    right = x + w;
    bottom = y + h;
  } else {
    left = x < left ? x : left;
    top = y < top ? y : top;
    right = x + w > right ? x + w : right;
    bottom = y + h > bottom ? y + h : bottom;
  }
  set_pending(true);
  spin_unlock_irqrestore(&lock, flags);
}

/* Без шейдеров: залить кусок в screen target и показать. */
static void present_plain(void) {
  struct svga3d_rect dirty;
  if (!svga3d_damage_take(&dirty))
    return;
  svga3d_surface_upload(svga3d.front_sid, dirty.x, dirty.y, dirty.w, dirty.h);
  svga3d_screen_update(dirty.x, dirty.y, dirty.w, dirty.h);
  svga3d_cmdbuf_flush(false);
  if (svga3d.failed)
    svga3d_fail_to_legacy();
}

void svga3d_flush(void) {
  if (!svga3d.active)
    return;
  if (svga3d.dx && frame_request) {
    frame_request(0, 0, 0, 0);
    return;
  }
  /* Проверяем ещё раз уже после того, как отпустили render_busy: кто-то мог
   * добавить кусок, увидеть занято и уйти. Раньше такой кусок терялся, и за
   * окном при перетаскивании оставались следы. */
  while (svga3d.active && is_pending()) {
    if (__atomic_test_and_set(&render_busy, __ATOMIC_SEQ_CST))
      return;
    while (svga3d.active && is_pending()) {
      if (svga3d.dx)
        svga3d_frame_present();
      else
        present_plain();
    }
    __atomic_clear(&render_busy, __ATOMIC_SEQ_CST);
  }
}

void svga3d_front_dirty(uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
  if (!svga3d.active || !w || !h || x >= svga3d.width || y >= svga3d.height)
    return;
  if (w > svga3d.width - x)
    w = svga3d.width - x;
  if (h > svga3d.height - y)
    h = svga3d.height - y;
  damage_add(x, y, w, h);
  if (svga3d.dx && frame_request)
    frame_request(x, y, w, h);
  else
    svga3d_flush();
}

void svga3d_set_frame_request(void (*fn)(uint32_t, uint32_t, uint32_t,
                                         uint32_t)) {
  frame_request = fn;
}
