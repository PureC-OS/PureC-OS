// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>

enum page_fault_kind {
  PAGE_BAD_ADDRESS,
  PAGE_BAD_RESERVED,
  PAGE_BAD_DOUBLE_FREE
};

#ifdef CONFIG_DEBUG_PAGE
void debug_page_init(void);
bool debug_page_tracking(void);
void debug_page_allocated(uint64_t frame, uint64_t count);
void debug_page_freed(uint64_t frame);
void debug_page_bad_free(uint64_t physical_address, enum page_fault_kind kind);
uint64_t debug_page_check(void);
void debug_page_describe(uint64_t frame);
#else
static inline void debug_page_init(void) {}
static inline bool debug_page_tracking(void) { return false; }
static inline void debug_page_allocated(uint64_t frame, uint64_t count) {
  (void)frame;
  (void)count;
}
static inline void debug_page_freed(uint64_t frame) { (void)frame; }
static inline void debug_page_bad_free(uint64_t physical_address,
                                       enum page_fault_kind kind) {
  (void)physical_address;
  (void)kind;
}
static inline uint64_t debug_page_check(void) { return 0; }
static inline void debug_page_describe(uint64_t frame) { (void)frame; }
#endif
