// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 */
#pragma once
#include <stdint.h>

static inline uint16_t net_read_be16(const uint8_t *data) {
  return (uint16_t)(((uint16_t)data[0] << 8) | data[1]);
}

static inline uint32_t net_read_be32(const uint8_t *data) {
  return ((uint32_t)data[0] << 24) | ((uint32_t)data[1] << 16) |
         ((uint32_t)data[2] << 8) | data[3];
}

static inline void net_write_be16(uint8_t *data, uint16_t value) {
  data[0] = (uint8_t)(value >> 8);
  data[1] = (uint8_t)value;
}

static inline void net_write_be32(uint8_t *data, uint32_t value) {
  data[0] = (uint8_t)(value >> 24);
  data[1] = (uint8_t)(value >> 16);
  data[2] = (uint8_t)(value >> 8);
  data[3] = (uint8_t)value;
}

uint32_t csum_partial(const uint8_t *data, uint32_t length, uint32_t sum);
uint16_t csum_fold(uint32_t sum);
uint16_t ip_compute_csum(const uint8_t *data, uint32_t length);
uint32_t csum_tcpudp_nofold(uint32_t source, uint32_t destination,
                            uint32_t length, uint8_t protocol, uint32_t sum);
uint16_t csum_tcpudp_magic(uint32_t source, uint32_t destination,
                           uint32_t length, uint8_t protocol, uint32_t sum);
