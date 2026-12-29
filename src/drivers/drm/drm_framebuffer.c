// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 *
 * Фреймбуферы и показ кадра.
 * Фреймбуфер это "вот буфер, читай его как картинку такого-то размера".
 * Показ пока честная копия на экран: так умеет любая карта.
 */
#include "drm_internal.h"
#include <kernel/syscall/sys/common.h>
#include <lib/string.h>
#include <mm/kmalloc.h>
#include <mm/pmm.h>
#include <mm/shm.h>
#include <uapi/kernel/errno.h>

#define CLIP_COUNT_MAX 256U

struct drm_framebuffer *drm_framebuffer_find(struct drm_device *device,
                                             uint32_t id) {
  struct drm_framebuffer *item = device->framebuffers;
  while (item && item->id != id)
    item = item->next;
  return item;
}

void drm_framebuffer_remove(struct drm_device *device,
                            struct drm_framebuffer *framebuffer) {
  struct drm_framebuffer **link = &device->framebuffers;
  while (*link != framebuffer)
    link = &(*link)->next;
  *link = framebuffer->next;
  if (device->scanout == framebuffer)
    device->scanout = 0; /* картинка на экране останется, она уже скопирована */
  drm_buffer_put(framebuffer->buffer);
  kfree(framebuffer);
}

static uint32_t least(uint32_t a, uint32_t b) { return a < b ? a : b; }

/* Копирует кусок строки. Страницы буфера в памяти лежат вразброс, поэтому идём
 * от страницы к странице. Программа могла обрезать буфер через его fd, тогда
 * страницы нет и на экран уходит пустота, а не паника. */
static void copy_row(const struct drm_driver *driver, int32_t shm,
                     uint64_t position, uint32_t x, uint32_t y, uint32_t count) {
  while (count) {
    uint32_t inside = (uint32_t)(position % PMM_PAGE_SIZE);
    uint32_t chunk = least(count, (uint32_t)(PMM_PAGE_SIZE - inside) / 4U);
    uint64_t physical = shm_page(shm, position / PMM_PAGE_SIZE);
    if (!physical)
      return;
    const uint8_t *page = pmm_physical_to_virtual(physical);
    driver->write(x, y, (const uint32_t *)(page + inside), chunk);
    pmm_free_page(physical); /* только ссылка, которую взял shm_page() */
    position += (uint64_t)chunk * 4U;
    x += chunk;
    count -= chunk;
  }
}

/* area в координатах экрана, 0 значит "весь". */
void drm_present(struct drm_device *device, const struct drm_rect *area) {
  const struct drm_framebuffer *source = device->scanout;
  if (!source || !device->owner_pid)
    return;
  struct drm_size screen = device->driver->current();
  uint32_t right = least(screen.width, source->width - device->scanout_x);
  uint32_t bottom = least(screen.height, source->height - device->scanout_y);
  struct drm_rect rect = {0, 0, right, bottom};
  if (area) {
    if (area->x >= right || area->y >= bottom)
      return;
    rect.x = area->x;
    rect.y = area->y;
    rect.width = least(area->width, right - area->x);
    rect.height = least(area->height, bottom - area->y);
  }
  if (!rect.width || !rect.height)
    return;
  for (uint32_t row = 0; row < rect.height; row++) {
    uint32_t y = rect.y + row;
    uint64_t position =
        source->offset +
        (uint64_t)(y + device->scanout_y) * source->pitch +
        (uint64_t)(rect.x + device->scanout_x) * 4U;
    copy_row(device->driver, source->buffer->shm, position, rect.x, y,
             rect.width);
  }
  device->driver->flush(&rect);
}

int32_t drm_ioctl_add_fb2(struct drm_file *file, void *data) {
  struct drm_mode_fb_cmd2 *request = data;
  struct drm_device *device = file->device;
  if (request->format != DRM_FORMAT_XRGB8888 &&
      request->format != DRM_FORMAT_ARGB8888)
    return -KERR_INVAL;
  if (!request->width || !request->height || request->flags ||
      request->width > DRM_MAX_SIDE || request->height > DRM_MAX_SIDE)
    return -KERR_INVAL;
  uint32_t pitch = request->pitches[0], offset = request->offsets[0];
  if (pitch < request->width * 4U || pitch % 4U || offset % 4U)
    return -KERR_INVAL;
  struct drm_buffer *buffer = drm_handle_get(file, request->handles[0]);
  if (!buffer)
    return -KERR_NOENT;
  if ((uint64_t)pitch * request->height + offset > buffer->size)
    return -KERR_INVAL;
  struct drm_framebuffer *framebuffer = kzalloc(sizeof(*framebuffer));
  if (!framebuffer)
    return -KERR_NOMEM;
  buffer->refs++;
  *framebuffer = (struct drm_framebuffer){.id = device->next_framebuffer++,
                                          .owner = file,
                                          .buffer = buffer,
                                          .width = request->width,
                                          .height = request->height,
                                          .pitch = pitch,
                                          .offset = offset,
                                          .format = request->format,
                                          .next = device->framebuffers};
  device->framebuffers = framebuffer;
  request->framebuffer_id = framebuffer->id;
  return 0;
}

int32_t drm_ioctl_add_fb(struct drm_file *file, void *data) {
  struct drm_mode_fb_cmd *request = data;
  if (request->bpp != 32 || (request->depth != 24 && request->depth != 32))
    return -KERR_INVAL;
  struct drm_mode_fb_cmd2 full = {
      .width = request->width,
      .height = request->height,
      .format = request->depth == 32 ? DRM_FORMAT_ARGB8888 : DRM_FORMAT_XRGB8888,
      .handles = {request->handle},
      .pitches = {request->pitch}};
  int32_t status = drm_ioctl_add_fb2(file, &full);
  request->framebuffer_id = full.framebuffer_id;
  return status;
}

int32_t drm_ioctl_remove_fb(struct drm_file *file, void *data) {
  struct drm_framebuffer *framebuffer =
      drm_framebuffer_find(file->device, *(uint32_t *)data);
  if (!framebuffer || framebuffer->owner != file)
    return -KERR_NOENT;
  drm_framebuffer_remove(file->device, framebuffer);
  return 0;
}

static void present_clip(struct drm_device *device, struct drm_clip_rect clip) {
  uint32_t shift_x = device->scanout_x, shift_y = device->scanout_y;
  if (clip.x2 <= shift_x || clip.y2 <= shift_y || clip.x2 <= clip.x1 ||
      clip.y2 <= clip.y1)
    return;
  uint32_t left = clip.x1 > shift_x ? clip.x1 - shift_x : 0;
  uint32_t top = clip.y1 > shift_y ? clip.y1 - shift_y : 0;
  struct drm_rect area = {left, top, clip.x2 - shift_x - left,
                          clip.y2 - shift_y - top};
  drm_present(device, &area);
}

int32_t drm_ioctl_dirty_fb(struct drm_file *file, void *data) {
  const struct drm_mode_fb_dirty_cmd *request = data;
  struct drm_device *device = file->device;
  if (request->clip_count > CLIP_COUNT_MAX)
    return -KERR_INVAL;
  struct drm_clip_rect *clips = 0;
  if (request->clip_count) {
    const void *user = (const void *)(uintptr_t)request->clips;
    uint64_t size = (uint64_t)request->clip_count * sizeof(*clips);
    if (!readable(user, size))
      return -KERR_FAULT;
    clips = kmemdup(user, size);
    if (!clips)
      return -KERR_NOMEM;
  }
  mutex_lock(&device->lock);
  struct drm_framebuffer *framebuffer =
      drm_framebuffer_find(device, request->framebuffer_id);
  bool visible = framebuffer && framebuffer == device->scanout;
  if (visible && !clips)
    drm_present(device, 0);
  for (uint32_t index = 0; visible && index < request->clip_count; index++)
    present_clip(device, clips[index]);
  mutex_unlock(&device->lock);
  kfree(clips);
  return framebuffer ? 0 : -KERR_NOENT;
}
