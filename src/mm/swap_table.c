// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 */
#include "swap_area.h"
#include <kernel/sync/spinlock.h>
#include <lib/string.h>
#include <mm/kmalloc.h>

static spinlock_t lock = SPINLOCK_INIT;
static struct swap_area *by_id[SWAP_AREAS];
static struct swap_area *by_priority;
static int32_t lowest_priority = -1;

static uint32_t cluster_pages(const struct swap_area *area, uint32_t cluster) {
  uint32_t left = area->pages - cluster * SWAP_CLUSTER_PAGES;
  return left < SWAP_CLUSTER_PAGES ? left : SWAP_CLUSTER_PAGES;
}

static uint16_t *refs_of(const struct swap_area *area, uint32_t page) {
  return &area->clusters[page / SWAP_CLUSTER_PAGES]
              .refs[page % SWAP_CLUSTER_PAGES];
}

void swap_table_destroy(struct swap_area *area) {
  for (uint32_t index = 0; area->clusters && index < area->cluster_count; index++)
    kfree(area->clusters[index].refs);
  kfree(area->clusters);
  area->clusters = 0;
}

bool swap_table_create(struct swap_area *area) {
  area->cluster_count =
      (uint32_t)(((uint64_t)area->pages + SWAP_CLUSTER_PAGES - 1) /
                 SWAP_CLUSTER_PAGES);
  area->clusters = kcalloc(area->cluster_count, sizeof(*area->clusters));
  if (!area->clusters)
    return false;
  for (uint32_t index = 0; index < area->cluster_count; index++) {
    area->clusters[index].refs = kcalloc(SWAP_CLUSTER_PAGES, sizeof(uint16_t));
    if (!area->clusters[index].refs) {
      swap_table_destroy(area);
      return false;
    }
  }
  area->usable = area->pages;
  area->used = 0;
  area->cursor = 0;
  swap_table_reject(area, 0);
  return true;
}

void swap_table_reject(struct swap_area *area, uint32_t page) {
  uint16_t *refs = refs_of(area, page);
  if (*refs == SWAP_REFS_BAD)
    return;
  *refs = SWAP_REFS_BAD;
  area->clusters[page / SWAP_CLUSTER_PAGES].taken++;
  area->usable--;
}

bool swap_area_add(struct swap_area *area) {
  uint64_t flags = spin_lock_irqsave(&lock);
  uint32_t id = 0;
  while (id < SWAP_AREAS && by_id[id])
    id++;
  if (id == SWAP_AREAS) {
    spin_unlock_irqrestore(&lock, flags);
    return false;
  }
  area->id = id;
  if (area->priority < 0)
    area->priority = --lowest_priority;
  struct swap_area **link = &by_priority;
  while (*link && (*link)->priority >= area->priority)
    link = &(*link)->next;
  area->next = *link;
  __atomic_store_n(link, area, __ATOMIC_RELEASE);
  by_id[id] = area;
  spin_unlock_irqrestore(&lock, flags);
  return true;
}

void swap_area_drain(struct swap_area *area, bool draining) {
  uint64_t flags = spin_lock_irqsave(&lock);
  area->draining = draining;
  spin_unlock_irqrestore(&lock, flags);
}

bool swap_area_remove(struct swap_area *area) {
  uint64_t flags = spin_lock_irqsave(&lock);
  bool idle = area->draining && !area->used;
  if (idle) {
    struct swap_area **link = &by_priority;
    while (*link && *link != area)
      link = &(*link)->next;
    if (*link)
      __atomic_store_n(link, area->next, __ATOMIC_RELEASE);
    by_id[area->id] = 0;
  }
  spin_unlock_irqrestore(&lock, flags);
  return idle;
}

uint32_t swap_area_used(const struct swap_area *area) {
  return __atomic_load_n(&area->used, __ATOMIC_ACQUIRE);
}

struct swap_area *swap_area_find(const char *name) {
  uint64_t flags = spin_lock_irqsave(&lock);
  struct swap_area *area = by_priority;
  while (area && strcmp(area->name, name) != 0)
    area = area->next;
  spin_unlock_irqrestore(&lock, flags);
  return area;
}

void swap_area_foreach(void (*visit)(const struct swap_area *area, void *context),
                       void *context) {
  uint64_t flags = spin_lock_irqsave(&lock);
  for (struct swap_area *area = by_priority; area; area = area->next)
    visit(area, context);
  spin_unlock_irqrestore(&lock, flags);
}

bool swap_area_overlaps(uint32_t device, uint32_t lba, uint32_t sectors) {
  bool hit = false;
  uint64_t end = (uint64_t)lba + sectors;
  uint64_t flags = spin_lock_irqsave(&lock);
  for (struct swap_area *area = by_priority; area && !hit; area = area->next) {
    if (area->device != device)
      continue;
    for (uint32_t index = 0; index < area->extent_count && !hit; index++) {
      const struct swap_extent *extent = &area->extents[index];
      uint64_t last =
          (uint64_t)extent->lba + (uint64_t)extent->pages * SWAP_PAGE_SECTORS;
      hit = extent->lba < end && lba < last;
    }
  }
  spin_unlock_irqrestore(&lock, flags);
  return hit;
}

bool swap_enabled(void) {
  return __atomic_load_n(&by_priority, __ATOMIC_ACQUIRE) != 0;
}

static uint32_t area_take_locked(struct swap_area *area) {
  if (area->draining || area->used >= area->usable)
    return 0;
  uint32_t start = area->cursor / SWAP_CLUSTER_PAGES;
  for (uint32_t step = 0; step <= area->cluster_count; step++) {
    uint32_t index = (start + step) % area->cluster_count;
    struct swap_cluster *cluster = &area->clusters[index];
    uint32_t pages = cluster_pages(area, index);
    if (cluster->taken >= pages)
      continue;
    for (uint32_t page = step ? 0 : area->cursor % SWAP_CLUSTER_PAGES;
         page < pages; page++) {
      if (cluster->refs[page])
        continue;
      cluster->refs[page] = 1;
      cluster->taken++;
      __atomic_store_n(&area->used, area->used + 1, __ATOMIC_RELEASE);
      uint32_t found = index * SWAP_CLUSTER_PAGES + page;
      area->cursor = found + 1 < area->pages ? found + 1 : 0;
      return found;
    }
  }
  return 0;
}

swap_slot_t swap_alloc(void) {
  swap_slot_t slot = 0;
  uint64_t flags = spin_lock_irqsave(&lock);
  for (struct swap_area *area = by_priority; area && !slot; area = area->next) {
    uint32_t page = area_take_locked(area);
    if (page)
      slot = ((swap_slot_t)area->id << SWAP_AREA_SHIFT) | page;
  }
  spin_unlock_irqrestore(&lock, flags);
  return slot;
}

static struct swap_area *area_of_locked(swap_slot_t slot) {
  uint32_t id = swap_slot_area(slot);
  struct swap_area *area = id < SWAP_AREAS ? by_id[id] : 0;
  uint32_t page = swap_slot_page(slot);
  return area && page && page < area->pages ? area : 0;
}

bool swap_dup(swap_slot_t slot) {
  uint64_t flags = spin_lock_irqsave(&lock);
  struct swap_area *area = area_of_locked(slot);
  uint16_t *refs = area ? refs_of(area, swap_slot_page(slot)) : 0;
  bool ok = refs && *refs && *refs < SWAP_REFS_BAD - 1;
  if (ok)
    (*refs)++;
  spin_unlock_irqrestore(&lock, flags);
  return ok;
}

static void slot_drop(swap_slot_t slot, bool bad) {
  uint64_t flags = spin_lock_irqsave(&lock);
  struct swap_area *area = area_of_locked(slot);
  uint32_t page = swap_slot_page(slot);
  uint16_t *refs = area ? refs_of(area, page) : 0;
  if (refs && *refs && *refs != SWAP_REFS_BAD && --*refs == 0) {
    area->clusters[page / SWAP_CLUSTER_PAGES].taken--;
    if (bad)
      swap_table_reject(area, page);
    __atomic_store_n(&area->used, area->used - 1, __ATOMIC_RELEASE);
  }
  spin_unlock_irqrestore(&lock, flags);
}

void swap_free(swap_slot_t slot) { slot_drop(slot, false); }

void swap_mark_bad(swap_slot_t slot) { slot_drop(slot, true); }

bool swap_locate(swap_slot_t slot, uint32_t *device, uint32_t *lba) {
  bool found = false;
  uint64_t flags = spin_lock_irqsave(&lock);
  struct swap_area *area = area_of_locked(slot);
  uint32_t page = swap_slot_page(slot);
  uint32_t low = 0;
  uint32_t high = area ? area->extent_count : 0;
  while (low < high) {
    uint32_t middle = low + (high - low) / 2;
    const struct swap_extent *extent = &area->extents[middle];
    if (page < extent->page) {
      high = middle;
    } else if (page - extent->page >= extent->pages) {
      low = middle + 1;
    } else {
      *device = area->device;
      *lba = extent->lba + (page - extent->page) * SWAP_PAGE_SECTORS;
      found = true;
      break;
    }
  }
  spin_unlock_irqrestore(&lock, flags);
  return found;
}

static void add_info(const struct swap_area *area, void *context) {
  struct swap_info *info = context;
  info->enabled = true;
  info->total_pages += area->usable;
  info->used_pages += area->used;
}

void swap_info_get(struct swap_info *out) {
  memset(out, 0, sizeof(*out));
  swap_area_foreach(add_info, out);
  swap_io_counts(&out->pages_out, &out->pages_in);
}
