// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 *
 * Лог ядра. Нужен вообще всем, поэтому лежит в общем слое, а не в кишках
 * src/kernel/diagnostics. Подключать как <kernel/klog.h>.
 */
#pragma once
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>

enum klog_level {
    KLOG_INFO, // Informational message
    KLOG_OK, // Success message
    KLOG_WARN, // Warning message
    KLOG_ERROR, // Error message
    KLOG_DEBUG // Debug message
};

void klog_init(void); // Initialize the kernel log
void klog_raw(const char *s); // Log a raw string
void klog(enum klog_level lvl, const char *msg); // Log a message with a specific level
void klogf(enum klog_level lvl, const char *fmt, ...); // Log a formatted message
void klog_vf(enum klog_level lvl, const char *fmt, va_list ap); // Log a formatted message with a variable argument list
void kprintf(const char *fmt, ...); // Print a formatted string to the kernel log
void kvprintf(const char *fmt, va_list ap); // Print a formatted string to the kernel log with a variable argument list
void klog_set_verbose(bool v); // Set the verbosity of the kernel log
bool klog_is_verbose(void); // Check if the kernel log is verbose
void klog_set_screen_enabled(bool enabled); // Set the screen output enabled flag
bool klog_is_screen_enabled(void); // Check if the screen output is enabled
void klog_clear(void); // Clear the kernel log on screen
void klog_dump(void); // Dump the kernel log
void klog_dump_to_screen(void); // Create Dump of the kernel log on screen
void klog_foreach(void (*cb)(char c)); // Iterate over each character in the kernel log
void klog_dump_with(void (*cb)(char c)); // Dump the kernel log with a custom callback
uint32_t klog_read_since(uint64_t *cursor, char *buffer, uint32_t capacity, bool *data_lost); // Read log data since a specific cursor
uint64_t klog_total_bytes(void); // Get the total number of bytes in the kernel log
uint32_t klog_copy_tail(char *out, uint32_t capacity); // Copy the tail of the kernel log
uint64_t klog_uptime_us(void);
#define KLOG_BG 0x000000 // Background color
#define KLOG_FG 0xCDD6F4 // Foreground color
#define KLOG_OK_FG 0xA6E3A1 // Success color
#define KLOG_INFO_FG 0x89B4FA // Informational color
#define KLOG_WARN_FG 0xF9E2AF // Warning color
#define KLOG_ERROR_FG 0xF38BA8 // Error color
#define KLOG_DEBUG_FG 0x6C7086 // Debug color
#define KLOG_TIME_FG 0x9399B2 // Time color
void klog_panic_mode(void); // Enter panic mode
void klog_ring_info(uint64_t *ring_va, uint64_t *ring_size, uint64_t *ring_pos);
