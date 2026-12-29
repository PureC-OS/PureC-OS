// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 *
 * Память под кольцо дескрипторов.
 */
#include <net/ring.h>

bool net_ring_alloc(struct device *dev, struct net_ring *ring, uint32_t count,
                    uint32_t descriptor_size, uint32_t buffer_size) {
  ring->count = count;
  ring->descriptor_size = descriptor_size;
  ring->buffer_size = buffer_size;
  ring->next = 0;
  if (dma_alloc(dev, &ring->descriptors, (uint64_t)count * descriptor_size) &&
      dma_alloc(dev, &ring->buffers, (uint64_t)count * buffer_size))
    return true;
  dev_err(dev, "no memory for a ring of %u buffers", count);
  return false;
}
