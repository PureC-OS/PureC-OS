// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 *
 * Клавиатура для остального ядра.
 * Драйвер сдаёт сюда код клавиши (HID usage) через keyboard_report(). Очереди,
 * модификаторы, Caps Lock и текст для консоли общие, драйверу на них похуй.
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <uapi/drivers/key_event.h>

void keyboard_init(void);
void keyboard_poll(void);

/* Для драйверов. Повтор нажатия без отпускания считается автоповтором. */
void keyboard_report(uint16_t usage, bool pressed);
bool keyboard_caps_lock(void);

/* События для графики. */
bool keyboard_try_get_event(struct key_event *out);

/* Готовые символы и спецклавиши для старых консольных вызовов. */
bool keyboard_has_key(void);
bool keyboard_try_getc(char *out);
char keyboard_getc(void);
bool keyboard_try_get_special(uint8_t *out);
void keyboard_flush_legacy(void);
