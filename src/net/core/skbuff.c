// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 */
#include <lib/string.h>
#include <mm/kmalloc.h>
#include <mm/pmm.h>
#include <net/buffer.h>

#define MIN_SIZE 64U

struct net_buffer *net_buffer_alloc_headroom(uint32_t headroom, uint32_t size) {
  if (size < MIN_SIZE)
    size = MIN_SIZE;
  if (size > UINT32_MAX / 2 || headroom > UINT32_MAX / 2)
    return 0;
  uint32_t capacity = headroom + size;
  struct net_buffer *buffer = kmalloc(sizeof(*buffer) + capacity);
  if (!buffer)
    return 0;
  memset(buffer, 0, sizeof(*buffer));
  buffer->capacity = capacity;
  buffer->data = buffer->storage + headroom;
  buffer->mac_header = buffer->data;
  buffer->network_header = buffer->data;
  buffer->transport_header = buffer->data;
  buffer->holders = 1;
  return buffer;
}

struct net_buffer *net_buffer_alloc(uint32_t size) {
  return net_buffer_alloc_headroom(NET_BUFFER_HEADROOM, size);
}

struct net_buffer *net_buffer_from(const void *data, uint32_t length) {
  struct net_buffer *buffer = net_buffer_alloc(length);
  if (buffer && length)
    memcpy(net_buffer_append(buffer, length), data, length);
  return buffer;
}

struct net_buffer *net_buffer_copy(const struct net_buffer *source) {
  struct net_buffer *buffer = kmalloc(sizeof(*buffer) + source->capacity);
  if (!buffer)
    return 0;
  memcpy(buffer, source, sizeof(*buffer) + source->capacity);
  intptr_t shift = (intptr_t)(buffer->storage - source->storage);
  buffer->data += shift;
  buffer->mac_header += shift;
  buffer->network_header += shift;
  buffer->transport_header += shift;
  buffer->next = 0;
  buffer->sk = 0;
  buffer->holders = 1;
  buffer->truesize_extra = 0;
  return buffer;
}

void net_buffer_hold(struct net_buffer *buffer) {
  __atomic_fetch_add(&buffer->holders, 1, __ATOMIC_RELAXED);
}

void net_buffer_release(struct net_buffer *buffer) {
  if (buffer && __atomic_fetch_sub(&buffer->holders, 1, __ATOMIC_ACQ_REL) == 1)
    kfree(buffer);
}

uint32_t net_buffer_headroom(const struct net_buffer *buffer) {
  return (uint32_t)(buffer->data - buffer->storage);
}

uint32_t net_buffer_tailroom(const struct net_buffer *buffer) {
  return buffer->capacity - net_buffer_headroom(buffer) - buffer->length;
}

uint8_t *net_buffer_push(struct net_buffer *buffer, uint32_t length) {
  if (length > net_buffer_headroom(buffer))
    return 0;
  buffer->data -= length;
  buffer->length += length;
  return buffer->data;
}

uint8_t *net_buffer_append(struct net_buffer *buffer, uint32_t length) {
  if (length > net_buffer_tailroom(buffer))
    return 0;
  uint8_t *end = buffer->data + buffer->length;
  buffer->length += length;
  return end;
}

bool net_buffer_pull(struct net_buffer *buffer, uint32_t length) {
  if (length > buffer->length)
    return false;
  buffer->data += length;
  buffer->length -= length;
  return true;
}

void net_buffer_trim(struct net_buffer *buffer, uint32_t length) {
  if (length < buffer->length)
    buffer->length = length;
}

bool net_buffer_pad(struct net_buffer *buffer, uint32_t length) {
  if (buffer->length >= length)
    return true;
  uint32_t missing = length - buffer->length;
  uint8_t *tail = net_buffer_append(buffer, missing);
  if (tail)
    memset(tail, 0, missing);
  return tail != 0;
}

uint64_t net_buffer_bus(const struct net_buffer *buffer) {
  return pmm_virtual_to_physical((uint64_t)(uintptr_t)buffer->data);
}

void net_buffer_queue_push(struct net_buffer_queue *queue,
                           struct net_buffer *buffer) {
  buffer->next = 0;
  uint64_t flags = spin_lock_irqsave(&queue->lock);
  if (queue->tail)
    queue->tail->next = buffer;
  else
    queue->head = buffer;
  queue->tail = buffer;
  queue->footprint += net_buffer_footprint(buffer);
  queue->count++;
  queue->bytes += buffer->length;
  spin_unlock_irqrestore(&queue->lock, flags);
}

struct net_buffer *net_buffer_queue_pop(struct net_buffer_queue *queue) {
  uint64_t flags = spin_lock_irqsave(&queue->lock);
  struct net_buffer *buffer = queue->head;
  if (buffer) {
    queue->head = buffer->next;
    if (!queue->head)
      queue->tail = 0;
    queue->footprint -= net_buffer_footprint(buffer);
    queue->count--;
    queue->bytes -= buffer->length;
    buffer->next = 0;
  }
  spin_unlock_irqrestore(&queue->lock, flags);
  return buffer;
}

struct net_buffer *net_buffer_queue_peek(struct net_buffer_queue *queue) {
  uint64_t flags = spin_lock_irqsave(&queue->lock);
  struct net_buffer *buffer = queue->head;
  if (buffer)
    net_buffer_hold(buffer);
  spin_unlock_irqrestore(&queue->lock, flags);
  return buffer;
}

bool net_buffer_queue_empty(const struct net_buffer_queue *queue) {
  return __atomic_load_n(&queue->head, __ATOMIC_ACQUIRE) == 0;
}

void net_buffer_queue_clear(struct net_buffer_queue *queue) {
  struct net_buffer *buffer;
  while ((buffer = net_buffer_queue_pop(queue)))
    net_buffer_release(buffer);
}
