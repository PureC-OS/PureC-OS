#include "pmm.h"
#include <arch/arch.h>
#include "../kernel/process/scheduler.h"
#include "../kernel/sync/spinlock.h"
static spinlock_t pmm_lock = SPINLOCK_INIT;
static uint64_t pmm_allocate_page_locked(bool zero);
static uint64_t pmm_allocate_contiguous_locked(uint64_t page_count);
static void pmm_free_contiguous_locked(uint64_t physical_address,
                                       uint64_t page_count);
static void pmm_free_page_locked(uint64_t physical_address);
static uint64_t pmm_free_bytes_locked(void);
#include "../kernel/diagnostics/klog.h"
#include "../lib/string.h"

#define PMM_MAX_PHYSICAL_BYTES (32ULL * 1024ULL * 1024ULL * 1024ULL)
#define PMM_MAX_PAGES (PMM_MAX_PHYSICAL_BYTES / PMM_PAGE_SIZE)
#define PMM_BITMAP_BYTES (PMM_MAX_PAGES / 8)
#define PMM_RESERVE_MIN_PAGES (8ULL * 1024ULL * 1024ULL / PMM_PAGE_SIZE)
#define PMM_RESERVE_MAX_PAGES (64ULL * 1024ULL * 1024ULL / PMM_PAGE_SIZE)
#define PMM_RECLAIM_BATCH 32ULL
#define PMM_RECLAIM_MAX 256ULL

static uint8_t frame_bitmap[PMM_BITMAP_BYTES];
static uint16_t *frame_refs;
static uint64_t direct_map_offset;
static uint64_t frame_limit;
static uint64_t free_frames;
static uint64_t allocation_cursor;
static bool ready;
static uint64_t cache_pages;
static uint64_t cache_reclaimable;
static uint64_t watermark_min;
static uint64_t watermark_low;
static uint64_t watermark_high;
static pmm_reclaim_fn reclaim_hook;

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
  frame_refs = 0;
  if (ready) {
    uint64_t ref_pages = (frame_limit * sizeof(uint16_t) + PMM_PAGE_SIZE - 1) /
                         PMM_PAGE_SIZE;
    uint64_t ref_phys = pmm_allocate_contiguous_locked(ref_pages);
    if (ref_phys)
      frame_refs = (uint16_t *)pmm_physical_to_virtual(ref_phys);
    else
      klogf(KLOG_ERROR, "pmm: frame reference table unavailable, COW disabled%s", "");
  }
  klogf(ready ? KLOG_OK : KLOG_ERROR,
        "pmm: managed=%llu MiB free=%llu MiB page=%u",
        (frame_limit * PMM_PAGE_SIZE) / (1024 * 1024),
        (free_frames * PMM_PAGE_SIZE) / (1024 * 1024), (uint32_t)PMM_PAGE_SIZE);
}

static uint64_t pmm_allocate_page_locked(bool zero) {
  if (!ready || !free_frames)
    return 0;
  for (uint64_t pass = 0; pass < 2; pass++) {
    uint64_t end = pass == 0 ? frame_limit : allocation_cursor;
    uint64_t begin = pass == 0 ? allocation_cursor : 1;
    for (uint64_t frame = begin; frame < end; frame++) {
      if (frame_is_used(frame))
        continue;
      set_frame(frame);
      free_frames--;
      allocation_cursor = frame + 1;
      if (zero)
        memset(pmm_physical_to_virtual(frame * PMM_PAGE_SIZE), 0,
               PMM_PAGE_SIZE);
      return frame * PMM_PAGE_SIZE;
    }
  }
  return 0;
}

static uint64_t pmm_allocate_contiguous_locked(uint64_t page_count) {
  if (!ready || !free_frames || !page_count)
    return 0;
  if (page_count == 1)
    return pmm_allocate_page_locked(true);
  if (page_count > free_frames)
    return 0;
  for (uint64_t pass = 0; pass < 2; pass++) {
    uint64_t end = pass == 0 ? frame_limit : allocation_cursor;
    uint64_t begin = pass == 0 ? allocation_cursor : 1;
    if (end < begin + page_count)
      continue;
    for (uint64_t frame = begin; frame + page_count <= end; frame++) {
      bool ok = true;
      for (uint64_t off = 0; off < page_count; off++) {
        if (frame_is_used(frame + off)) {
          ok = false;
          frame += off;
          break;
        }
      }
      if (!ok)
        continue;
      for (uint64_t off = 0; off < page_count; off++)
        set_frame(frame + off);
      free_frames -= page_count;
      allocation_cursor = frame + page_count;
      for (uint64_t off = 0; off < page_count; off++) {
        void *page = pmm_physical_to_virtual((frame + off) * PMM_PAGE_SIZE);
        memset(page, 0, PMM_PAGE_SIZE);
      }
      return frame * PMM_PAGE_SIZE;
    }
  }
  return 0;
}

static void pmm_free_contiguous_locked(uint64_t physical_address,
                                       uint64_t page_count) {
  if ((physical_address & (PMM_PAGE_SIZE - 1)) != 0 || !page_count)
    return;
  uint64_t start_frame = physical_address / PMM_PAGE_SIZE;
  if (start_frame == 0 || start_frame >= frame_limit ||
      page_count > frame_limit - start_frame)
    return;
  for (uint64_t off = 0; off < page_count; off++) {
    uint64_t frame = start_frame + off;
    if (!frame_is_used(frame))
      continue;
    clear_frame(frame);
    free_frames++;
    if (frame < allocation_cursor)
      allocation_cursor = frame;
  }
}

static void pmm_free_page_locked(uint64_t physical_address) {
  if ((physical_address & (PMM_PAGE_SIZE - 1)) != 0)
    return;
  uint64_t frame = physical_address / PMM_PAGE_SIZE;
  if (frame == 0 || frame >= frame_limit || !frame_is_used(frame))
    return;
  if (frame_refs && frame_refs[frame]) {
    frame_refs[frame]--;
    return;
  }
  clear_frame(frame);
  free_frames++;
  if (frame < allocation_cursor)
    allocation_cursor = frame;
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

uint64_t pmm_total_bytes(void) { return frame_limit * PMM_PAGE_SIZE; }
static uint64_t pmm_free_bytes_locked(void) {
  return free_frames * PMM_PAGE_SIZE;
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

static uint64_t pmm_allocate_one(bool zero) {
  uint64_t irq_flags = spin_lock_irqsave(&pmm_lock);
  uint64_t result = pmm_allocate_page_locked(zero);
  spin_unlock_irqrestore(&pmm_lock, irq_flags);
  if (result) {
    pmm_refill();
    return result;
  }
  if (!pmm_reclaim(PMM_RECLAIM_BATCH))
    return 0;
  irq_flags = spin_lock_irqsave(&pmm_lock);
  result = pmm_allocate_page_locked(zero);
  spin_unlock_irqrestore(&pmm_lock, irq_flags);
  return result;
}

uint64_t pmm_allocate_page(void) { return pmm_allocate_one(true); }

uint64_t pmm_allocate_page_nozero(void) { return pmm_allocate_one(false); }

uint64_t pmm_allocate_contiguous(uint64_t page_count) {
  uint64_t irq_flags = spin_lock_irqsave(&pmm_lock);
  uint64_t result = pmm_allocate_contiguous_locked(page_count);
  spin_unlock_irqrestore(&pmm_lock, irq_flags);
  if (result) {
    pmm_refill();
    return result;
  }
  if (!page_count || !pmm_reclaim(page_count + PMM_RECLAIM_BATCH))
    return 0;
  irq_flags = spin_lock_irqsave(&pmm_lock);
  result = pmm_allocate_contiguous_locked(page_count);
  spin_unlock_irqrestore(&pmm_lock, irq_flags);
  return result;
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
  uint64_t irq_flags = spin_lock_irqsave(&pmm_lock);
  uint64_t pages = free_frames;
  spin_unlock_irqrestore(&pmm_lock, irq_flags);
  return (pages + __atomic_load_n(&cache_reclaimable, __ATOMIC_RELAXED)) *
         PMM_PAGE_SIZE;
}

void pmm_free_contiguous(uint64_t physical_address, uint64_t page_count) {
  uint64_t irq_flags = spin_lock_irqsave(&pmm_lock);
  pmm_free_contiguous_locked(physical_address, page_count);
  spin_unlock_irqrestore(&pmm_lock, irq_flags);
}

void pmm_free_page(uint64_t physical_address) {
  uint64_t irq_flags = spin_lock_irqsave(&pmm_lock);
  pmm_free_page_locked(physical_address);
  spin_unlock_irqrestore(&pmm_lock, irq_flags);
}

uint64_t pmm_free_bytes(void) {
  uint64_t irq_flags = spin_lock_irqsave(&pmm_lock);
  uint64_t result = pmm_free_bytes_locked();
  spin_unlock_irqrestore(&pmm_lock, irq_flags);
  return result;
}

bool pmm_frame_ref(uint64_t physical_address) {
  uint64_t frame = physical_address / PMM_PAGE_SIZE;
  uint64_t irq_flags = spin_lock_irqsave(&pmm_lock);
  bool ok = false;
  if (frame_refs && frame && frame < frame_limit && frame_is_used(frame) &&
      frame_refs[frame] < UINT16_MAX) {
    frame_refs[frame]++;
    ok = true;
  }
  spin_unlock_irqrestore(&pmm_lock, irq_flags);
  return ok;
}

uint32_t pmm_frame_shared(uint64_t physical_address) {
  uint64_t frame = physical_address / PMM_PAGE_SIZE;
  uint64_t irq_flags = spin_lock_irqsave(&pmm_lock);
  uint32_t shared = (frame_refs && frame < frame_limit) ? frame_refs[frame] : 0;
  spin_unlock_irqrestore(&pmm_lock, irq_flags);
  return shared;
}

uint64_t pmm_release_range(uint64_t physical_base, uint64_t size) {
  if (!size || physical_base > UINT64_MAX - size)
    return 0;
  uint64_t begin = (physical_base + PMM_PAGE_SIZE - 1) & ~(PMM_PAGE_SIZE - 1);
  uint64_t end = (physical_base + size) & ~(PMM_PAGE_SIZE - 1);
  if (end > PMM_MAX_PHYSICAL_BYTES)
    end = PMM_MAX_PHYSICAL_BYTES;
  if (begin >= end)
    return 0;
  uint64_t released = 0;
  uint64_t irq_flags = spin_lock_irqsave(&pmm_lock);
  if (ready) {
    for (uint64_t address = begin; address < end; address += PMM_PAGE_SIZE) {
      uint64_t frame = address / PMM_PAGE_SIZE;
      if (frame == 0 || frame >= frame_limit || !frame_is_used(frame))
        continue;
      if (address >= excluded_base && address < excluded_end)
        continue;
      if (frame_refs)
        frame_refs[frame] = 0;
      clear_frame(frame);
      free_frames++;
      released++;
      if (frame < allocation_cursor)
        allocation_cursor = frame;
    }
  }
  spin_unlock_irqrestore(&pmm_lock, irq_flags);
  return released;
}
