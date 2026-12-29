// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 *
 * Внутренности DRM, драйверам сюда нельзя.
 * Экран один, поэтому crtc, encoder и connector тоже по одному и с вечными
 * номерами. Второй монитор появится вместе с драйвером, который его умеет.
 */
#pragma once
#include <drivers/drm.h>
#include <kernel/sync/mutex.h>
#include <kernel/sync/spinlock.h>
#include <kernel/sync/waitqueue.h>
#include <uapi/drivers/drm.h>

#define DRM_ID_CRTC 1U
#define DRM_ID_ENCODER 2U
#define DRM_ID_CONNECTOR 3U
#define DRM_ID_FIRST_FRAMEBUFFER 16U

#define DRM_REFRESH_HZ 60U
#define DRM_MAX_SIDE 8192U

/* Буфер это shm-объект: страницы, mmap и передача через сокет уже готовы. */
struct drm_buffer {
  uint32_t refs;
  int32_t shm;
  uint64_t size;
};

struct drm_file;

struct drm_framebuffer {
  uint32_t id;
  struct drm_file *owner;
  struct drm_buffer *buffer;
  uint32_t width;
  uint32_t height;
  uint32_t pitch;
  uint32_t offset;
  uint32_t format;
  struct drm_framebuffer *next;
};

struct drm_pending_event {
  struct drm_event_vblank event;
  struct drm_pending_event *next;
};

/* Одно открытие /dev/dri/card0. */
struct drm_file {
  struct drm_device *device;
  uint32_t magic;
  bool authenticated;
  struct drm_buffer **handles; /* номер в таблице + 1 */
  uint32_t handle_capacity;
  struct drm_pending_event *events; /* уже случились, ждут read() */
  uint64_t generation;
  struct drm_file *next;
};

struct drm_device {
  const struct drm_driver *driver;
  /* Всё, кроме событий. Под этим замком нельзя трогать память программы и
   * таблицу дескрипторов: им нужен замок процессов, а умирающий процесс держит
   * его, когда закрывает нас. Получится вечная обнимашка. */
  mutex_t lock;
  struct drm_file *files;
  struct drm_file *master;
  uint32_t next_magic;
  uint32_t next_framebuffer;
  struct drm_framebuffer *framebuffers;
  struct drm_framebuffer *scanout; /* что сейчас на экране */
  uint32_t scanout_x;
  uint32_t scanout_y;
  uint32_t owner_pid; /* 0, пока экран у консоли */
  struct drm_size original;

  spinlock_t event_lock; /* events у файлов и flip */
  struct drm_pending_event *flip;
  struct drm_file *flip_file;
  uint64_t flip_sequence;
  struct wait_queue flip_queue; /* будит drm-vblank */
  struct wait_queue readers;    /* будит программы */
  bool vblank_running;
};

/* drm_buffer.c */
int32_t drm_buffer_create(uint64_t size, struct drm_buffer **out);
void drm_buffer_put(struct drm_buffer *buffer);
struct drm_buffer *drm_handle_get(struct drm_file *file, uint32_t handle);
int32_t drm_handle_add(struct drm_file *file, struct drm_buffer *buffer,
                       uint32_t *handle);
int32_t drm_handle_close(struct drm_file *file, uint32_t handle);

/* Команды с пометкой "замок сам" зовутся без device->lock. */
int32_t drm_ioctl_create_dumb(struct drm_file *file, void *data);
int32_t drm_ioctl_map_dumb(struct drm_file *file, void *data);
int32_t drm_ioctl_destroy_dumb(struct drm_file *file, void *data);
int32_t drm_ioctl_gem_close(struct drm_file *file, void *data);
/* замок сам */
int32_t drm_ioctl_prime_export(struct drm_file *file, void *data);
int32_t drm_ioctl_prime_import(struct drm_file *file, void *data);
int32_t drm_buffer_map(void *file, uint64_t offset, uint64_t length,
                       int32_t *shm, uint64_t *page);

/* drm_mode.c */
/* замок сам */
int32_t drm_ioctl_resources(struct drm_file *file, void *data);
int32_t drm_ioctl_set_crtc(struct drm_file *file, void *data);
int32_t drm_ioctl_get_connector(struct drm_file *file, void *data);
int32_t drm_ioctl_get_crtc(struct drm_file *file, void *data);
int32_t drm_ioctl_get_encoder(struct drm_file *file, void *data);
void drm_screen_release(struct drm_device *device);

/* drm_framebuffer.c */
struct drm_framebuffer *drm_framebuffer_find(struct drm_device *device,
                                             uint32_t id);
void drm_framebuffer_remove(struct drm_device *device,
                            struct drm_framebuffer *framebuffer);
void drm_present(struct drm_device *device, const struct drm_rect *area);
int32_t drm_ioctl_add_fb(struct drm_file *file, void *data);
int32_t drm_ioctl_add_fb2(struct drm_file *file, void *data);
int32_t drm_ioctl_remove_fb(struct drm_file *file, void *data);
/* замок сам */
int32_t drm_ioctl_dirty_fb(struct drm_file *file, void *data);

/* drm_vblank.c */
int32_t drm_ioctl_page_flip(struct drm_file *file, void *data);
int32_t drm_ioctl_wait_vblank(struct drm_file *file, void *data);
void drm_events_drop(struct drm_file *file);
int32_t drm_file_read(void *file, void *buffer, uint32_t count, bool nonblock);
int32_t drm_file_poll(void *file);
void drm_file_poll_register(void *file, struct wait_set *set);
uint64_t drm_file_generation(void *file);
