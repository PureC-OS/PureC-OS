// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 *
 * Буферы с пикселями и их номера.
 * Номер (handle) живёт внутри одного открытого файла, чужой процесс им
 * воспользоваться не может. Чтобы поделиться буфером, его превращают в fd
 * (PRIME), а fd отдают через unix-сокет.
 */
#include "drm_internal.h"
#include <kernel/process/fdtable.h>
#include <kernel/process/ofd.h>
#include <lib/string.h>
#include <mm/kmalloc.h>
#include <mm/pmm.h>
#include <mm/shm.h>
#include <uapi/kernel/errno.h>

#define PITCH_ALIGN 64U
#define MAP_HANDLE_SHIFT 32

static int32_t buffer_wrap(int32_t shm, uint64_t size, struct drm_buffer **out) {
  struct drm_buffer *buffer = kzalloc(sizeof(*buffer));
  if (!buffer) {
    shm_unref(shm);
    return -KERR_NOMEM;
  }
  buffer->refs = 1;
  buffer->shm = shm;
  buffer->size = size;
  *out = buffer;
  return 0;
}

int32_t drm_buffer_create(uint64_t size, struct drm_buffer **out) {
  int32_t shm = shm_create(size, false);
  return shm < 0 ? shm : buffer_wrap(shm, size, out);
}

void drm_buffer_put(struct drm_buffer *buffer) {
  if (--buffer->refs)
    return;
  shm_unref(buffer->shm);
  kfree(buffer);
}

struct drm_buffer *drm_handle_get(struct drm_file *file, uint32_t handle) {
  return handle && handle <= file->handle_capacity ? file->handles[handle - 1]
                                                   : 0;
}

/* Ссылка на buffer переходит таблице. */
int32_t drm_handle_add(struct drm_file *file, struct drm_buffer *buffer,
                       uint32_t *handle) {
  uint32_t slot = 0;
  while (slot < file->handle_capacity && file->handles[slot])
    slot++;
  if (slot == file->handle_capacity) {
    uint32_t capacity = slot ? slot * 2 : 16;
    struct drm_buffer **grown = krealloc(file->handles, capacity * sizeof(*grown));
    if (!grown)
      return -KERR_NOMEM;
    memset(grown + slot, 0, (capacity - slot) * sizeof(*grown));
    file->handles = grown;
    file->handle_capacity = capacity;
  }
  file->handles[slot] = buffer;
  *handle = slot + 1;
  return 0;
}

int32_t drm_handle_close(struct drm_file *file, uint32_t handle) {
  struct drm_buffer *buffer = drm_handle_get(file, handle);
  if (!buffer)
    return -KERR_INVAL;
  file->handles[handle - 1] = 0;
  drm_buffer_put(buffer);
  return 0;
}

int32_t drm_ioctl_create_dumb(struct drm_file *file, void *data) {
  struct drm_mode_create_dumb *request = data;
  if (!request->width || !request->height || request->width > DRM_MAX_SIDE ||
      request->height > DRM_MAX_SIDE || request->bpp != 32 || request->flags)
    return -KERR_INVAL;
  uint32_t pitch =
      (request->width * 4U + PITCH_ALIGN - 1) & ~(PITCH_ALIGN - 1);
  uint64_t size = ((uint64_t)pitch * request->height + PMM_PAGE_SIZE - 1) &
                  ~(PMM_PAGE_SIZE - 1);
  struct drm_buffer *buffer;
  int32_t status = drm_buffer_create(size, &buffer);
  if (status < 0)
    return status;
  status = drm_handle_add(file, buffer, &request->handle);
  if (status < 0) {
    drm_buffer_put(buffer);
    return status;
  }
  request->pitch = pitch;
  request->size = size;
  return 0;
}

/* Настоящего смещения у буфера нет, отдаём выдуманное: в старших битах номер
 * буфера. Его потом вернёт mmap(), и мы поймём, о чём речь. */
int32_t drm_ioctl_map_dumb(struct drm_file *file, void *data) {
  struct drm_mode_map_dumb *request = data;
  if (!drm_handle_get(file, request->handle))
    return -KERR_NOENT;
  request->offset = (uint64_t)request->handle << MAP_HANDLE_SHIFT;
  return 0;
}

int32_t drm_buffer_map(void *state, uint64_t offset, uint64_t length,
                       int32_t *shm, uint64_t *page) {
  struct drm_file *file = state;
  uint64_t inside = (uint32_t)offset;
  MUTEX_SCOPE(&file->device->lock);
  struct drm_buffer *buffer =
      drm_handle_get(file, (uint32_t)(offset >> MAP_HANDLE_SHIFT));
  if (!buffer || inside >= buffer->size || length > buffer->size - inside)
    return -KERR_INVAL;
  shm_ref(buffer->shm);
  *shm = buffer->shm;
  *page = inside / PMM_PAGE_SIZE;
  return 0;
}

int32_t drm_ioctl_destroy_dumb(struct drm_file *file, void *data) {
  return drm_handle_close(file, ((struct drm_mode_destroy_dumb *)data)->handle);
}

int32_t drm_ioctl_gem_close(struct drm_file *file, void *data) {
  return drm_handle_close(file, ((struct drm_gem_close *)data)->handle);
}

int32_t drm_ioctl_prime_export(struct drm_file *file, void *data) {
  struct drm_prime_handle *request = data;
  if (request->flags & ~(uint32_t)(DRM_CLOEXEC | DRM_RDWR))
    return -KERR_INVAL;
  mutex_lock(&file->device->lock);
  struct drm_buffer *buffer = drm_handle_get(file, request->handle);
  int32_t shm = buffer ? buffer->shm : -1;
  if (buffer)
    shm_ref(shm);
  mutex_unlock(&file->device->lock);
  if (!buffer)
    return -KERR_NOENT;
  int32_t fd = fd_install_shm(shm, request->flags & DRM_CLOEXEC);
  if (fd < 0)
    return fd;
  request->fd = fd;
  return 0;
}

int32_t drm_ioctl_prime_import(struct drm_file *file, void *data) {
  struct drm_prime_handle *request = data;
  int32_t object = fd_object(request->fd);
  int32_t shm = object < 0 ? -1 : ofd_shm_id(object);
  if (shm < 0)
    return -KERR_BADF;
  MUTEX_SCOPE(&file->device->lock);
  /* Один и тот же буфер обязан получить один и тот же номер, на это
   * рассчитывает Mesa. */
  for (uint32_t slot = 0; slot < file->handle_capacity; slot++)
    if (file->handles[slot] && file->handles[slot]->shm == shm) {
      request->handle = slot + 1;
      return 0;
    }
  uint64_t size = shm_size(shm);
  if (!size)
    return -KERR_INVAL;
  shm_ref(shm);
  struct drm_buffer *buffer;
  int32_t status = buffer_wrap(shm, size, &buffer);
  if (status < 0)
    return status;
  status = drm_handle_add(file, buffer, &request->handle);
  if (status < 0)
    drm_buffer_put(buffer);
  return status;
}
