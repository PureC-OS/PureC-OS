// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 */
#include <arch/x86_64/boot/boot_options.h>
#include <drivers/interrupts/timer.h>
#include <kernel/postmortem/bugcheck.h>
#include <kernel/process/process.h>
#include <kernel/process/scheduler.h>
#include <kernel/sync/spinlock.h>
#include <lib/string.h>
#include <mm/debug_memory.h>

struct proc_dir proc_mm_dir = {.name = "mm"};

static uint64_t errors;

uint32_t debug_memory_now_ms(void) { return (uint32_t)timer_ticks(); }

uint32_t debug_memory_pid(void) {
  return spin_owner_tracking && scheduler_is_running()
             ? (uint32_t)process_current_pid()
             : 0;
}

bool debug_memory_word(const char **cursor, const char *end, char *word,
                       uint32_t capacity) {
  const char *text = *cursor;
  while (text < end && (*text == ' ' || *text == '\t' || *text == '\n'))
    text++;
  uint32_t length = 0;
  while (text < end && *text && *text != ' ' && *text != '\t' && *text != '\n') {
    if (length + 1 < capacity)
      word[length++] = *text;
    text++;
  }
  word[length] = '\0';
  *cursor = text;
  return length != 0;
}

bool debug_memory_option(const char *name, bool fallback) {
  const char *cursor = boot_cmdline();
  const char *end = cursor + strlen(cursor);
  size_t length = strlen(name);
  char word[64];
  bool enabled = fallback;
  while (debug_memory_word(&cursor, end, word, sizeof(word))) {
    if (strncmp(word, name, length) != 0)
      continue;
    const char *value = word + length;
    if (!*value || strcmp(value, "=on") == 0 || strcmp(value, "=1") == 0)
      enabled = true;
    else if (strcmp(value, "=off") == 0 || strcmp(value, "=0") == 0)
      enabled = false;
  }
  return enabled;
}

void debug_memory_error(const char *what, uint64_t address) {
  __atomic_fetch_add(&errors, 1, __ATOMIC_RELAXED);
  if (debug_memory_option("debug_memory=panic", false) && !ke_bugcheck_active())
    BUGCHECK_EX(BUGCHECK_MM_MEMORY_CORRUPTED, address, 0, 0, 0, "%s", what);
}

uint64_t debug_memory_errors(void) {
  return __atomic_load_n(&errors, __ATOMIC_RELAXED);
}
