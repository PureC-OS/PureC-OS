// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 *
 * Устройство и его ресурсы.
 * Всё, что драйвер взял через dev_alloc() и dma_alloc(), записано на
 * устройство. Обосрался probe на середине, ядро само вернёт всё в обратном
 * порядке. Поэтому никаких release_dma() на полэкрана в каждом драйвере.
 */
#pragma once
#include <kernel/klog.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define DEVICE_NAME_SIZE 32

struct devres;

struct device {
  char name[DEVICE_NAME_SIZE];
  struct devres *resources;
  uint8_t dma_bits; /* сколько бит адреса понимает железка, по умолчанию 64 */
};

/* Память, которую одновременно видят и процессор, и карта. */
struct dma_buffer {
  void *cpu;     /* адрес для нас */
  uint64_t bus;  /* адрес для карты */
  uint64_t size;
};

void device_init(struct device *dev, const char *name);

/* Обнулённая память, живёт столько же, сколько устройство. */
void *dev_alloc(struct device *dev, size_t size);

/* Обнулённый непрерывный кусок для DMA. false, если памяти нет или она выше
 * того, что умеет адресовать карта. */
bool dma_alloc(struct device *dev, struct dma_buffer *buffer, uint64_t size);

/* Вернуть один кусок раньше времени, например старый кадр при смене
 * разрешения. Карта к этому моменту должна про него забыть. */
void dma_free(struct device *dev, struct dma_buffer *buffer);

/* Вернуть всё, что устройство набрало. Карту перед этим остановить, иначе она
 * продолжит срать в уже чужую память. */
void dev_release_all(struct device *dev);

#define dev_info(dev, format, ...)                                             \
  klogf(KLOG_INFO, "%s: " format, (dev)->name, ##__VA_ARGS__)
#define dev_warn(dev, format, ...)                                             \
  klogf(KLOG_WARN, "%s: " format, (dev)->name, ##__VA_ARGS__)
#define dev_err(dev, format, ...)                                              \
  klogf(KLOG_ERROR, "%s: " format, (dev)->name, ##__VA_ARGS__)
