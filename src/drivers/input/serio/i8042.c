// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 *
 * Контроллер PS/2: порты 0x60 и 0x64.
 * Клавиатура и мышь сидят на одном порту данных, чей байт, видно только по биту
 * в статусе. Поэтому статус и данные читаем под одним замком, иначе соседний
 * процессор утащит байт из-под носа.
 */
#include "i8042.h"
#include <arch/arch.h>
#include <arch/x86_64/include/portio.h>
#include <kernel/sync/spinlock.h>

#define PORT_DATA 0x60
#define PORT_STATUS 0x64
#define PORT_COMMAND 0x64
#define WAIT_ATTEMPTS 100000u
#define DRAIN_MAX 32u

static spinlock_t lock = SPINLOCK_INIT;

uint8_t i8042_status(void) { return inb(PORT_STATUS); }

bool i8042_try_read(enum i8042_port port, uint8_t *data) {
  uint64_t flags = spin_lock_irqsave(&lock);
  uint8_t status = i8042_status();
  enum i8042_port owner =
      (status & I8042_STATUS_AUX_DATA) ? I8042_AUX : I8042_KBD;
  bool ours = status != I8042_STATUS_ABSENT &&
              (status & I8042_STATUS_OUTPUT_FULL) && owner == port;
  if (ours)
    *data = inb(PORT_DATA);
  spin_unlock_irqrestore(&lock, flags);
  return ours;
}

bool i8042_try_write(uint8_t data) {
  uint64_t flags = spin_lock_irqsave(&lock);
  bool ready = !(i8042_status() & I8042_STATUS_INPUT_FULL);
  if (ready)
    outb(PORT_DATA, data);
  spin_unlock_irqrestore(&lock, flags);
  return ready;
}

static bool wait_status(uint8_t mask, uint8_t want) {
  for (uint32_t attempt = 0; attempt < WAIT_ATTEMPTS; attempt++) {
    if ((i8042_status() & mask) == want)
      return true;
    arch_cpu_relax();
  }
  return false;
}

bool i8042_command(uint8_t command) {
  if (!wait_status(I8042_STATUS_INPUT_FULL, 0))
    return false;
  outb(PORT_COMMAND, command);
  io_wait();
  return true;
}

bool i8042_write(uint8_t data) {
  if (!wait_status(I8042_STATUS_INPUT_FULL, 0))
    return false;
  outb(PORT_DATA, data);
  return true;
}

bool i8042_read(uint8_t *data, enum i8042_port *from) {
  if (!wait_status(I8042_STATUS_OUTPUT_FULL, I8042_STATUS_OUTPUT_FULL))
    return false;
  if (from)
    *from = (i8042_status() & I8042_STATUS_AUX_DATA) ? I8042_AUX : I8042_KBD;
  *data = inb(PORT_DATA);
  return true;
}

void i8042_drain(void) {
  for (uint32_t i = 0;
       i < DRAIN_MAX && (i8042_status() & I8042_STATUS_OUTPUT_FULL); i++)
    (void)inb(PORT_DATA);
}

/* На время чтения оба порта глушим: иначе вместо настроек прилетит нажатая
 * клавиша или движение мыши. */
bool i8042_read_config(uint8_t *config) {
  bool ok = i8042_command(I8042_CMD_DISABLE_KBD) &&
            i8042_command(I8042_CMD_DISABLE_AUX);
  i8042_drain();
  ok = ok && i8042_command(I8042_CMD_READ_CONFIG) && i8042_read(config, 0);
  bool kbd = i8042_command(I8042_CMD_ENABLE_KBD);
  bool aux = i8042_command(I8042_CMD_ENABLE_AUX);
  return ok && kbd && aux;
}
