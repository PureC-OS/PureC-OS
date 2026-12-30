// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 *
 * Регистры карты.
 * У одной железки регистры в памяти (MMIO), у другой в портах. Драйверу на
 * это похуй: он берёт io_region у шины и дёргает io_read32/io_write32.
 */
#pragma once
#include <arch/arch.h>
#include <arch/x86_64/include/portio.h>
#include <stdbool.h>
#include <stdint.h>

#define IO_POLL_ATTEMPTS 1000000U

struct io_region {
  uintptr_t base;
  uint64_t size;
  bool port;
};

#define IO_ACCESSORS(bits, port_in, port_out)                                  \
  static inline uint##bits##_t io_read##bits(const struct io_region *io,       \
                                             uint32_t offset) {                \
    if (io->port)                                                              \
      return port_in((uint16_t)(io->base + offset));                           \
    return *(volatile uint##bits##_t *)(io->base + offset);                    \
  }                                                                            \
  static inline void io_write##bits(const struct io_region *io,                \
                                    uint32_t offset, uint##bits##_t value) {   \
    if (io->port)                                                              \
      port_out((uint16_t)(io->base + offset), value);                          \
    else                                                                       \
      *(volatile uint##bits##_t *)(io->base + offset) = value;                 \
  }

IO_ACCESSORS(8, inb, outb)
IO_ACCESSORS(16, inw, outw)
IO_ACCESSORS(32, inl, outl)

static inline void io_set32(const struct io_region *io, uint32_t offset,
                            uint32_t bits) {
  io_write32(io, offset, io_read32(io, offset) | bits);
}

/* Ждать, пока биты mask станут равны want. Сдохшая карта нас не повесит:
 * после IO_POLL_ATTEMPTS попыток вернётся false. */
static inline bool io_poll32(const struct io_region *io, uint32_t offset,
                             uint32_t mask, uint32_t want) {
  for (uint32_t attempt = 0; attempt < IO_POLL_ATTEMPTS; attempt++) {
    if ((io_read32(io, offset) & mask) == want)
      return true;
    arch_cpu_relax();
  }
  return false;
}
