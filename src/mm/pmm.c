// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 */
#include <mm/pmm.h>
#include <arch/arch.h>
#include "../kernel/process/scheduler.h"
#include "../kernel/sync/spinlock.h"
#include <kernel/klog.h>
#include "../lib/string.h"
#include <mm/debug_page.h>
#include <mm/page.h>

static spinlock_t pmm_lock = SPINLOCK_INIT;

#define PMM_MAX_PHYSICAL_BYTES (32ULL * 1024ULL * 1024ULL * 1024ULL)
#define PMM_MAX_PAGES (PMM_MAX_PHYSICAL_BYTES / PMM_PAGE_SIZE)
#define PMM_BITMAP_BYTES (PMM_MAX_PAGES / 8)
#define PMM_RESERVE_MIN_PAGES (8ULL * 1024ULL * 1024ULL / PMM_PAGE_SIZE)
#define PMM_RESERVE_MAX_PAGES (64ULL * 1024ULL * 1024ULL / PMM_PAGE_SIZE)
#define PMM_RECLAIM_BATCH 32ULL
#define PMM_RECLAIM_MAX 256ULL

static uint8_t frame_bitmap[PMM_BITMAP_BYTES];
static uint64_t direct_map_offset;
static uint64_t frame_limit;
static uint64_t free_frames;
static uint64_t managed_frames;
static uint64_t allocation_cursor;
static bool ready;
static uint64_t cache_pages;
static uint64_t cache_reclaimable;
static uint64_t watermark_min;
static uint64_t watermark_low;
static uint64_t watermark_high;
static pmm_reclaim_fn reclaim_hook;

static uint64_t take_frames_locked(uint64_t count, enum page_type type);

static void set_frame(uint64_t frame) {
  frame_bitmap[frame >> 3] |= (uint8_t)(1U << (frame & 7));
}

static void clear_frame(uint64_t frame) {
  frame_bitmap[frame >> 3] &= (uint8_t)~(1U << (frame & 7));
}

static bool frame_is_used(uint64_t frame) {
  return (frame_bitmap[frame >> 3] & (uint8_t)(1U << (frame & 7))) != 0;
}

static uint64_t excluded_base;
static uint64_t excluded_end;

void pmm_exclude_range(uint64_t physical_base, uint64_t size) {
  excluded_base = physical_base & ~(PMM_PAGE_SIZE - 1);
  excluded_end = (physical_base + size + PMM_PAGE_SIZE - 1) & ~(PMM_PAGE_SIZE - 1);
}

static bool page_map_build(void) {
  page_map = 0;
  page_map_count = 0;
  uint64_t pages =
      (frame_limit * sizeof(struct page) + PMM_PAGE_SIZE - 1) / PMM_PAGE_SIZE;
  uint64_t first = take_frames_locked(pages, PAGE_MAP);
  if (!first) {
    klogf(KLOG_ERROR, "pmm: no room for the page map, %llu pages",
          (unsigned long long)pages);
    return false;
  }
  struct page *map = pmm_physical_to_virtual(first * PMM_PAGE_SIZE);
  memset(map, 0, pages * PMM_PAGE_SIZE);
  for (uint64_t frame = 0; frame < frame_limit; frame++)
    map[frame].type = frame >= first && frame < first + pages ? PAGE_MAP
                      : frame_is_used(frame)                  ? PAGE_RESERVED
                                                              : PAGE_FREE;
  page_map = map;
  page_map_count = frame_limit;
  return true;
}

void pmm_init(const struct limine_memmap_response *memory_map,
              uint64_t hhdm_offset) {
  ready = false;
  direct_map_offset = hhdm_offset;
  frame_limit = 0;
  free_frames = 0;
  allocation_cursor = 1;
  memset(frame_bitmap, 0xFF, sizeof(frame_bitmap));
  if (!memory_map || !hhdm_offset)
    return;

  for (uint64_t index = 0; index < memory_map->entry_count; index++) {
    const struct limine_memmap_entry *entry = memory_map->entries[index];
    if (!entry || entry->type != LIMINE_MEMMAP_USABLE)
      continue;
    if (entry->base > UINT64_MAX - entry->length)
      continue;
    if (entry->base > UINT64_MAX - (PMM_PAGE_SIZE - 1))
      continue;
    uint64_t begin = (entry->base + PMM_PAGE_SIZE - 1) & ~(PMM_PAGE_SIZE - 1);
    uint64_t end = (entry->base + entry->length) & ~(PMM_PAGE_SIZE - 1);
    if (end > PMM_MAX_PHYSICAL_BYTES)
      end = PMM_MAX_PHYSICAL_BYTES;
    if (begin >= end)
      continue;
    uint64_t last_frame = end / PMM_PAGE_SIZE;
    if (last_frame > frame_limit)
      frame_limit = last_frame;
    for (uint64_t address = begin; address < end; address += PMM_PAGE_SIZE) {
      uint64_t frame = address / PMM_PAGE_SIZE;
      if (frame == 0 || !frame_is_used(frame))
        continue;
      if (address >= excluded_base && address < excluded_end)
        continue;
      clear_frame(frame);
      free_frames++;
    }
  }
  ready = free_frames != 0;
  uint64_t reserve = frame_limit / 32;
  if (reserve < PMM_RESERVE_MIN_PAGES)
    reserve = PMM_RESERVE_MIN_PAGES;
  if (reserve > PMM_RESERVE_MAX_PAGES)
    reserve = PMM_RESERVE_MAX_PAGES;
  pmm_set_watermarks(reserve, reserve + reserve / 2, reserve * 2);
  managed_frames = free_frames;
  ready = ready && page_map_build();
  klogf(ready ? KLOG_OK : KLOG_ERROR,
        "pmm: managed=%llu MiB free=%llu MiB page=%u map=%llu KiB",
        (managed_frames * PMM_PAGE_SIZE) / (1024 * 1024),
        (free_frames * PMM_PAGE_SIZE) / (1024 * 1024), (uint32_t)PMM_PAGE_SIZE,
        (page_map_count * sizeof(struct page)) / 1024);
  if (ready)
    debug_page_init();
}

static uint64_t find_free_run(uint64_t begin, uint64_t end, uint64_t count) {
  uint64_t run = 0;
  for (uint64_t frame = begin; frame < end; frame++) {
    if (frame_is_used(frame)) {
      run = 0;
      continue;
    }
    if (++run == count)
      return frame + 1 - count;
  }
  return 0;
}

static uint64_t take_frames_locked(uint64_t count, enum page_type type) {
  if (!free_frames || !count || count > free_frames)
    return 0;
  uint64_t first = find_free_run(allocation_cursor, frame_limit, count);
  if (!first) {
    uint64_t end = allocation_cursor + count - 1;
    first = find_free_run(1, end < frame_limit ? end : frame_limit, count);
  }
  if (!first)
    return 0;
  for (uint64_t frame = first; frame < first + count; frame++) {
    set_frame(frame);
    struct page *page = page_of_frame(frame);
    if (page) {
      page->references = 0;
      page->head = 0;
      page->type = type;
    }
  }
  free_frames -= count;
  allocation_cursor = first + count;
  return first;
}

static uint64_t take_frames(uint64_t count, enum page_type type) {
  if (!ready)
    return 0;
  uint64_t irq_flags = spin_lock_irqsave(&pmm_lock);
  uint64_t first = take_frames_locked(count, type);
  spin_unlock_irqrestore(&pmm_lock, irq_flags);
  return first;
}

static void clear_used_locked(uint64_t frame) {
  page_map[frame].type = PAGE_FREE;
  clear_frame(frame);
  free_frames++;
  if (frame < allocation_cursor)
    allocation_cursor = frame;
}

enum drop_result { DROP_KEPT, DROP_LAST, DROP_BAD };

static enum drop_result drop_frame_locked(uint64_t frame,
                                          enum page_fault_kind *fault) {
  struct page *page = frame ? page_of_frame(frame) : 0;
  if (!page) {
    *fault = PAGE_BAD_ADDRESS;
    return DROP_BAD;
  }
  if (page->type == PAGE_RESERVED) {
    *fault = PAGE_BAD_RESERVED;
    return DROP_BAD;
  }
  if (!frame_is_used(frame) || page->type == PAGE_FREEING) {
    *fault = PAGE_BAD_DOUBLE_FREE;
    return DROP_BAD;
  }
  if (page->references) {
    page->references--;
    return DROP_KEPT;
  }
  page->type = PAGE_FREEING;
  return DROP_LAST;
}

static void bad_free(uint64_t physical_address, enum page_fault_kind fault) {
  static uint64_t seen;
  uint64_t count = __atomic_add_fetch(&seen, 1, __ATOMIC_RELAXED);
  if (!(count & (count - 1)))
    klogf(KLOG_ERROR, "pmm: %s 0x%llx, %llu bad frees so far",
          fault == PAGE_BAD_ADDRESS    ? "free of a bad address"
          : fault == PAGE_BAD_RESERVED ? "free of reserved page"
                                       : "double free of page",
          (unsigned long long)physical_address, (unsigned long long)count);
  debug_page_bad_free(physical_address, fault);
}

static void drop_frames(uint64_t physical_address, uint64_t count) {
  if (!ready || !count)
    return;
  if (physical_address & (PMM_PAGE_SIZE - 1)) {
    bad_free(physical_address, PAGE_BAD_ADDRESS);
    return;
  }
  uint64_t first = physical_address / PMM_PAGE_SIZE;
  if (first >= frame_limit || count > frame_limit - first) {
    bad_free(physical_address, PAGE_BAD_ADDRESS);
    return;
  }
  bool tracking = debug_page_tracking();
  uint64_t frame = first;
  while (frame < first + count) {
    enum page_fault_kind fault = PAGE_BAD_ADDRESS;
    enum drop_result result = DROP_KEPT;
    uint64_t irq_flags = spin_lock_irqsave(&pmm_lock);
    do {
      result = drop_frame_locked(frame, &fault);
      if (result == DROP_LAST && !tracking)
        clear_used_locked(frame);
      frame++;
    } while (!tracking && result != DROP_BAD && frame < first + count);
    spin_unlock_irqrestore(&pmm_lock, irq_flags);
    if (result == DROP_BAD)
      bad_free((frame - 1) * PMM_PAGE_SIZE, fault);
    if (result == DROP_LAST && tracking) {
      debug_page_freed(frame - 1);
      irq_flags = spin_lock_irqsave(&pmm_lock);
      clear_used_locked(frame - 1);
      spin_unlock_irqrestore(&pmm_lock, irq_flags);
    }
  }
}

void *pmm_physical_to_virtual(uint64_t physical_address) {
  return (void *)(uintptr_t)(physical_address + direct_map_offset);
}

uint64_t pmm_virtual_to_physical(uint64_t virtual_address) {
  if (!direct_map_offset || virtual_address < direct_map_offset)
    return 0;
  uint64_t physical = virtual_address - direct_map_offset;
  return physical < (1ULL << 46) ? physical : 0;
}

uint64_t pmm_total_bytes(void) {
  return __atomic_load_n(&managed_frames, __ATOMIC_RELAXED) * PMM_PAGE_SIZE;
}

bool pmm_is_ready(void) { return ready; }

static bool reclaim_context_allowed(void) {
  return scheduler_is_running() && scheduler_current_tid() > 0 &&
         !arch_in_irq();
}

static uint64_t pmm_reclaim(uint64_t want_pages) {
  pmm_reclaim_fn hook = __atomic_load_n(&reclaim_hook, __ATOMIC_ACQUIRE);
  if (!hook || !want_pages ||
      !__atomic_load_n(&cache_reclaimable, __ATOMIC_RELAXED) ||
      !reclaim_context_allowed())
    return 0;
  if (want_pages > PMM_RECLAIM_MAX)
    want_pages = PMM_RECLAIM_MAX;
  return hook(want_pages);
}

static void pmm_refill(void) {
  uint64_t free_now = __atomic_load_n(&free_frames, __ATOMIC_RELAXED);
  uint64_t floor = __atomic_load_n(&watermark_min, __ATOMIC_RELAXED);
  if (free_now >= floor)
    return;
  (void)pmm_reclaim(floor - free_now + PMM_RECLAIM_BATCH);
}

static uint64_t allocate(uint64_t count, bool zero) {
  uint64_t first = take_frames(count, PAGE_KERNEL);
  if (first)
    pmm_refill();
  else if (count && pmm_reclaim(count == 1 ? PMM_RECLAIM_BATCH
                                           : count + PMM_RECLAIM_BATCH))
    first = take_frames(count, PAGE_KERNEL);
  if (!first)
    return 0;
  debug_page_allocated(first, count);
  if (zero)
    memset(pmm_physical_to_virtual(first * PMM_PAGE_SIZE), 0,
           count * PMM_PAGE_SIZE);
  return first * PMM_PAGE_SIZE;
}

uint64_t pmm_allocate_page(void) { return allocate(1, true); }

uint64_t pmm_allocate_page_nozero(void) { return allocate(1, false); }

uint64_t pmm_allocate_contiguous(uint64_t page_count) {
  return allocate(page_count, true);
}

uint64_t pmm_allocate_debug(uint64_t page_count) {
  uint64_t first = take_frames(page_count, PAGE_DEBUG);
  if (!first)
    return 0;
  memset(pmm_physical_to_virtual(first * PMM_PAGE_SIZE), 0,
         page_count * PMM_PAGE_SIZE);
  return first * PMM_PAGE_SIZE;
}

void pmm_set_watermarks(uint64_t min_pages, uint64_t low_pages,
                        uint64_t high_pages) {
  if (low_pages < min_pages)
    low_pages = min_pages;
  if (high_pages < low_pages)
    high_pages = low_pages;
  __atomic_store_n(&watermark_min, min_pages, __ATOMIC_RELAXED);
  __atomic_store_n(&watermark_low, low_pages, __ATOMIC_RELAXED);
  __atomic_store_n(&watermark_high, high_pages, __ATOMIC_RELAXED);
}

void pmm_set_reclaim_hook(pmm_reclaim_fn hook) {
  __atomic_store_n(&reclaim_hook, hook, __ATOMIC_RELEASE);
}

void pmm_cache_update(uint64_t pages, uint64_t reclaimable) {
  __atomic_store_n(&cache_pages, pages, __ATOMIC_RELAXED);
  __atomic_store_n(&cache_reclaimable, reclaimable, __ATOMIC_RELAXED);
}

uint64_t pmm_cache_bytes(void) {
  return __atomic_load_n(&cache_pages, __ATOMIC_RELAXED) * PMM_PAGE_SIZE;
}

uint64_t pmm_cache_reclaimable_bytes(void) {
  return __atomic_load_n(&cache_reclaimable, __ATOMIC_RELAXED) * PMM_PAGE_SIZE;
}

bool pmm_cache_may_grow(void) {
  return __atomic_load_n(&free_frames, __ATOMIC_RELAXED) >
         __atomic_load_n(&watermark_high, __ATOMIC_RELAXED);
}

uint64_t pmm_cache_shrink_target(void) {
  uint64_t free_now = __atomic_load_n(&free_frames, __ATOMIC_RELAXED);
  if (free_now >= __atomic_load_n(&watermark_low, __ATOMIC_RELAXED))
    return 0;
  uint64_t high = __atomic_load_n(&watermark_high, __ATOMIC_RELAXED);
  return high > free_now ? high - free_now : 0;
}

uint64_t pmm_available_bytes(void) {
  return (__atomic_load_n(&free_frames, __ATOMIC_RELAXED) +
          __atomic_load_n(&cache_reclaimable, __ATOMIC_RELAXED)) *
         PMM_PAGE_SIZE;
}

void pmm_free_contiguous(uint64_t physical_address, uint64_t page_count) {
  drop_frames(physical_address, page_count);
}

void pmm_free_page(uint64_t physical_address) {
  drop_frames(physical_address, 1);
}

uint64_t pmm_free_bytes(void) {
  return __atomic_load_n(&free_frames, __ATOMIC_RELAXED) * PMM_PAGE_SIZE;
}

static bool frame_shareable(uint64_t frame) {
  struct page *page = frame ? page_of_frame(frame) : 0;
  return page && frame_is_used(frame) && page->type != PAGE_FREEING &&
         page->type != PAGE_RESERVED;
}

bool pmm_frame_ref(uint64_t physical_address) {
  uint64_t frame = physical_address / PMM_PAGE_SIZE;
  uint64_t irq_flags = spin_lock_irqsave(&pmm_lock);
  bool ok = frame_shareable(frame) && page_map[frame].references < UINT32_MAX;
  if (ok)
    page_map[frame].references++;
  spin_unlock_irqrestore(&pmm_lock, irq_flags);
  return ok;
}

uint32_t pmm_frame_shared(uint64_t physical_address) {
  uint64_t irq_flags = spin_lock_irqsave(&pmm_lock);
  struct page *page = page_of_frame(physical_address / PMM_PAGE_SIZE);
  uint32_t shared = page ? page->references : 0;
  spin_unlock_irqrestore(&pmm_lock, irq_flags);
  return shared;
}

uint64_t pmm_release_range(uint64_t physical_base, uint64_t size) {
  if (!ready || !size || physical_base > UINT64_MAX - size)
    return 0;
  uint64_t begin = (physical_base + PMM_PAGE_SIZE - 1) / PMM_PAGE_SIZE;
  uint64_t end = (physical_base + size) / PMM_PAGE_SIZE;
  if (end > frame_limit)
    end = frame_limit;
  uint64_t released = 0;
  uint64_t irq_flags = spin_lock_irqsave(&pmm_lock);
  for (uint64_t frame = begin ? begin : 1; frame < end; frame++) {
    uint64_t address = frame * PMM_PAGE_SIZE;
    if (page_map[frame].type != PAGE_RESERVED ||
        (address >= excluded_base && address < excluded_end))
      continue;
    clear_used_locked(frame);
    managed_frames++;
    released++;
  }
  spin_unlock_irqrestore(&pmm_lock, irq_flags);
  return released;
}

bool pmm_inspect_free(uint64_t frame,
                      bool (*inspect)(uint64_t frame, void *context),
                      void *context) {
  uint64_t irq_flags = spin_lock_irqsave(&pmm_lock);
  bool ok = !page_of_frame(frame) || frame_is_used(frame) ||
            inspect(frame, context);
  spin_unlock_irqrestore(&pmm_lock, irq_flags);
  return ok;
}

void pmm_audit(struct pmm_audit *audit) {
  memset(audit, 0, sizeof(*audit));
  uint64_t irq_flags = spin_lock_irqsave(&pmm_lock);
  audit->free_recorded = free_frames;
  for (uint64_t frame = 0; frame < page_map_count; frame++) {
    bool free = !frame_is_used(frame);
    audit->free_counted += free;
    if (free == (page_map[frame].type == PAGE_FREE) &&
        page_map[frame].type < PAGE_TYPES)
      continue;
    if (!audit->mismatched++)
      audit->first_mismatch = frame;
  }
  spin_unlock_irqrestore(&pmm_lock, irq_flags);
}

void pmm_free_runs(uint64_t *runs, uint32_t orders) {
  memset(runs, 0, orders * sizeof(*runs));
  uint64_t run = 0;
  for (uint64_t frame = 1; frame <= page_map_count; frame++) {
    if (frame < page_map_count && !frame_is_used(frame)) {
      run++;
      continue;
    }
    if (!run)
      continue;
    uint32_t order = 63 - (uint32_t)__builtin_clzll(run);
    runs[order < orders ? order : orders - 1]++;
    run = 0;
  }
}

void pmm_watermarks(uint64_t *min_pages, uint64_t *low_pages,
                    uint64_t *high_pages) {
  *min_pages = __atomic_load_n(&watermark_min, __ATOMIC_RELAXED);
  *low_pages = __atomic_load_n(&watermark_low, __ATOMIC_RELAXED);
  *high_pages = __atomic_load_n(&watermark_high, __ATOMIC_RELAXED);
}
