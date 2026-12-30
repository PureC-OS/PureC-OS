// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 *
 * Общее между частями клавиатуры, наружу не торчит.
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>

/* Всё ниже зовётся под замком keyboard.c. */
void keyboard_queue_char(char c);
void keyboard_queue_special(uint8_t key);

/* Нажатие в текст для консоли. */
void keyboard_text(uint16_t usage, uint8_t mods, bool caps_lock);
