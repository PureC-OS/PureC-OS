// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 */
#include <drivers/interrupts/timer.h>
#include <kernel/random/krandom.h>
#include <net/tcp.h>

static uint64_t secret[2];
static bool seeded;

static uint64_t rotl(uint64_t value, uint32_t bits) {
  return (value << bits) | (value >> (64U - bits));
}

#define SIPROUND                                                               \
  do {                                                                         \
    v0 += v1;                                                                  \
    v1 = rotl(v1, 13);                                                         \
    v1 ^= v0;                                                                  \
    v0 = rotl(v0, 32);                                                         \
    v2 += v3;                                                                  \
    v3 = rotl(v3, 16);                                                         \
    v3 ^= v2;                                                                  \
    v0 += v3;                                                                  \
    v3 = rotl(v3, 21);                                                         \
    v3 ^= v0;                                                                  \
    v2 += v1;                                                                  \
    v1 = rotl(v1, 17);                                                         \
    v1 ^= v2;                                                                  \
    v2 = rotl(v2, 32);                                                         \
  } while (0)

static uint64_t siphash_2u64(uint64_t first, uint64_t second) {
  if (!__atomic_load_n(&seeded, __ATOMIC_ACQUIRE)) {
    krandom_fill(secret, sizeof(secret));
    __atomic_store_n(&seeded, true, __ATOMIC_RELEASE);
  }
  uint64_t v0 = 0x736f6d6570736575ULL ^ secret[0];
  uint64_t v1 = 0x646f72616e646f6dULL ^ secret[1];
  uint64_t v2 = 0x6c7967656e657261ULL ^ secret[0];
  uint64_t v3 = 0x7465646279746573ULL ^ secret[1];
  uint64_t words[3] = {first, second, 16ULL << 56};
  for (uint32_t i = 0; i < 3; i++) {
    v3 ^= words[i];
    SIPROUND;
    SIPROUND;
    v0 ^= words[i];
  }
  v2 ^= 0xFF;
  SIPROUND;
  SIPROUND;
  SIPROUND;
  SIPROUND;
  return v0 ^ v1 ^ v2 ^ v3;
}

uint32_t secure_tcp_seq(uint32_t saddr, uint32_t daddr, uint16_t sport,
                        uint16_t dport) {
  uint64_t hash = siphash_2u64(((uint64_t)saddr << 32) | daddr,
                               ((uint64_t)sport << 16) | dport);
  return (uint32_t)hash + (uint32_t)(timer_ticks() * 250U);
}

uint32_t secure_port_offset(uint32_t saddr, uint32_t daddr, uint16_t dport) {
  return (uint32_t)siphash_2u64(((uint64_t)saddr << 32) | daddr,
                                0x8000000000000000ULL | dport);
}
