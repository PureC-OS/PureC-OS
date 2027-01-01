// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 *
 * Память под кольцо дескрипторов и обмен пакетами с картой.
 */
#include <lib/string.h>
#include <net/ring.h>

/* Мелочь дешевле скопировать, чем держать под неё буфер на 2 КиБ. */
#define COPY_BELOW 256U

static uint8_t *bounce_at(const struct net_ring *ring, uint32_t index) {
  return (uint8_t *)ring->bounce.cpu + (uint64_t)index * ring->buffer_size;
}

static uint64_t bounce_bus(const struct net_ring *ring, uint32_t index) {
  return ring->bounce.bus + (uint64_t)index * ring->buffer_size;
}

static bool ring_alloc(struct device *dev, struct net_ring *ring,
                       uint32_t count, uint32_t descriptor_size,
                       uint32_t buffer_size) {
  ring->count = count;
  ring->descriptor_size = descriptor_size;
  ring->buffer_size = buffer_size;
  ring->next = 0;
  if (!dma_alloc(dev, &ring->descriptors, (uint64_t)count * descriptor_size))
    return false;
  if (dev->dma_bits < 64)
    return dma_alloc(dev, &ring->bounce, (uint64_t)count * buffer_size);
  ring->slots = dev_alloc(dev, count * sizeof(*ring->slots));
  return ring->slots != 0;
}

bool net_ring_alloc_tx(struct device *dev, struct net_ring *ring,
                       uint32_t count, uint32_t descriptor_size,
                       uint32_t buffer_size) {
  if (ring_alloc(dev, ring, count, descriptor_size, buffer_size))
    return true;
  dev_err(dev, "no memory for a TX ring of %u frames", count);
  return false;
}

static bool fill_slots(struct net_ring *ring) {
  for (uint32_t index = 0; ring->slots && index < ring->count; index++) {
    ring->slots[index] = net_buffer_alloc(ring->buffer_size);
    if (!ring->slots[index])
      return false;
  }
  return true;
}

bool net_ring_alloc_rx(struct device *dev, struct net_ring *ring,
                       uint32_t count, uint32_t descriptor_size,
                       uint32_t buffer_size) {
  if (ring_alloc(dev, ring, count, descriptor_size, buffer_size) &&
      fill_slots(ring))
    return true;
  net_ring_free(ring);
  dev_err(dev, "no memory for an RX ring of %u frames", count);
  return false;
}

void net_ring_free(struct net_ring *ring) {
  for (uint32_t index = 0; ring->slots && index < ring->count; index++) {
    net_buffer_release(ring->slots[index]);
    ring->slots[index] = 0;
  }
}

uint64_t net_ring_rx_bus(const struct net_ring *ring, uint32_t index) {
  return ring->slots ? net_buffer_bus(ring->slots[index])
                     : bounce_bus(ring, index);
}

struct net_buffer *net_ring_receive(struct net_ring *ring, uint32_t index,
                                    uint32_t length) {
  if (length > ring->buffer_size)
    return 0;
  if (!ring->slots)
    return net_buffer_from(bounce_at(ring, index), length);
  struct net_buffer *filled = ring->slots[index];
  if (length < COPY_BELOW)
    return net_buffer_from(filled->data, length);
  struct net_buffer *fresh = net_buffer_alloc(ring->buffer_size);
  if (!fresh)
    return 0;
  ring->slots[index] = fresh;
  (void)net_buffer_append(filled, length);
  return filled;
}

uint64_t net_ring_transmit(struct net_ring *ring, uint32_t index,
                           struct net_buffer *buffer) {
  if (buffer->length > ring->buffer_size)
    return 0;
  if (!ring->slots) {
    memcpy(bounce_at(ring, index), buffer->data, buffer->length);
    net_buffer_release(buffer);
    return bounce_bus(ring, index);
  }
  net_buffer_release(ring->slots[index]);
  ring->slots[index] = buffer;
  return net_buffer_bus(buffer);
}
