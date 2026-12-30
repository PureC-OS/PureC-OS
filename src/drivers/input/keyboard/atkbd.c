// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 *
 * Клавиатура PS/2 (AT). На большинстве ноутбуков встроенная сидит именно тут.
 * Дело драйвера: собрать скан-код из байтов, перевести в HID usage и отдать в
 * keyboard_report(). Плюс лампочка Caps Lock.
 * Набор кодов 1 приходит, если контроллер сам переводит набор 2, иначе включаем
 * набор 2 и разбираем его.
 */
#include "atkbd.h"
#include "atkbd_keymap.h"
#include <arch/arch.h>
#include <arch/x86_64/include/portio.h>
#include <drivers/input/serio/i8042.h>
#include <drivers/keyboard.h>
#include <kernel/klog.h>
#include <kernel/sync/spinlock.h>

#define PREFIX_EXTENDED 0xE0
#define PREFIX_PAUSE 0xE1
#define PREFIX_SET2_BREAK 0xF0
#define SET1_BREAK 0x80
/* Pause шлёт длинный хвост, а отпускания у неё нет. Хвост просто глотаем. */
#define SET1_PAUSE_TAIL 2
#define SET2_PAUSE_TAIL 7

#define DEVICE_ACK 0xFA
#define DEVICE_RESEND 0xFE
#define DEVICE_SET_LEDS 0xED
#define DEVICE_SCAN_SET 0xF0
#define DEVICE_ENABLE_SCAN 0xF4
#define DEVICE_DISABLE_SCAN 0xF5
#define DEVICE_ATTEMPTS 3

#define LED_CAPS 0x04
#define LED_UNKNOWN 0xFF
#define LED_TIMEOUT_US 200000ULL

#define PIC_MASTER_DATA 0x21
#define PIC_KEYBOARD_BIT (1u << 1)

static spinlock_t lock = SPINLOCK_INIT;
static uint8_t scan_set = 1;
static bool extended;
static bool released;
static uint8_t skip;

/* Лампочку меняем не дожидаясь ответа: сказали 0xED, на ACK сказали какие
 * гореть, на второй ACK закончили. Ждать на месте нельзя, прерывания закрыты,
 * а между ACK могут прилететь нажатия. */
static enum { LED_IDLE, LED_COMMAND_SENT, LED_VALUE_SENT } led_state;
static uint8_t led_shown = LED_UNKNOWN;
static uint8_t led_sending;
static uint8_t led_failures;
static uint64_t led_started;

static void led_failed(void) {
  led_state = LED_IDLE;
  /* Клавиатура без лампочек, хрен с ней, больше не пристаём до следующего
   * нажатия Caps Lock. */
  if (++led_failures >= DEVICE_ATTEMPTS) {
    led_shown = led_sending;
    led_failures = 0;
  }
}

static void led_update(void) {
  if (led_state != LED_IDLE) {
    if (klog_uptime_us() - led_started > LED_TIMEOUT_US)
      led_failed();
    return;
  }
  uint8_t wanted = keyboard_caps_lock() ? LED_CAPS : 0;
  if (wanted == led_shown || !i8042_try_write(DEVICE_SET_LEDS))
    return;
  led_sending = wanted;
  led_started = klog_uptime_us();
  led_state = LED_COMMAND_SENT;
}

/* true, если байт был ответом на нашу команду, а не клавишей. */
static bool led_reply(uint8_t byte) {
  if (led_state == LED_IDLE || (byte != DEVICE_ACK && byte != DEVICE_RESEND))
    return false;
  if (byte == DEVICE_RESEND) {
    led_failed();
  } else if (led_state == LED_COMMAND_SENT) {
    if (i8042_try_write(led_sending))
      led_state = LED_VALUE_SENT;
    else
      led_failed();
  } else {
    led_state = LED_IDLE;
    led_shown = led_sending;
    led_failures = 0;
  }
  return true;
}

static void decode_set1(uint8_t byte) {
  keyboard_report(hid_from_set1(byte & (uint8_t)~SET1_BREAK, extended),
                  !(byte & SET1_BREAK));
  extended = false;
}

static void decode_set2(uint8_t byte) {
  if (byte == PREFIX_SET2_BREAK) {
    released = true;
    return;
  }
  keyboard_report(hid_from_set2(byte, extended), !released);
  extended = false;
  released = false;
}

static void decode(uint8_t byte) {
  if (skip) {
    skip--;
  } else if (byte == PREFIX_PAUSE) {
    skip = scan_set == 2 ? SET2_PAUSE_TAIL : SET1_PAUSE_TAIL;
    extended = false;
    released = false;
  } else if (byte == PREFIX_EXTENDED) {
    extended = true;
  } else if (scan_set == 2) {
    decode_set2(byte);
  } else {
    decode_set1(byte);
  }
}

void atkbd_poll(void) {
  uint64_t flags = spin_lock_irqsave(&lock);
  uint8_t byte;
  while (i8042_try_read(I8042_KBD, &byte))
    if (!led_reply(byte))
      decode(byte);
  led_update();
  spin_unlock_irqrestore(&lock, flags);
}

/* Только для запуска: тут ответа ждём на месте. */
static bool device_command(uint8_t value) {
  for (uint32_t attempt = 0; attempt < DEVICE_ATTEMPTS; attempt++) {
    if (!i8042_write(value))
      return false;
    uint8_t reply;
    enum i8042_port from;
    do {
      if (!i8042_read(&reply, &from))
        return false;
    } while (from == I8042_AUX);
    if (reply != DEVICE_RESEND)
      return reply == DEVICE_ACK;
  }
  return false;
}

static bool select_scan_set2(void) {
  bool ok = i8042_command(I8042_CMD_DISABLE_AUX) &&
            i8042_command(I8042_CMD_ENABLE_KBD);
  i8042_drain();
  ok = ok && device_command(DEVICE_DISABLE_SCAN) &&
       device_command(DEVICE_SCAN_SET) && device_command(2);
  /* Включаем обратно при любом раскладе, иначе останемся без клавиатуры. */
  bool scanning = device_command(DEVICE_ENABLE_SCAN);
  bool aux = i8042_command(I8042_CMD_ENABLE_AUX);
  return ok && scanning && aux;
}

void atkbd_init(void) {
  uint64_t flags = arch_irq_save();
  uint8_t config = 0;
  bool config_ok = i8042_read_config(&config);
  scan_set = config_ok && (config & I8042_CONFIG_TRANSLATION) ? 1 : 2;
  bool device_ok = scan_set == 1 || select_scan_set2();
  /* Клавиатуру опрашиваем, прерывание не нужно. */
  outb(PIC_MASTER_DATA, inb(PIC_MASTER_DATA) | PIC_KEYBOARD_BIT);
  arch_irq_restore(flags);
  if (!config_ok)
    klog(KLOG_WARN, "atkbd: cannot read 8042 config, assuming scan code set 2");
  if (!device_ok)
    klog(KLOG_WARN, "atkbd: keyboard rejected scan code set 2");
  klogf(KLOG_INFO, "atkbd: PS/2 keyboard, scan code set %u, config=0x%x",
        scan_set, config);
}
