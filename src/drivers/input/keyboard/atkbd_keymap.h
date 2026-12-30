// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 *
 * Скан-коды PS/2 в HID usage. 0 значит, что такой клавиши не знаем.
 */
#pragma once
#include <stdint.h>

#define HID_KEY_LCTRL 224
#define HID_KEY_RGUI  231

uint16_t hid_from_set1(uint8_t code, int extended);
uint16_t hid_from_set2(uint8_t code, int extended);
uint8_t hid_modifier_bit(uint16_t scancode);
