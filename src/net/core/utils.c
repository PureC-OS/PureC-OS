// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 */
#include <net/checksum.h>

uint32_t csum_partial(const uint8_t *data, uint32_t length, uint32_t sum) {
  uint64_t wide = sum;
  while (length >= 2) {
    wide += net_read_be16(data);
    data += 2;
    length -= 2;
  }
  if (length)
    wide += (uint32_t)data[0] << 8;
  while (wide >> 32)
    wide = (wide & 0xFFFFFFFFULL) + (wide >> 32);
  return (uint32_t)wide;
}

uint16_t csum_fold(uint32_t sum) {
  while (sum >> 16)
    sum = (sum & 0xFFFFU) + (sum >> 16);
  return (uint16_t)~sum;
}

uint16_t ip_compute_csum(const uint8_t *data, uint32_t length) {
  return csum_fold(csum_partial(data, length, 0));
}

uint32_t csum_tcpudp_nofold(uint32_t source, uint32_t destination,
                            uint32_t length, uint8_t protocol, uint32_t sum) {
  uint64_t wide = sum;
  wide += (source >> 16) + (source & 0xFFFFU);
  wide += (destination >> 16) + (destination & 0xFFFFU);
  wide += protocol;
  wide += (length >> 16) + (length & 0xFFFFU);
  while (wide >> 32)
    wide = (wide & 0xFFFFFFFFULL) + (wide >> 32);
  return (uint32_t)wide;
}

uint16_t csum_tcpudp_magic(uint32_t source, uint32_t destination,
                           uint32_t length, uint8_t protocol, uint32_t sum) {
  return csum_fold(csum_tcpudp_nofold(source, destination, length, protocol, sum));
}
