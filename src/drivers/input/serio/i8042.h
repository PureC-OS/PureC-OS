// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 *
 * Контроллер PS/2 (i8042). Один на двоих у клавиатуры и мыши.
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define I8042_STATUS_OUTPUT_FULL 0x01
#define I8042_STATUS_INPUT_FULL 0x02
#define I8042_STATUS_AUX_DATA 0x20
#define I8042_STATUS_ABSENT 0xFF

#define I8042_CMD_READ_CONFIG 0x20
#define I8042_CMD_WRITE_CONFIG 0x60
#define I8042_CMD_DISABLE_AUX 0xA7
#define I8042_CMD_ENABLE_AUX 0xA8
#define I8042_CMD_DISABLE_KBD 0xAD
#define I8042_CMD_ENABLE_KBD 0xAE
#define I8042_CMD_WRITE_AUX 0xD4

#define I8042_CONFIG_TRANSLATION 0x40

enum i8042_port { I8042_KBD, I8042_AUX };

uint8_t i8042_status(void);

/* Не ждут: нет байта для этого порта или контроллер занят, сразу false. */
bool i8042_try_read(enum i8042_port port, uint8_t *data);
bool i8042_try_write(uint8_t data);

/* Ждут ответа, только для запуска. from может быть 0. */
bool i8042_command(uint8_t command);
bool i8042_write(uint8_t data);
bool i8042_read(uint8_t *data, enum i8042_port *from);

void i8042_drain(void);
bool i8042_read_config(uint8_t *config);
