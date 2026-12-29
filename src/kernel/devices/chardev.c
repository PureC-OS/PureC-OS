// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 *
 * Устройства-файлы: список зарегистрированных и таблица открытых.
 */
#include <drivers/chardev.h>
#include <kernel/diagnostics/klog.h>
#include <kernel/process/process.h>
#include <kernel/sync/mutex.h>
#include <lib/string.h>
#include <mm/kmalloc.h>
#include <uapi/kernel/errno.h>
#include <uapi/kernel/fd.h>

struct open_file {
  const struct chardev_ops *ops;
  void *state;
};

static mutex_t lock;
static struct chardev *devices;
static struct open_file **files;
static uint32_t capacity;

void chardev_register(struct chardev *device) {
  MUTEX_SCOPE(&lock);
  device->next = devices;
  __atomic_store_n(&devices, device, __ATOMIC_RELEASE);
  klogf(KLOG_OK, "chardev: /dev/%s", device->path);
}

const struct chardev *chardev_first(void) {
  return __atomic_load_n(&devices, __ATOMIC_ACQUIRE);
}

const struct chardev *chardev_find(const char *path) {
  for (const struct chardev *device = chardev_first(); device;
       device = device->next)
    if (strcmp(device->path, path) == 0)
      return device;
  return 0;
}

/* Файл не исчезнет под ногами: дескриптор держит на нём ссылку, пока идёт
 * системный вызов, а release зовут, только когда ссылок не осталось. */
static struct open_file *file_get(int32_t id) {
  MUTEX_SCOPE(&lock);
  return id >= 0 && (uint32_t)id < capacity ? files[id] : 0;
}

static int32_t slot_reserve(struct open_file *file) {
  MUTEX_SCOPE(&lock);
  uint32_t slot = 0;
  while (slot < capacity && files[slot])
    slot++;
  if (slot == capacity) {
    uint32_t wanted = capacity ? capacity * 2 : 16;
    struct open_file **grown = krealloc(files, wanted * sizeof(*grown));
    if (!grown)
      return -KERR_NOMEM;
    memset(grown + capacity, 0, (wanted - capacity) * sizeof(*grown));
    files = grown;
    capacity = wanted;
  }
  files[slot] = file;
  return (int32_t)slot;
}

int32_t chardev_open(const struct chardev *device) {
  if (process_current_uid() != 0 && !process_has_capability(device->capability))
    return -KERR_ACCES;
  struct open_file *file = kzalloc(sizeof(*file));
  if (!file)
    return -KERR_NOMEM;
  file->ops = device->ops;
  int32_t status = device->ops->open(device->context, &file->state);
  if (status < 0) {
    kfree(file);
    return status;
  }
  status = slot_reserve(file);
  if (status < 0) {
    file->ops->release(file->state);
    kfree(file);
  }
  return status;
}

void chardev_release(int32_t id) {
  struct open_file *file = file_get(id);
  if (!file)
    return;
  file->ops->release(file->state);
  mutex_lock(&lock);
  files[id] = 0;
  mutex_unlock(&lock);
  kfree(file);
}

int32_t chardev_ioctl(int32_t id, uint32_t request, uint64_t argument) {
  struct open_file *file = file_get(id);
  return file && file->ops->ioctl
             ? file->ops->ioctl(file->state, request, argument)
             : -KERR_NOTTY;
}

int32_t chardev_read(int32_t id, void *buffer, uint32_t count, bool nonblock) {
  struct open_file *file = file_get(id);
  return file && file->ops->read
             ? file->ops->read(file->state, buffer, count, nonblock)
             : -KERR_INVAL;
}

int32_t chardev_poll(int32_t id) {
  struct open_file *file = file_get(id);
  return file && file->ops->poll ? file->ops->poll(file->state)
                                 : KPOLLIN | KPOLLOUT;
}

void chardev_poll_register(int32_t id, struct wait_set *set) {
  struct open_file *file = file_get(id);
  if (file && file->ops->poll_register)
    file->ops->poll_register(file->state, set);
}

uint64_t chardev_generation(int32_t id) {
  struct open_file *file = file_get(id);
  return file && file->ops->generation ? file->ops->generation(file->state) : 0;
}

int32_t chardev_map(int32_t id, uint64_t offset, uint64_t length, int32_t *shm,
                    uint64_t *page) {
  struct open_file *file = file_get(id);
  return file && file->ops->map
             ? file->ops->map(file->state, offset, length, shm, page)
             : -KERR_NODEV;
}
