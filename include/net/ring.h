// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 *
 * Кольцо дескрипторов сетевой карты.
 * Почти каждая карта хочет одно и то же: массив дескрипторов и по буферу на
 * каждый. Раньше эту хуйню копипастили в каждый драйвер, теперь она одна.
 * Формат дескриптора у всех свой, его знает только драйвер.
 */
#pragma once
#include <drivers/device.h>
#include <stdbool.h>
#include <stdint.h>

struct net_ring {
  struct dma_buffer descriptors;
  struct dma_buffer buffers;
  uint32_t count;
  uint32_t descriptor_size;
  uint32_t buffer_size;
  uint32_t next; /* с какого места работаем дальше */
};

bool net_ring_alloc(struct device *dev, struct net_ring *ring, uint32_t count,
                    uint32_t descriptor_size, uint32_t buffer_size);

static inline volatile void *net_ring_descriptor(const struct net_ring *ring,
                                                 uint32_t index) {
  return (uint8_t *)ring->descriptors.cpu + index * ring->descriptor_size;
}
static inline uint8_t *net_ring_buffer(const struct net_ring *ring,
                                       uint32_t index) {
  return (uint8_t *)ring->buffers.cpu + index * ring->buffer_size;
}
static inline uint64_t net_ring_buffer_bus(const struct net_ring *ring,
                                           uint32_t index) {
  return ring->buffers.bus + (uint64_t)index * ring->buffer_size;
}
static inline uint32_t net_ring_after(const struct net_ring *ring,
                                      uint32_t index) {
  return (index + 1) % ring->count;
}
