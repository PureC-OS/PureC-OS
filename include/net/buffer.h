// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 */
#pragma once
#include <kernel/sync/spinlock.h>
#include <stdbool.h>
#include <stdint.h>

#define NET_BUFFER_HEADROOM 128U
#define NET_BUFFER_CB_SIZE 48U

enum net_packet_type {
  PACKET_HOST = 0,
  PACKET_BROADCAST = 1,
  PACKET_MULTICAST = 2,
  PACKET_OTHERHOST = 3,
  PACKET_OUTGOING = 4,
  PACKET_LOOPBACK = 5,
};

struct net_device;
struct sock;

struct net_buffer {
  struct net_buffer *next;
  struct net_device *device;
  struct sock *sk;
  uint8_t *data;
  uint8_t *mac_header;
  uint8_t *network_header;
  uint8_t *transport_header;
  uint32_t length;
  uint32_t capacity;
  uint32_t holders;
  uint32_t truesize_extra;
  uint16_t protocol;
  uint8_t pkt_type;
  uint8_t ip_summed;
  uint64_t stamp;
  _Alignas(8) uint8_t cb[NET_BUFFER_CB_SIZE];
  _Alignas(16) uint8_t storage[];
};

struct net_buffer *net_buffer_alloc(uint32_t size);
struct net_buffer *net_buffer_alloc_headroom(uint32_t headroom, uint32_t size);
struct net_buffer *net_buffer_from(const void *data, uint32_t length);
struct net_buffer *net_buffer_copy(const struct net_buffer *buffer);

void net_buffer_hold(struct net_buffer *buffer);
void net_buffer_release(struct net_buffer *buffer);

uint8_t *net_buffer_push(struct net_buffer *buffer, uint32_t length);
uint8_t *net_buffer_append(struct net_buffer *buffer, uint32_t length);
bool net_buffer_pull(struct net_buffer *buffer, uint32_t length);
void net_buffer_trim(struct net_buffer *buffer, uint32_t length);
bool net_buffer_pad(struct net_buffer *buffer, uint32_t length);
uint32_t net_buffer_headroom(const struct net_buffer *buffer);
uint32_t net_buffer_tailroom(const struct net_buffer *buffer);
uint64_t net_buffer_bus(const struct net_buffer *buffer);

static inline void net_buffer_reset_network_header(struct net_buffer *buffer) {
  buffer->network_header = buffer->data;
}
static inline void net_buffer_reset_transport_header(struct net_buffer *buffer) {
  buffer->transport_header = buffer->data;
}
static inline uint32_t net_buffer_network_offset(const struct net_buffer *buffer) {
  return (uint32_t)(buffer->data - buffer->network_header);
}

static inline uint32_t net_buffer_footprint(const struct net_buffer *buffer) {
  return (uint32_t)sizeof(*buffer) + buffer->capacity + buffer->truesize_extra;
}

struct net_buffer_queue {
  spinlock_t lock;
  struct net_buffer *head;
  struct net_buffer *tail;
  uint32_t footprint;
  uint32_t count;
  uint32_t bytes;
};

void net_buffer_queue_push(struct net_buffer_queue *queue,
                           struct net_buffer *buffer);
struct net_buffer *net_buffer_queue_pop(struct net_buffer_queue *queue);
struct net_buffer *net_buffer_queue_peek(struct net_buffer_queue *queue);
void net_buffer_queue_clear(struct net_buffer_queue *queue);
bool net_buffer_queue_empty(const struct net_buffer_queue *queue);
