// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 *
 * Режимы: что за экран подключён, какие размеры умеет и какой включить.
 * Списки программа забирает в два захода: сначала спрашивает, сколько их,
 * потом приходит с памятью нужного размера. Так устроен весь KMS.
 */
#include "drm_internal.h"
#include <kernel/diagnostics/klog.h>
#include <kernel/process/process.h>
#include <kernel/syscall/sys/common.h>
#include <lib/format.h>
#include <lib/string.h>
#include <mm/kmalloc.h>
#include <uapi/kernel/errno.h>

/* Невидимые поля вокруг картинки. Экран у нас цифровой, числа ни на что не
 * влияют, но программы считают по ним частоту. */
#define HORIZONTAL_BLANK 160U
#define VERTICAL_BLANK 40U

static bool same(struct drm_size a, struct drm_size b) {
  return a.width == b.width && a.height == b.height;
}

static void describe(struct drm_size size, bool preferred,
                     struct drm_mode_modeinfo *out) {
  memset(out, 0, sizeof(*out));
  out->hdisplay = (uint16_t)size.width;
  out->hsync_start = (uint16_t)(size.width + 48);
  out->hsync_end = (uint16_t)(size.width + 80);
  out->htotal = (uint16_t)(size.width + HORIZONTAL_BLANK);
  out->vdisplay = (uint16_t)size.height;
  out->vsync_start = (uint16_t)(size.height + 3);
  out->vsync_end = (uint16_t)(size.height + 8);
  out->vtotal = (uint16_t)(size.height + VERTICAL_BLANK);
  out->clock = (uint32_t)out->htotal * out->vtotal * DRM_REFRESH_HZ / 1000U;
  out->vrefresh = DRM_REFRESH_HZ;
  out->type = DRM_MODE_TYPE_DRIVER | (preferred ? DRM_MODE_TYPE_PREFERRED : 0);
  kformat(out->name, sizeof(out->name), "%ux%u", size.width, size.height);
}

/* Отдать список: count на входе это место у программы, на выходе сколько есть.
 * Не влезло, значит не пишем ничего, она придёт ещё раз. */
static int32_t give_ids(uint64_t address, uint32_t *count, const uint32_t *ids,
                        uint32_t available) {
  if (*count >= available && available) {
    uint32_t *out = (uint32_t *)(uintptr_t)address;
    if (!writable(out, (uint64_t)available * sizeof(*out)))
      return -KERR_FAULT;
    memcpy(out, ids, available * sizeof(*out));
  }
  *count = available;
  return 0;
}

int32_t drm_ioctl_resources(struct drm_file *file, void *data) {
  struct drm_mode_card_res *request = data;
  const uint32_t crtc = DRM_ID_CRTC, encoder = DRM_ID_ENCODER,
                 connector = DRM_ID_CONNECTOR;
  mutex_lock(&file->device->lock);
  uint32_t mine = 0;
  for (const struct drm_framebuffer *item = file->device->framebuffers; item;
       item = item->next)
    mine += item->owner == file;
  uint32_t *ids = mine ? kmalloc(mine * sizeof(*ids)) : 0;
  uint32_t filled = 0;
  for (const struct drm_framebuffer *item = file->device->framebuffers;
       ids && item; item = item->next)
    if (item->owner == file)
      ids[filled++] = item->id;
  mutex_unlock(&file->device->lock);
  if (mine && !ids)
    return -KERR_NOMEM;
  int32_t status =
      give_ids(request->framebuffers, &request->framebuffer_count, ids, mine);
  kfree(ids);
  if (status < 0)
    return status;
  request->min_width = request->min_height = 1;
  request->max_width = request->max_height = DRM_MAX_SIDE;
  status = give_ids(request->crtcs, &request->crtc_count, &crtc, 1);
  if (!status)
    status = give_ids(request->encoders, &request->encoder_count, &encoder, 1);
  if (!status)
    status =
        give_ids(request->connectors, &request->connector_count, &connector, 1);
  return status;
}

int32_t drm_ioctl_get_encoder(struct drm_file *file, void *data) {
  (void)file;
  struct drm_mode_get_encoder *request = data;
  if (request->encoder_id != DRM_ID_ENCODER)
    return -KERR_NOENT;
  request->encoder_type = DRM_MODE_ENCODER_VIRTUAL;
  request->crtc_id = DRM_ID_CRTC;
  request->possible_crtcs = 1;
  request->possible_clones = 0;
  return 0;
}

int32_t drm_ioctl_get_connector(struct drm_file *file, void *data) {
  struct drm_mode_get_connector *request = data;
  const struct drm_driver *driver = file->device->driver;
  if (request->connector_id != DRM_ID_CONNECTOR)
    return -KERR_NOENT;
  struct drm_size now = driver->current(), size;
  /* Первым всегда идёт нынешний режим, он же предпочтительный. */
  uint32_t count = 1;
  for (uint32_t index = 0; driver->mode(index, &size); index++)
    count += !same(size, now);
  if (request->mode_count >= count) {
    struct drm_mode_modeinfo *out =
        (struct drm_mode_modeinfo *)(uintptr_t)request->modes;
    if (!writable(out, (uint64_t)count * sizeof(*out)))
      return -KERR_FAULT;
    describe(now, true, out++);
    for (uint32_t index = 0; driver->mode(index, &size); index++)
      if (!same(size, now))
        describe(size, false, out++);
  }
  request->mode_count = count;
  const uint32_t encoder = DRM_ID_ENCODER;
  int32_t status =
      give_ids(request->encoders, &request->encoder_count, &encoder, 1);
  request->property_count = 0;
  request->encoder_id = DRM_ID_ENCODER;
  request->connector_type = DRM_MODE_CONNECTOR_VIRTUAL;
  request->connector_type_id = 1;
  request->connection = DRM_MODE_CONNECTED;
  request->width_mm = request->height_mm = 0; /* размера в мм не знаем */
  request->subpixel = DRM_MODE_SUBPIXEL_UNKNOWN;
  return status;
}

int32_t drm_ioctl_get_crtc(struct drm_file *file, void *data) {
  struct drm_mode_crtc *request = data;
  struct drm_device *device = file->device;
  if (request->crtc_id != DRM_ID_CRTC)
    return -KERR_NOENT;
  request->framebuffer_id = device->scanout ? device->scanout->id : 0;
  request->x = device->scanout_x;
  request->y = device->scanout_y;
  request->gamma_size = 0;
  request->mode_valid = 1;
  describe(device->driver->current(), true, &request->mode);
  return 0;
}

/* Вернуть экран консоли таким, каким взяли. */
void drm_screen_release(struct drm_device *device) {
  if (!device->owner_pid)
    return;
  if (!same(device->original, device->driver->current()))
    (void)device->driver->set_mode(device->original);
  device->driver->release(device->owner_pid);
  klogf(KLOG_INFO, "drm: pid %u gave the screen back", device->owner_pid);
  device->owner_pid = 0;
  device->scanout = 0;
}

static int32_t set_crtc(struct drm_file *file,
                        const struct drm_mode_crtc *request) {
  struct drm_device *device = file->device;
  if (device->master != file)
    return -KERR_ACCES;
  if (request->crtc_id != DRM_ID_CRTC)
    return -KERR_NOENT;
  if (!request->mode_valid || !request->framebuffer_id) {
    drm_screen_release(device);
    return 0;
  }
  /* -1 значит "картинку оставь, поменяй только режим". */
  struct drm_framebuffer *framebuffer =
      request->framebuffer_id == UINT32_MAX
          ? device->scanout
          : drm_framebuffer_find(device, request->framebuffer_id);
  if (!framebuffer)
    return -KERR_NOENT;
  struct drm_size size = {request->mode.hdisplay, request->mode.vdisplay};
  if (!size.width || !size.height || request->x > framebuffer->width ||
      request->y > framebuffer->height ||
      size.width > framebuffer->width - request->x ||
      size.height > framebuffer->height - request->y)
    return -KERR_INVAL;
  if (!device->owner_pid) {
    uint32_t pid = (uint32_t)process_current_pid();
    int32_t status = device->driver->acquire(pid);
    if (status < 0)
      return status; /* экран занят столом или другой программой */
    device->owner_pid = pid;
    device->original = device->driver->current();
    klogf(KLOG_INFO, "drm: pid %u took the screen", pid);
  }
  if (!same(size, device->driver->current()) &&
      (!device->driver->set_mode(size) ||
       !same(size, device->driver->current())))
    return -KERR_INVAL;
  device->scanout = framebuffer;
  device->scanout_x = request->x;
  device->scanout_y = request->y;
  drm_present(device, 0);
  return 0;
}

int32_t drm_ioctl_set_crtc(struct drm_file *file, void *data) {
  const struct drm_mode_crtc *request = data;
  if (request->mode_valid && request->framebuffer_id) {
    const uint32_t *connectors =
        (const uint32_t *)(uintptr_t)request->connectors;
    if (request->connector_count != 1 ||
        !readable(connectors, sizeof(*connectors)) ||
        *connectors != DRM_ID_CONNECTOR)
      return -KERR_INVAL;
  }
  MUTEX_SCOPE(&file->device->lock);
  return set_crtc(file, request);
}
