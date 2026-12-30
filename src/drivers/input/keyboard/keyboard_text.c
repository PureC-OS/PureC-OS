// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 *
 * Клавиатура: нажатие в текст для консоли.
 * Графика сюда не ходит, она берёт коды клавиш и разбирается сама.
 */
#include "keyboard_internal.h"
#include <kernel/tty/tty.h>
#include <kernel/tty/vtcon.h>
#include <uapi/drivers/key_event.h>
#include <uapi/drivers/keyboard.h>

#define MODS_SHIFT (KEY_MOD_LSHIFT | KEY_MOD_RSHIFT)
#define MODS_CTRL (KEY_MOD_LCTRL | KEY_MOD_RCTRL)
#define MODS_ALT (KEY_MOD_LALT | KEY_MOD_RALT)

#define USAGE_TEXT_FIRST 0x04
#define USAGE_TEXT_LAST 0x38
#define USAGE_KEYPAD_FIRST 0x54
#define USAGE_KEYPAD_LAST 0x63
#define CTRL_MASK 0x1F

static const char plain_keys[] =
    "abcdefghijklmnopqrstuvwxyz1234567890\n\033\b\t -=[]\\\\;'`,./";
static const char shift_keys[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZ!@#$%^&*()\n\033\b\t _+{}||:\"~<>?";
static const char keypad_keys[] = "/*-+\n1234567890.";

_Static_assert(sizeof(plain_keys) == USAGE_TEXT_LAST - USAGE_TEXT_FIRST + 2,
               "plain_keys must cover the whole range");
_Static_assert(sizeof(shift_keys) == sizeof(plain_keys),
               "shift_keys must match plain_keys");
_Static_assert(sizeof(keypad_keys) == USAGE_KEYPAD_LAST - USAGE_KEYPAD_FIRST + 2,
               "keypad_keys must cover the whole range");

/* У клавиши или код для старого вызова, или готовая последовательность. */
static const struct {
  uint8_t special;
  const char *sequence;
} control_keys[] = {
    [0x3A] = {.special = KEYBOARD_SPECIAL_F1},
    [0x3B] = {.special = KEYBOARD_SPECIAL_F2},
    [0x3C] = {.special = KEYBOARD_SPECIAL_F3},
    [0x3D] = {.sequence = "\033OS"},
    [0x3E] = {.sequence = "\033[15~"},
    [0x3F] = {.sequence = "\033[17~"},
    [0x40] = {.sequence = "\033[18~"},
    [0x41] = {.sequence = "\033[19~"},
    [0x42] = {.sequence = "\033[20~"},
    [0x43] = {.sequence = "\033[21~"},
    [0x44] = {.sequence = "\033[23~"},
    [0x45] = {.sequence = "\033[24~"},
    [0x49] = {.sequence = "\033[2~"},
    [0x4A] = {.special = KEYBOARD_SPECIAL_HOME},
    [0x4B] = {.special = KEYBOARD_SPECIAL_PAGE_UP},
    [0x4C] = {.special = KEYBOARD_SPECIAL_DELETE},
    [0x4D] = {.special = KEYBOARD_SPECIAL_END},
    [0x4E] = {.special = KEYBOARD_SPECIAL_PAGE_DOWN},
    [0x4F] = {.special = KEYBOARD_SPECIAL_RIGHT},
    [0x50] = {.special = KEYBOARD_SPECIAL_LEFT},
    [0x51] = {.special = KEYBOARD_SPECIAL_DOWN},
    [0x52] = {.special = KEYBOARD_SPECIAL_UP},
};

static char to_char(uint16_t usage, uint8_t mods, bool caps_lock) {
  if (usage >= USAGE_KEYPAD_FIRST && usage <= USAGE_KEYPAD_LAST)
    return keypad_keys[usage - USAGE_KEYPAD_FIRST];
  if (usage < USAGE_TEXT_FIRST || usage > USAGE_TEXT_LAST)
    return 0;
  char plain = plain_keys[usage - USAGE_TEXT_FIRST];
  bool letter = plain >= 'a' && plain <= 'z';
  if (letter && (mods & MODS_CTRL))
    return plain & CTRL_MASK;
  bool shift = mods & MODS_SHIFT;
  /* Caps Lock переворачивает Shift, но только у букв. */
  if (letter && caps_lock)
    shift = !shift;
  return shift ? shift_keys[usage - USAGE_TEXT_FIRST] : plain;
}

static void send_char(char c, bool alt) {
  if (vtcon_keyboard_captured()) {
    vtcon_key_char(c, alt);
    return;
  }
  tty_feed_char(c);
  keyboard_queue_char(c);
}

static void send_special(uint8_t key) {
  if (vtcon_keyboard_captured()) {
    vtcon_key_special(key);
    return;
  }
  tty_feed_special(key);
  keyboard_queue_special(key);
}

static void send_sequence(const char *text) {
  if (vtcon_keyboard_captured())
    vtcon_key_sequence(text);
  else
    tty_feed_sequence(text);
}

void keyboard_text(uint16_t usage, uint8_t mods, bool caps_lock) {
  char c = to_char(usage, mods, caps_lock);
  if (c) {
    send_char(c, mods & MODS_ALT);
    return;
  }
  if (usage >= sizeof(control_keys) / sizeof(control_keys[0]))
    return;
  if (control_keys[usage].special)
    send_special(control_keys[usage].special);
  else if (control_keys[usage].sequence)
    send_sequence(control_keys[usage].sequence);
}
