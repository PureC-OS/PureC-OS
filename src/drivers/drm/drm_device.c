// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 *
 * /dev/dri/card0: открытие, права и раздача ioctl.
 * Экраном рулит один файл, master. Им становится первый открывший, остальные
 * могут рисовать в свои буферы, но на экран их не пустят.
 */
#include "drm_internal.h"
#include <drivers/chardev.h>
#include <kernel/diagnostics/klog.h>
#include <kernel/process/process.h>
#include <kernel/syscall/sys/common.h>
#include <lib/string.h>
#include <mm/kmalloc.h>
#include <uapi/kernel/errno.h>

#define DRM_DATE "20261229"
#define DRM_BUS_ID "purec:screen"
#define ARGUMENT_MAX 128U

static int32_t give_text(uint64_t address, uint64_t *length, const char *text) {
  uint64_t size = strlen(text);
  uint64_t copy = *length < size ? *length : size;
  if (address && copy) {
    if (!writable((void *)(uintptr_t)address, copy))
      return -KERR_FAULT;
    memcpy((void *)(uintptr_t)address, text, copy);
  }
  *length = size;
  return 0;
}

static int32_t ioctl_version(struct drm_file *file, void *data) {
  struct drm_version *request = data;
  request->major = 1;
  request->minor = 0;
  request->patch = 0;
  int32_t status =
      give_text(request->name, &request->name_length, file->device->driver->name);
  if (!status)
    status = give_text(request->date, &request->date_length, DRM_DATE);
  if (!status)
    status = give_text(request->description, &request->description_length,
                       file->device->driver->description);
  return status;
}

static int32_t ioctl_get_unique(struct drm_file *file, void *data) {
  (void)file;
  struct drm_unique *request = data;
  return give_text(request->unique, &request->length, DRM_BUS_ID);
}

static int32_t ioctl_set_version(struct drm_file *file, void *data) {
  (void)file;
  struct drm_set_version *request = data;
  if (request->interface_major > 1)
    return -KERR_INVAL;
  *request = (struct drm_set_version){1, 4, 1, 0};
  return 0;
}

static int32_t ioctl_get_cap(struct drm_file *file, void *data) {
  (void)file;
  struct drm_get_cap *request = data;
  switch (request->capability) {
  case DRM_CAP_DUMB_BUFFER:
  case DRM_CAP_TIMESTAMP_MONOTONIC:
    request->value = 1;
    return 0;
  case DRM_CAP_DUMB_PREFERRED_DEPTH:
    request->value = 24;
    return 0;
  case DRM_CAP_PRIME:
    request->value = DRM_PRIME_CAP_IMPORT | DRM_PRIME_CAP_EXPORT;
    return 0;
  case DRM_CAP_CURSOR_WIDTH:
  case DRM_CAP_CURSOR_HEIGHT:
    request->value = 64;
    return 0;
  case DRM_CAP_VBLANK_HIGH_CRTC:
  case DRM_CAP_DUMB_PREFER_SHADOW:
  case DRM_CAP_ASYNC_PAGE_FLIP:
  case DRM_CAP_ADDFB2_MODIFIERS:
    request->value = 0;
    return 0;
  default:
    return -KERR_INVAL;
  }
}

static int32_t ioctl_get_magic(struct drm_file *file, void *data) {
  ((struct drm_auth *)data)->magic = file->magic;
  return 0;
}

static int32_t ioctl_auth_magic(struct drm_file *file, void *data) {
  if (file->device->master != file)
    return -KERR_ACCES;
  for (struct drm_file *other = file->device->files; other; other = other->next)
    if (other->magic == ((struct drm_auth *)data)->magic) {
      other->authenticated = true;
      return 0;
    }
  return -KERR_INVAL;
}

static int32_t ioctl_set_master(struct drm_file *file, void *data) {
  (void)data;
  if (file->device->master && file->device->master != file)
    return -KERR_BUSY;
  file->device->master = file;
  file->authenticated = true;
  return 0;
}

static void master_drop(struct drm_file *file) {
  drm_screen_release(file->device);
  file->device->master = 0;
}

static int32_t ioctl_drop_master(struct drm_file *file, void *data) {
  (void)data;
  if (file->device->master != file)
    return -KERR_INVAL;
  master_drop(file);
  return 0;
}

struct command {
  int32_t (*run)(struct drm_file *file, void *data);
  uint16_t size;
  bool unlocked; /* спит или лезет в память программы: замок берёт само */
};

#define COMMAND(number, function, type)                                        \
  [number] = {.run = function, .size = sizeof(type)}
#define COMMAND_UNLOCKED(number, function, type)                               \
  [number] = {.run = function, .size = sizeof(type), .unlocked = true}

static const struct command commands[256] = {
    COMMAND_UNLOCKED(DRM_NR_VERSION, ioctl_version, struct drm_version),
    COMMAND_UNLOCKED(DRM_NR_GET_UNIQUE, ioctl_get_unique, struct drm_unique),
    COMMAND(DRM_NR_GET_MAGIC, ioctl_get_magic, struct drm_auth),
    COMMAND(DRM_NR_SET_VERSION, ioctl_set_version, struct drm_set_version),
    COMMAND(DRM_NR_GEM_CLOSE, drm_ioctl_gem_close, struct drm_gem_close),
    COMMAND(DRM_NR_GET_CAP, ioctl_get_cap, struct drm_get_cap),
    COMMAND(DRM_NR_AUTH_MAGIC, ioctl_auth_magic, struct drm_auth),
    [DRM_NR_SET_MASTER] = {.run = ioctl_set_master},
    [DRM_NR_DROP_MASTER] = {.run = ioctl_drop_master},
    COMMAND_UNLOCKED(DRM_NR_PRIME_HANDLE_TO_FD, drm_ioctl_prime_export, struct drm_prime_handle),
    COMMAND_UNLOCKED(DRM_NR_PRIME_FD_TO_HANDLE, drm_ioctl_prime_import, struct drm_prime_handle),
    COMMAND_UNLOCKED(DRM_NR_WAIT_VBLANK, drm_ioctl_wait_vblank, struct drm_wait_vblank),
    COMMAND_UNLOCKED(DRM_NR_MODE_GETRESOURCES, drm_ioctl_resources, struct drm_mode_card_res),
    COMMAND(DRM_NR_MODE_GETCRTC, drm_ioctl_get_crtc, struct drm_mode_crtc),
    COMMAND_UNLOCKED(DRM_NR_MODE_SETCRTC, drm_ioctl_set_crtc, struct drm_mode_crtc),
    COMMAND(DRM_NR_MODE_GETENCODER, drm_ioctl_get_encoder, struct drm_mode_get_encoder),
    COMMAND_UNLOCKED(DRM_NR_MODE_GETCONNECTOR, drm_ioctl_get_connector, struct drm_mode_get_connector),
    COMMAND(DRM_NR_MODE_ADDFB, drm_ioctl_add_fb, struct drm_mode_fb_cmd),
    COMMAND(DRM_NR_MODE_RMFB, drm_ioctl_remove_fb, uint32_t),
    COMMAND(DRM_NR_MODE_PAGE_FLIP, drm_ioctl_page_flip, struct drm_mode_crtc_page_flip),
    COMMAND_UNLOCKED(DRM_NR_MODE_DIRTYFB, drm_ioctl_dirty_fb, struct drm_mode_fb_dirty_cmd),
    COMMAND(DRM_NR_MODE_CREATE_DUMB, drm_ioctl_create_dumb, struct drm_mode_create_dumb),
    COMMAND(DRM_NR_MODE_MAP_DUMB, drm_ioctl_map_dumb, struct drm_mode_map_dumb),
    COMMAND(DRM_NR_MODE_DESTROY_DUMB, drm_ioctl_destroy_dumb, struct drm_mode_destroy_dumb),
    COMMAND(DRM_NR_MODE_ADDFB2, drm_ioctl_add_fb2, struct drm_mode_fb_cmd2),
};

_Static_assert(sizeof(struct drm_mode_modeinfo) == 68, "Linux ABI");
_Static_assert(sizeof(struct drm_mode_crtc) == 104, "Linux ABI");
_Static_assert(sizeof(struct drm_mode_card_res) == 64, "Linux ABI");
_Static_assert(sizeof(struct drm_mode_get_connector) == 80, "Linux ABI");
_Static_assert(sizeof(struct drm_mode_fb_cmd2) == 104, "Linux ABI");
_Static_assert(sizeof(struct drm_mode_create_dumb) == 32, "Linux ABI");
_Static_assert(sizeof(struct drm_event_vblank) == 32, "Linux ABI");
_Static_assert(sizeof(struct drm_version) == 64, "Linux ABI");

static int32_t drm_file_ioctl(void *state, uint32_t request, uint64_t argument) {
  struct drm_file *file = state;
  const struct command *command = &commands[DRM_IOC_NUMBER(request)];
  if (DRM_IOC_GROUP(request) != DRM_IOCTL_TYPE || !command->run)
    return -KERR_INVAL;
  /* Работаем с копией: программа может менять свою память у нас под носом.
   * Размер бывает чужой версии, лишнее не читаем, недостающее это нули. */
  _Alignas(8) uint8_t data[ARGUMENT_MAX] = {0};
  uint32_t size = DRM_IOC_SIZE(request);
  uint32_t copy = size < command->size ? size : command->size;
  uint32_t direction = DRM_IOC_DIRECTION(request);
  void *user = (void *)(uintptr_t)argument;
  if (copy && (direction & DRM_IOC_WRITE)) {
    if (!readable(user, copy))
      return -KERR_FAULT;
    memcpy(data, user, copy);
  }
  if (copy && (direction & DRM_IOC_READ) && !writable(user, copy))
    return -KERR_FAULT;
  if (!command->unlocked)
    mutex_lock(&file->device->lock);
  int32_t status = command->run(file, data);
  if (!command->unlocked)
    mutex_unlock(&file->device->lock);
  if (status >= 0 && copy && (direction & DRM_IOC_READ))
    memcpy(user, data, copy);
  return status;
}

static int32_t drm_file_open(void *context, void **out) {
  struct drm_device *device = context;
  struct drm_file *file = kzalloc(sizeof(*file));
  if (!file)
    return -KERR_NOMEM;
  file->device = device;
  MUTEX_SCOPE(&device->lock);
  file->magic = ++device->next_magic;
  file->next = device->files;
  device->files = file;
  if (!device->master) {
    device->master = file;
    file->authenticated = true;
  }
  *out = file;
  return 0;
}

static void drm_file_release(void *state) {
  struct drm_file *file = state;
  struct drm_device *device = file->device;
  drm_events_drop(file);
  mutex_lock(&device->lock);
  if (device->master == file)
    master_drop(file);
  for (struct drm_framebuffer *item = device->framebuffers, *next; item;
       item = next) {
    next = item->next;
    if (item->owner == file)
      drm_framebuffer_remove(device, item);
  }
  struct drm_file **link = &device->files;
  while (*link != file)
    link = &(*link)->next;
  *link = file->next;
  mutex_unlock(&device->lock);
  for (uint32_t handle = 1; handle <= file->handle_capacity; handle++)
    if (drm_handle_get(file, handle))
      (void)drm_handle_close(file, handle);
  kfree(file->handles);
  kfree(file);
}

static const struct chardev_ops file_ops = {
    .open = drm_file_open,
    .release = drm_file_release,
    .ioctl = drm_file_ioctl,
    .read = drm_file_read,
    .poll = drm_file_poll,
    .poll_register = drm_file_poll_register,
    .generation = drm_file_generation,
    .map = drm_buffer_map,
};

bool drm_register(const struct drm_driver *driver) {
  struct drm_device *device = kzalloc(sizeof(*device));
  struct chardev *node = kzalloc(sizeof(*node));
  if (!device || !node) {
    kfree(device);
    kfree(node);
    return false;
  }
  device->driver = driver;
  device->next_framebuffer = DRM_ID_FIRST_FRAMEBUFFER;
  wait_queue_init(&device->flip_queue);
  wait_queue_init(&device->readers);
  *node = (struct chardev){.path = "dri/card0",
                           .capability = PROCESS_CAP_DISPLAY,
                           .ops = &file_ops,
                           .context = device};
  chardev_register(node);
  struct drm_size size = driver->current();
  klogf(KLOG_OK, "drm: %s, %ux%u", driver->description, size.width, size.height);
  return true;
}
