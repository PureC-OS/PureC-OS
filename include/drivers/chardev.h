// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 *
 * Устройство, которое программа открывает как файл: /dev/dri/card0 и друзья.
 * Драйвер описывает операции, а дескрипторы, права, ioctl, mmap, poll и вид в
 * /dev ему достаются даром. Чего не умеет, то оставляет нулём.
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>

struct wait_set;

struct chardev_ops {
  /* Кладёт в *file своё состояние. 0 или -KERR_*. */
  int32_t (*open)(void *context, void **file);
  void (*release)(void *file);
  int32_t (*ioctl)(void *file, uint32_t request, uint64_t argument);
  int32_t (*read)(void *file, void *buffer, uint32_t count, bool nonblock);
  int32_t (*poll)(void *file);
  /* Очередь ожидания должна пережить файл: тот, кто в ней спит, ссылку на файл
   * не держит. Клади её в устройство. */
  void (*poll_register)(void *file, struct wait_set *set);
  uint64_t (*generation)(void *file); /* растёт с каждым событием, для epoll */
  /* Какую общую память показать по смещению offset. Ссылку на shm берёт. */
  int32_t (*map)(void *file, uint64_t offset, uint64_t length, int32_t *shm,
                 uint64_t *page);
};

struct chardev {
  const char *path;    /* внутри /dev, можно с папкой: "dri/card0" */
  uint32_t capability; /* кому можно кроме root, PROCESS_CAP_* */
  const struct chardev_ops *ops;
  void *context;
  struct chardev *next;
};

void chardev_register(struct chardev *device);
const struct chardev *chardev_find(const char *path);
const struct chardev *chardev_first(void);

/* Открытые файлы, ими занимается слой дескрипторов. */
int32_t chardev_open(const struct chardev *device);
void chardev_release(int32_t id);
int32_t chardev_ioctl(int32_t id, uint32_t request, uint64_t argument);
int32_t chardev_read(int32_t id, void *buffer, uint32_t count, bool nonblock);
int32_t chardev_poll(int32_t id);
void chardev_poll_register(int32_t id, struct wait_set *set);
uint64_t chardev_generation(int32_t id);
int32_t chardev_map(int32_t id, uint64_t offset, uint64_t length, int32_t *shm,
                    uint64_t *page);
