// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 */
#pragma once
#include <net/buffer.h>
#include <net/inet.h>
#include <net/sock.h>
#include <stdbool.h>
#include <stdint.h>

#define UDP_HEADER_LENGTH 8U
#define UDP_PAYLOAD_MAX_LENGTH (65535U - 20U - UDP_HEADER_LENGTH)
#define UDP_CORK 1
#define UDP_SEGMENT 103

struct udp_sock {
  struct inet_sock inet;
  bool cork;
  bool no_check;
};

struct udp_skb_cb {
  uint32_t source;
  uint32_t destination;
  uint16_t source_port;
  uint16_t destination_port;
  int32_t iif;
  uint8_t ttl;
  uint8_t tos;
};

typedef void (*udp_kernel_handler)(struct net_buffer *buffer,
                                   const struct udp_skb_cb *cb);

struct udp_sock_info {
  uint32_t local_address;
  uint32_t remote_address;
  uint16_t local_port;
  uint16_t remote_port;
  uint32_t queued_bytes;
  uint32_t drops;
  uint32_t owner_pid;
  uint32_t owner_uid;
  int32_t socket_id;
  bool connected;
  bool kernel;
  uint32_t flags;
  int32_t bound_dev_if;
};

extern struct proto udp_prot;

void udp_init(void);
bool udp_kernel_bind(uint16_t port, udp_kernel_handler handler);
bool udp_kernel_unbind(uint16_t port);
bool udp_kernel_port_bound(uint16_t port);
int32_t udp_kernel_send(struct net_device *device, uint32_t source,
                        uint32_t destination, uint16_t source_port,
                        uint16_t destination_port, const void *payload,
                        uint32_t length);
uint32_t udp_snapshot(struct udp_sock_info **out);
