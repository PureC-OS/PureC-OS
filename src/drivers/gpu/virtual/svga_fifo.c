// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 *
 * VMware SVGA: кольцо команд FIFO.
 * Лежит в памяти карты. Мы двигаем NEXT_CMD, карта двигает STOP, адреса в обоих
 * в байтах от начала. Команду сначала пишем целиком и только потом двигаем
 * NEXT_CMD, чтобы карта не увидела огрызок.
 */
#include "svga.h"
#include "svga_internal.h"
#include "svga_reg.h"

#define FIFO_SPACE_ATTEMPTS 1000u
/* Меньше 10 КиБ под команды карта не принимает. */
#define FIFO_COMMANDS_MIN (10u * 1024u)

bool svga_wait_idle(void) {
  svga_reg_write(SVGA_REG_SYNC, 1);
  for (uint32_t attempt = 0; attempt < IO_POLL_ATTEMPTS; attempt++) {
    if (!svga_reg_read(SVGA_REG_BUSY))
      return true;
    arch_cpu_relax();
  }
  return false;
}

void svga_sync(void) {
  if (svga_card.ready)
    (void)svga_wait_idle();
}

bool svga_fifo_reset(struct svga_fifo *fifo) {
  uint32_t registers = svga_reg_read(SVGA_REG_MEM_REGS);
  if (registers < SVGA_FIFO_NUM_REGS_MIN || registers > SVGA_FIFO_NUM_REGS)
    registers = SVGA_FIFO_NUM_REGS;
  uint32_t min = registers * sizeof(uint32_t);
  if (min + FIFO_COMMANDS_MIN > fifo->size)
    return false;
  fifo->words[SVGA_FIFO_MIN] = min;
  fifo->words[SVGA_FIFO_MAX] = (uint32_t)fifo->size;
  fifo->words[SVGA_FIFO_NEXT_CMD] = min;
  fifo->words[SVGA_FIFO_STOP] = min;
  svga_reg_write(SVGA_REG_CONFIG_DONE, 1);
  return true;
}

static uint32_t free_bytes(const struct svga_fifo *fifo) {
  uint32_t min = fifo->words[SVGA_FIFO_MIN];
  uint32_t max = fifo->words[SVGA_FIFO_MAX];
  uint32_t next = fifo->words[SVGA_FIFO_NEXT_CMD];
  uint32_t stop = fifo->words[SVGA_FIFO_STOP];
  uint32_t used = next >= stop ? next - stop : (max - stop) + (next - min);
  return (max - min) - used;
}

/* Строго больше: забитое под завязку кольцо выглядит как пустое, на этом мы
 * уже горели в e1000. */
static bool wait_space(const struct svga_fifo *fifo, uint32_t bytes) {
  for (uint32_t attempt = 0; attempt < FIFO_SPACE_ATTEMPTS; attempt++) {
    if (free_bytes(fifo) > bytes)
      return true;
    if (!svga_wait_idle())
      return false;
  }
  return false;
}

static uint32_t put_word(const struct svga_fifo *fifo, uint32_t offset,
                         uint32_t word) {
  fifo->words[offset / sizeof(uint32_t)] = word;
  offset += sizeof(uint32_t);
  return offset >= fifo->words[SVGA_FIFO_MAX] ? fifo->words[SVGA_FIFO_MIN]
                                              : offset;
}

bool svga_fifo_submit(struct svga_fifo *fifo, uint32_t command,
                      const uint32_t *args, uint32_t count) {
  if (!wait_space(fifo, (count + 1) * sizeof(uint32_t)))
    return false;
  uint32_t next = put_word(fifo, fifo->words[SVGA_FIFO_NEXT_CMD], command);
  for (uint32_t i = 0; i < count; i++)
    next = put_word(fifo, next, args[i]);
  __atomic_thread_fence(__ATOMIC_RELEASE);
  fifo->words[SVGA_FIFO_NEXT_CMD] = next;
  return true;
}
