// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 */
#pragma once
#include <net/buffer.h>
#include <stdbool.h>
#include <stdint.h>

struct icmp_error_info {
  uint8_t type;
  uint8_t code;
  uint32_t info;
  int32_t error;
  bool fatal;
  bool local;
  uint32_t source;
  uint32_t destination;
  uint8_t protocol;
  const uint8_t *transport;
  uint32_t transport_length;
  struct net_device *device;
};

struct net_protocol {
  void (*handler)(struct net_buffer *buffer);
  void (*err_handler)(const struct icmp_error_info *error);
  bool no_policy;
};

bool inet_add_protocol(const struct net_protocol *protocol, uint8_t number);
const struct net_protocol *inet_protocol(uint8_t number);
