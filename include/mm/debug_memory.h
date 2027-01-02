// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 */
#pragma once
#include <fs/proc_dir.h>
#include <stdbool.h>
#include <stdint.h>

extern struct proc_dir proc_mm_dir;

uint32_t debug_memory_now_ms(void);
uint32_t debug_memory_pid(void);
bool debug_memory_option(const char *name, bool fallback);
bool debug_memory_word(const char **cursor, const char *end, char *word,
                       uint32_t capacity);
void debug_memory_error(const char *what, uint64_t address);
uint64_t debug_memory_errors(void);

#ifdef CONFIG_DEBUG_MEMORY
void debug_memory_init(void);
#else
static inline void debug_memory_init(void) {}
#endif
