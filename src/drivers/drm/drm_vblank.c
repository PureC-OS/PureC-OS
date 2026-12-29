// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 *
 * Смена кадра и события о ней.
 * Настоящего прерывания "экран дорисован" у нас нет, поэтому часы тикают
 * программно, 60 раз в секунду. Врать приходится, иначе композитор, который
 * ждёт событие перед следующим кадром, сожрёт процессор целиком.
 */
#include "drm_internal.h"
#include <drivers/interrupts/timer.h>
#include <kernel/process/scheduler.h>
#include <kernel/process/signal.h>
#include <lib/string.h>
#include <mm/kmalloc.h>
#include <uapi/kernel/errno.h>
#include <uapi/kernel/fd.h>

#define VBLANK_THREAD_PRIORITY 3
#define VBLANK_WAIT_MAX_MS 3000U

static uint64_t sequence_now(void) {
  return timer_ticks() * DRM_REFRESH_HZ / 1000U;
}

/* Первая миллисекунда кадра sequence, с округлением вверх. */
static uint64_t sequence_time(uint64_t sequence) {
  return (sequence * 1000U + DRM_REFRESH_HZ - 1) / DRM_REFRESH_HZ;
}

static void sleep_until(uint64_t when) {
  uint64_t now = timer_ticks();
  if (when > now)
    scheduler_sleep((uint32_t)(when - now));
}

static void event_append(struct drm_file *file, struct drm_pending_event *event) {
  struct drm_pending_event **tail = &file->events;
  while (*tail)
    tail = &(*tail)->next;
  *tail = event;
  file->generation++;
}

static void flip_complete(struct drm_device *device) {
  uint64_t now = timer_ticks();
  uint64_t flags = spin_lock_irqsave(&device->event_lock);
  struct drm_pending_event *event = device->flip;
  if (event) {
    event->event.sequence = (uint32_t)device->flip_sequence;
    event->event.seconds = (uint32_t)(now / 1000U);
    event->event.microseconds = (uint32_t)(now % 1000U) * 1000U;
    event_append(device->flip_file, event);
    /* Будим под замком: отпустим раньше, и файл могут закрыть до побудки. */
    wait_queue_wake_all(&device->flip_file->waiters);
    device->flip = 0;
    device->flip_file = 0;
  }
  spin_unlock_irqrestore(&device->event_lock, flags);
}

static void vblank_thread(void *argument) {
  struct drm_device *device = argument;
  for (;;) {
    struct wait_entry entry;
    wait_entry_init(&entry);
    wait_queue_add(&device->flip_queue, &entry);
    uint64_t flags = spin_lock_irqsave(&device->event_lock);
    bool waiting = device->flip != 0;
    uint64_t when = sequence_time(device->flip_sequence);
    spin_unlock_irqrestore(&device->event_lock, flags);
    if (!waiting)
      (void)wait_entry_block(&entry, WAIT_FOREVER);
    wait_queue_remove(&device->flip_queue, &entry);
    if (!waiting)
      continue;
    sleep_until(when);
    flip_complete(device);
  }
}

static int32_t vblank_start(struct drm_device *device) {
  if (device->vblank_running)
    return 0;
  int thread = scheduler_create_thread(vblank_thread, device, "drm-vblank",
                                       VBLANK_THREAD_PRIORITY, -1);
  if (thread < 0)
    return -KERR_NOMEM;
  device->vblank_running = true;
  return 0;
}

int32_t drm_ioctl_page_flip(struct drm_file *file, void *data) {
  const struct drm_mode_crtc_page_flip *request = data;
  struct drm_device *device = file->device;
  if (device->master != file)
    return -KERR_ACCES;
  if (request->crtc_id != DRM_ID_CRTC)
    return -KERR_NOENT;
  if ((request->flags & ~(uint32_t)DRM_MODE_PAGE_FLIP_EVENT) || request->reserved)
    return -KERR_INVAL;
  struct drm_framebuffer *framebuffer =
      drm_framebuffer_find(device, request->framebuffer_id);
  if (!framebuffer)
    return -KERR_NOENT;
  /* Листать можно, только когда SETCRTC уже включил экран. */
  if (!device->owner_pid)
    return -KERR_BUSY;
  struct drm_size screen = device->driver->current();
  if (framebuffer->width < screen.width + device->scanout_x ||
      framebuffer->height < screen.height + device->scanout_y)
    return -KERR_INVAL;
  bool want_event = request->flags & DRM_MODE_PAGE_FLIP_EVENT;
  struct drm_pending_event *event = 0;
  if (want_event) {
    int32_t status = vblank_start(device);
    if (status < 0)
      return status;
    event = kzalloc(sizeof(*event));
    if (!event)
      return -KERR_NOMEM;
    event->event.base.type = DRM_EVENT_FLIP_COMPLETE;
    event->event.base.length = sizeof(event->event);
    event->event.user_data = request->user_data;
    event->event.crtc_id = DRM_ID_CRTC;
  }
  uint64_t flags = spin_lock_irqsave(&device->event_lock);
  bool busy = device->flip != 0;
  if (!busy && event) {
    device->flip = event;
    device->flip_file = file;
    device->flip_sequence = sequence_now() + 1;
  }
  spin_unlock_irqrestore(&device->event_lock, flags);
  if (busy) {
    if (event)
      kfree(event);
    return -KERR_BUSY; /* прошлый кадр ещё не показан, не гони */
  }
  device->scanout = framebuffer;
  drm_present(device, 0);
  if (event)
    wait_queue_wake_all(&device->flip_queue);
  return 0;
}

int32_t drm_ioctl_wait_vblank(struct drm_file *file, void *data) {
  (void)file;
  struct drm_wait_vblank *request = data;
  if (request->type & ~DRM_VBLANK_TYPES_MASK)
    return -KERR_INVAL;
  uint64_t now = sequence_now();
  uint64_t target;
  if ((request->type & DRM_VBLANK_TYPES_MASK) == DRM_VBLANK_RELATIVE)
    target = now + request->sequence;
  else /* номер 32-битный и однажды перевернётся, поэтому через разницу */
    target = now + (int32_t)(request->sequence - (uint32_t)now);
  if (target > now && target < now + UINT32_MAX) {
    uint64_t when = sequence_time(target);
    if (when > timer_ticks() + VBLANK_WAIT_MAX_MS)
      return -KERR_BUSY;
    sleep_until(when);
  }
  uint64_t time = timer_ticks();
  request->sequence = (uint32_t)sequence_now();
  request->seconds = (int64_t)(time / 1000U);
  request->microseconds = (int64_t)(time % 1000U) * 1000;
  return 0;
}

/* Файл закрывают: ни одно событие не должно на него больше ссылаться. */
void drm_events_drop(struct drm_file *file) {
  struct drm_device *device = file->device;
  uint64_t flags = spin_lock_irqsave(&device->event_lock);
  struct drm_pending_event *list = file->events;
  file->events = 0;
  if (device->flip_file == file) {
    device->flip->next = list;
    list = device->flip;
    device->flip = 0;
    device->flip_file = 0;
  }
  spin_unlock_irqrestore(&device->event_lock, flags);
  while (list) {
    struct drm_pending_event *next = list->next;
    kfree(list);
    list = next;
  }
}

int32_t drm_file_read(void *state, void *buffer, uint32_t count, bool nonblock) {
  struct drm_file *file = state;
  struct drm_device *device = file->device;
  if (count < sizeof(struct drm_event_vblank))
    return -KERR_INVAL;
  for (;;) {
    struct wait_entry entry;
    wait_entry_init(&entry);
    wait_queue_add(&file->waiters, &entry);
    uint64_t flags = spin_lock_irqsave(&device->event_lock);
    struct drm_pending_event *event = file->events;
    if (event)
      file->events = event->next;
    spin_unlock_irqrestore(&device->event_lock, flags);
    int32_t status = 0;
    if (!event && nonblock)
      status = -KERR_AGAIN;
    else if (!event && signal_pending_current())
      status = -KERR_INTR;
    else if (!event)
      (void)wait_entry_block(&entry, WAIT_FOREVER);
    wait_queue_remove(&file->waiters, &entry);
    if (event) {
      memcpy(buffer, &event->event, sizeof(event->event));
      kfree(event);
      return sizeof(struct drm_event_vblank);
    }
    if (status)
      return status;
  }
}

int32_t drm_file_poll(void *state) {
  struct drm_file *file = state;
  uint64_t flags = spin_lock_irqsave(&file->device->event_lock);
  bool ready = file->events != 0;
  spin_unlock_irqrestore(&file->device->event_lock, flags);
  return ready ? KPOLLIN : 0;
}

void drm_file_poll_register(void *state, struct wait_set *set) {
  wait_set_add(set, &((struct drm_file *)state)->waiters);
}

uint64_t drm_file_generation(void *state) {
  return __atomic_load_n(&((struct drm_file *)state)->generation,
                         __ATOMIC_ACQUIRE);
}
