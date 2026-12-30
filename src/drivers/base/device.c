// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 *
 * Ресурсы устройства: список того, что оно набрало.
 */
#include <drivers/device.h>
#include <lib/format.h>
#include <lib/string.h>
#include <mm/kmalloc.h>
#include <mm/pmm.h>

struct devres {
  struct devres *next;
  uint64_t physical; /* 0 у обычной памяти */
  uint64_t pages;
  _Alignas(16) uint8_t data[];
};

void device_init(struct device *dev, const char *name) {
  memset(dev, 0, sizeof(*dev));
  kformat(dev->name, sizeof(dev->name), "%s", name);
  dev->dma_bits = 64;
}

static struct devres *devres_add(struct device *dev, size_t size) {
  struct devres *entry = kzalloc(sizeof(*entry) + size);
  if (!entry)
    return 0;
  entry->next = dev->resources;
  dev->resources = entry;
  return entry;
}

void *dev_alloc(struct device *dev, size_t size) {
  struct devres *entry = devres_add(dev, size);
  return entry ? entry->data : 0;
}

bool dma_alloc(struct device *dev, struct dma_buffer *buffer, uint64_t size) {
  uint64_t pages = (size + PMM_PAGE_SIZE - 1) / PMM_PAGE_SIZE;
  if (!pages)
    return false;
  struct devres *entry = devres_add(dev, 0);
  if (!entry)
    return false;
  /* Запись уже в списке с physical = 0: если дальше не выгорит, её спокойно
   * уберёт dev_release_all(). */
  uint64_t physical = pmm_allocate_contiguous(pages);
  if (!physical)
    return false;
  entry->physical = physical;
  entry->pages = pages;
  uint64_t last = physical + pages * PMM_PAGE_SIZE - 1;
  if (dev->dma_bits < 64 && (last >> dev->dma_bits)) {
    dev_err(dev, "DMA memory is above %u bits", (unsigned)dev->dma_bits);
    return false;
  }
  buffer->cpu = pmm_physical_to_virtual(physical);
  buffer->bus = physical;
  buffer->size = size;
  memset(buffer->cpu, 0, pages * PMM_PAGE_SIZE);
  return true;
}

void dma_free(struct device *dev, struct dma_buffer *buffer) {
  if (!buffer->bus)
    return;
  for (struct devres **link = &dev->resources; *link; link = &(*link)->next) {
    struct devres *entry = *link;
    if (entry->physical != buffer->bus)
      continue;
    *link = entry->next;
    pmm_free_contiguous(entry->physical, entry->pages);
    kfree(entry);
    break;
  }
  memset(buffer, 0, sizeof(*buffer));
}

void dev_release_all(struct device *dev) {
  while (dev->resources) {
    struct devres *entry = dev->resources;
    dev->resources = entry->next;
    if (entry->physical)
      pmm_free_contiguous(entry->physical, entry->pages);
    kfree(entry);
  }
}
