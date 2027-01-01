// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 *
 * Кольцо дескрипторов сетевой карты.
 * Почти каждая карта хочет одно и то же: массив дескрипторов и по буферу на
 * каждый. Раньше эту хуйню копипастили в каждый драйвер, теперь она одна.
 * Формат дескриптора у всех свой, его знает только драйвер.
 *
 * Карта пишет прямо в net_buffer и читает прямо из него, без копий. Если она
 * не умеет 64-битные адреса, то до обычной памяти может и не дотянуться. Для
 * таких кольцо держит свою память внизу и копирует. Драйвер разницы не видит.
 */
#pragma once
#include <drivers/device.h>
#include <net/buffer.h>
#include <stdbool.h>
#include <stdint.h>

struct net_ring {
  struct dma_buffer descriptors;
  struct dma_buffer bounce;  /* только для карт, которым нужна копия */
  struct net_buffer **slots; /* чем сейчас владеет карта, 0 при копировании */
  uint32_t count;
  uint32_t descriptor_size;
  uint32_t buffer_size;
  uint32_t next; /* с какого места работаем дальше */
};

/* Кольцо приёма сразу с буферами, кольцо отправки пустое. */
bool net_ring_alloc_rx(struct device *dev, struct net_ring *ring,
                       uint32_t count, uint32_t descriptor_size,
                       uint32_t buffer_size);
bool net_ring_alloc_tx(struct device *dev, struct net_ring *ring,
                       uint32_t count, uint32_t descriptor_size,
                       uint32_t buffer_size);

/* Вернуть пакеты, если probe обосрался. Карту сначала остановить. Остальную
 * память вернёт dev_release_all(). */
void net_ring_free(struct net_ring *ring);

/* Куда карте писать кадр номер index. После net_ring_receive() адрес другой,
 * в дескриптор его надо записать заново. */
uint64_t net_ring_rx_bus(const struct net_ring *ring, uint32_t index);

/* Забрать принятый кадр, а на его место положить свежий буфер. 0, если памяти
 * нет: кадр потерян, но в кольце остался старый буфер, и оно крутится дальше. */
struct net_buffer *net_ring_receive(struct net_ring *ring, uint32_t index,
                                    uint32_t length);

/* Положить пакет на место index и вернуть адрес для карты. Прежний пакет с
 * этого места освобождается, так что карта должна его уже отправить. 0, если
 * не влез, тогда пакет остаётся у вызывающего. */
uint64_t net_ring_transmit(struct net_ring *ring, uint32_t index,
                           struct net_buffer *buffer);

static inline volatile void *net_ring_descriptor(const struct net_ring *ring,
                                                 uint32_t index) {
  return (uint8_t *)ring->descriptors.cpu + index * ring->descriptor_size;
}
static inline uint32_t net_ring_after(const struct net_ring *ring,
                                      uint32_t index) {
  return (index + 1) % ring->count;
}
