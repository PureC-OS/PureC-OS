// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 */
#include <mm/page.h>
#include <mm/pmm.h>

struct page *page_map;
uint64_t page_map_count;

static const char *const type_names[PAGE_TYPES] = {
    [PAGE_FREE] = "free",         [PAGE_FREEING] = "freeing",
    [PAGE_RESERVED] = "reserved", [PAGE_KERNEL] = "kernel",
    [PAGE_SLAB] = "slab",         [PAGE_KMALLOC] = "kmalloc",
    [PAGE_TABLE] = "page-tables", [PAGE_USER] = "user",
    [PAGE_CACHE] = "page-cache",  [PAGE_MAP] = "page-map",
    [PAGE_DEBUG] = "debug"};

const char *page_type_name(enum page_type type) {
  return (unsigned)type < PAGE_TYPES ? type_names[type] : "broken";
}

void page_mark(uint64_t physical_address, uint64_t page_count,
               enum page_type type) {
  uint64_t frame = physical_address / PMM_PAGE_SIZE;
  for (uint64_t index = 0; index < page_count; index++) {
    struct page *page = page_of_frame(frame + index);
    if (page)
      __atomic_store_n(&page->type, type, __ATOMIC_RELAXED);
  }
}

void page_mark_user(uint64_t physical_address) {
  struct page *page = page_of_frame(physical_address / PMM_PAGE_SIZE);
  uint32_t expected = PAGE_KERNEL;
  if (page)
    __atomic_compare_exchange_n(&page->type, &expected, PAGE_USER, false,
                                __ATOMIC_RELAXED, __ATOMIC_RELAXED);
}
