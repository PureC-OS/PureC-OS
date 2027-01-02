// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 */
#pragma once
#include <stdint.h>

enum page_type {
  PAGE_FREE,
  PAGE_FREEING,
  PAGE_RESERVED,
  PAGE_KERNEL,
  PAGE_SLAB,
  PAGE_KMALLOC,
  PAGE_TABLE,
  PAGE_USER,
  PAGE_CACHE,
  PAGE_MAP,
  PAGE_DEBUG,
  PAGE_TYPES
};

struct page {
  uint32_t references;
  uint32_t head;
  uint32_t type;
};

extern struct page *page_map;
extern uint64_t page_map_count;

static inline struct page *page_of_frame(uint64_t frame) {
  return page_map && frame < page_map_count ? &page_map[frame] : 0;
}

const char *page_type_name(enum page_type type);
void page_mark(uint64_t physical_address, uint64_t page_count,
               enum page_type type);
void page_mark_user(uint64_t physical_address);
