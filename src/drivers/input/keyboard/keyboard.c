// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 *
 * Клавиатура: состояние клавиш и очереди.
 * Сюда сдают нажатия все драйверы, отсюда их забирают графика и консоль.
 */
#include "atkbd.h"
#include "atkbd_keymap.h"
#include "keyboard_internal.h"
#include <arch/arch.h>
#include <drivers/keyboard.h>
#include <kernel/process/scheduler.h>
#include <kernel/sync/spinlock.h>
#include <kernel/tty/vtcon.h>

#define USAGE_COUNT 256u
#define USAGE_CAPS_LOCK 0x39
#define USAGE_F1 0x3A
#define USAGE_F12 0x45
#define MODS_CTRL (KEY_MOD_LCTRL | KEY_MOD_RCTRL)
#define MODS_ALT (KEY_MOD_LALT | KEY_MOD_RALT)

#define CHAR_QUEUE 128u
#define SPECIAL_QUEUE 16u
#define EVENT_QUEUE 64u

static spinlock_t lock = SPINLOCK_INIT;
static uint8_t down[USAGE_COUNT / 8];
static uint8_t mods;
static bool caps_lock;

/* head и tail только растут, место в массиве это остаток от деления. */
struct cursor {
  uint32_t head;
  uint32_t tail;
};
static char chars[CHAR_QUEUE];
static struct cursor char_cursor;
static uint8_t specials[SPECIAL_QUEUE];
static struct cursor special_cursor;
static struct key_event events[EVENT_QUEUE];
static struct cursor event_cursor;

void keyboard_queue_char(char c) {
  if (char_cursor.head - char_cursor.tail < CHAR_QUEUE)
    chars[char_cursor.head++ % CHAR_QUEUE] = c;
}

void keyboard_queue_special(uint8_t key) {
  if (special_cursor.head - special_cursor.tail < SPECIAL_QUEUE)
    specials[special_cursor.head++ % SPECIAL_QUEUE] = key;
}

/* Не успели забрать, выкидываем самое старое: графике важнее свежее. */
static void queue_event(const struct key_event *event) {
  if (event_cursor.head - event_cursor.tail == EVENT_QUEUE)
    event_cursor.tail++;
  events[event_cursor.head++ % EVENT_QUEUE] = *event;
}

/* Запомнить клавишу, вернуть, была ли она уже нажата. */
static bool track(uint16_t usage, bool pressed) {
  uint8_t bit = (uint8_t)(1u << (usage % 8));
  bool was_down = down[usage / 8] & bit;
  uint8_t mod = hid_modifier_bit(usage);
  if (pressed) {
    down[usage / 8] |= bit;
    mods |= mod;
  } else {
    down[usage / 8] &= (uint8_t)~bit;
    mods &= (uint8_t)~mod;
  }
  return was_down;
}

static void report_locked(uint16_t usage, bool pressed) {
  bool was_down = track(usage, pressed);
  if (!pressed && !was_down)
    return;
  bool captured = vtcon_keyboard_captured();
  if (pressed) {
    /* Только первое нажатие: на автоповторе Caps Lock мигал бы, пока его
     * держат. */
    if (usage == USAGE_CAPS_LOCK && !was_down)
      __atomic_store_n(&caps_lock, !caps_lock, __ATOMIC_RELAXED);
    if (usage >= USAGE_F1 && usage <= USAGE_F12 &&
        vtcon_switch_combo((uint8_t)(usage - USAGE_F1 + 1), mods & MODS_CTRL,
                           mods & MODS_ALT))
      return;
  }
  /* Отпускания отдаём всегда, иначе у графики клавиша залипнет. */
  if (!pressed || !captured)
    queue_event(&(struct key_event){.scancode = usage,
                                    .pressed = pressed,
                                    .repeat = pressed && was_down,
                                    .mods = mods});
  if (pressed)
    keyboard_text(usage, mods, caps_lock);
}

void keyboard_report(uint16_t usage, bool pressed) {
  if (!usage || usage >= USAGE_COUNT)
    return;
  uint64_t flags = spin_lock_irqsave(&lock);
  report_locked(usage, pressed);
  spin_unlock_irqrestore(&lock, flags);
}

bool keyboard_caps_lock(void) {
  return __atomic_load_n(&caps_lock, __ATOMIC_RELAXED);
}

void keyboard_init(void) {
  static bool initialized;
  if (initialized)
    return;
  initialized = true;
  atkbd_init();
}

void keyboard_poll(void) { atkbd_poll(); }

void keyboard_flush_legacy(void) {
  uint64_t flags = spin_lock_irqsave(&lock);
  char_cursor.tail = char_cursor.head;
  special_cursor.tail = special_cursor.head;
  spin_unlock_irqrestore(&lock, flags);
}

bool keyboard_has_key(void) {
  keyboard_poll();
  uint64_t flags = spin_lock_irqsave(&lock);
  bool have = char_cursor.head != char_cursor.tail;
  spin_unlock_irqrestore(&lock, flags);
  return have;
}

bool keyboard_try_getc(char *out) {
  keyboard_poll();
  uint64_t flags = spin_lock_irqsave(&lock);
  bool have = char_cursor.head != char_cursor.tail;
  if (have)
    *out = chars[char_cursor.tail++ % CHAR_QUEUE];
  spin_unlock_irqrestore(&lock, flags);
  return have;
}

bool keyboard_try_get_special(uint8_t *out) {
  keyboard_poll();
  uint64_t flags = spin_lock_irqsave(&lock);
  bool have = special_cursor.head != special_cursor.tail;
  if (have)
    *out = specials[special_cursor.tail++ % SPECIAL_QUEUE];
  spin_unlock_irqrestore(&lock, flags);
  return have;
}

bool keyboard_try_get_event(struct key_event *out) {
  keyboard_poll();
  uint64_t flags = spin_lock_irqsave(&lock);
  bool have = event_cursor.head != event_cursor.tail;
  if (have)
    *out = events[event_cursor.tail++ % EVENT_QUEUE];
  spin_unlock_irqrestore(&lock, flags);
  return have;
}

char keyboard_getc(void) {
  char c;
  while (!keyboard_try_getc(&c)) {
    scheduler_yield();
    arch_cpu_relax();
  }
  return c;
}
