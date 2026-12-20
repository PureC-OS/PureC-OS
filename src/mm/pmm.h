#pragma once

#include <arch/x86_64/boot/limine.h>
#include <stdbool.h>
#include <stdint.h>

#define PMM_PAGE_SIZE 4096ULL

void pmm_exclude_range(uint64_t physical_base, uint64_t size);
void pmm_init(const struct limine_memmap_response *memory_map,
              uint64_t hhdm_offset);
typedef uint64_t (*pmm_reclaim_fn)(uint64_t want_pages);

uint64_t pmm_allocate_page(void);
uint64_t pmm_allocate_page_nozero(void);
uint64_t pmm_allocate_contiguous(uint64_t page_count);
void pmm_free_contiguous(uint64_t physical_address, uint64_t page_count);
void pmm_free_page(uint64_t physical_address);
uint64_t pmm_release_range(uint64_t physical_base, uint64_t size);
void *pmm_physical_to_virtual(uint64_t physical_address);
uint64_t pmm_virtual_to_physical(uint64_t virtual_address);
uint64_t pmm_total_bytes(void);
uint64_t pmm_free_bytes(void);
bool pmm_is_ready(void);
bool pmm_frame_ref(uint64_t physical_address);
uint32_t pmm_frame_shared(uint64_t physical_address);
uint64_t pmm_available_bytes(void);
void pmm_set_watermarks(uint64_t min_pages, uint64_t low_pages,
                        uint64_t high_pages);
void pmm_set_reclaim_hook(pmm_reclaim_fn hook);
void pmm_cache_update(uint64_t pages, uint64_t reclaimable);
uint64_t pmm_cache_bytes(void);
uint64_t pmm_cache_reclaimable_bytes(void);
bool pmm_cache_may_grow(void);
uint64_t pmm_cache_shrink_target(void);
