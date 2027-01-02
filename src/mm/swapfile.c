// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 */
#include "swap_area.h"
#include <fs/vfs/fs_registry.h>
#include <io/storage/block_device.h>
#include <kernel/klog.h>
#include <kernel/process/scheduler.h>
#include <kernel/sync/mutex.h>
#include <lib/format.h>
#include <lib/string.h>
#include <mm/kmalloc.h>
#include <mm/oom.h>
#include <mm/pmm.h>
#include <mm/vmm.h>
#include <uapi/drivers/storage_types.h>
#include <uapi/fs/fs_types.h>
#include <uapi/kernel/errno.h>
#include <uapi/mm/swap.h>

#define LEGACY_MAGIC "PURESWAP"
#define LEGACY_MAGIC_BYTES 8U
#define LEGACY_VERSION 1U
#define DRAIN_STALL_MS 5000U
#define DRAIN_PAUSE_MS 10U

struct legacy_header {
  char magic[LEGACY_MAGIC_BYTES];
  uint32_t version;
  uint32_t pages;
  uint32_t page_bytes;
};

const uint8_t swap_gpt_type_guid[16] = {0x6D, 0xFD, 0x57, 0x06, 0xAB, 0xA4,
                                        0xC4, 0x43, 0x84, 0xE5, 0x09, 0x33,
                                        0xC8, 0x4B, 0x4F, 0x4F};

static mutex_t control;

static void area_destroy(struct swap_area *area) {
  if (area->is_file)
    vfs_swap_deactivate(&area->file);
  swap_table_destroy(area);
  kfree(area->extents);
  kfree(area->name);
  kfree(area);
}

static struct swap_area *area_new(const char *name, int32_t priority) {
  struct swap_area *area = kzalloc(sizeof(*area));
  if (!area)
    return 0;
  area->priority = priority;
  area->name = kstrdup(name);
  if (!area->name) {
    kfree(area);
    return 0;
  }
  return area;
}

static bool extent_add(struct swap_area *area, uint32_t page, uint32_t pages,
                       uint32_t lba) {
  struct swap_extent *last =
      area->extent_count ? &area->extents[area->extent_count - 1] : 0;
  if (last && last->page + last->pages == page &&
      (uint64_t)last->lba + (uint64_t)last->pages * SWAP_PAGE_SECTORS == lba) {
    last->pages += pages;
    return true;
  }
  if (area->extent_count == area->extent_capacity) {
    uint32_t capacity = area->extent_capacity ? area->extent_capacity * 2 : 8;
    struct swap_extent *grown =
        krealloc(area->extents, capacity * sizeof(*grown));
    if (!grown)
      return false;
    area->extents = grown;
    area->extent_capacity = capacity;
  }
  area->extents[area->extent_count++] =
      (struct swap_extent){.page = page, .pages = pages, .lba = lba};
  return true;
}

static bool file_page(void *context, uint32_t page, uint32_t lba) {
  return extent_add(context, page, 1, lba);
}

static uint32_t extent_pages(const struct swap_area *area) {
  if (!area->extent_count)
    return 0;
  const struct swap_extent *last = &area->extents[area->extent_count - 1];
  return last->page + last->pages;
}

static bool header_legacy(const void *page, uint32_t capacity, uint32_t *pages) {
  const struct legacy_header *header = page;
  *pages = header->pages;
  return memcmp(header->magic, LEGACY_MAGIC, LEGACY_MAGIC_BYTES) == 0 &&
         header->version == LEGACY_VERSION &&
         header->page_bytes == SWAP_PAGE_BYTES && header->pages >= 2 &&
         header->pages <= capacity;
}

static bool header_standard(const void *page, uint32_t capacity,
                            uint32_t *pages) {
  const struct kswap_header *header = page;
  const uint32_t room =
      (KSWAP_MAGIC_OFFSET - sizeof(*header)) / sizeof(header->bad_pages[0]);
  if (memcmp((const uint8_t *)page + KSWAP_MAGIC_OFFSET, KSWAP_MAGIC,
             KSWAP_MAGIC_BYTES) != 0 ||
      header->version != KSWAP_VERSION || !header->last_page ||
      header->last_page >= capacity || header->bad_count > room)
    return false;
  *pages = header->last_page + 1;
  for (uint32_t index = 0; index < header->bad_count; index++)
    if (!header->bad_pages[index] || header->bad_pages[index] >= *pages)
      return false;
  return true;
}

static int64_t area_start(struct swap_area *area, bool legacy_only) {
  uint32_t capacity = extent_pages(area);
  if (capacity < 2 || area->extents[0].page != 0)
    return -KERR_INVAL;
  void *page = kmalloc(SWAP_PAGE_BYTES);
  if (!page)
    return -KERR_NOMEM;
  int64_t status = -KERR_INVAL;
  bool standard = false;
  if (!block_device_raw_run(area->device, false, area->extents[0].lba, page,
                            SWAP_PAGE_SECTORS))
    status = -KERR_IO;
  else if (header_legacy(page, capacity, &area->pages))
    status = 0;
  else if (!legacy_only && header_standard(page, capacity, &area->pages)) {
    standard = true;
    status = 0;
  }
  if (status == 0 && !swap_table_create(area))
    status = -KERR_NOMEM;
  if (status == 0) {
    const struct kswap_header *header = page;
    for (uint32_t index = 0; standard && index < header->bad_count; index++)
      swap_table_reject(area, header->bad_pages[index]);
    uint32_t expected = 0;
    for (uint32_t index = 0; index < area->extent_count; index++) {
      const struct swap_extent *extent = &area->extents[index];
      for (; expected < extent->page && expected < area->pages; expected++)
        swap_table_reject(area, expected);
      expected = extent->page + extent->pages;
    }
    if (!area->usable)
      status = -KERR_INVAL;
  }
  kfree(page);
  if (status == 0 && !swap_area_add(area))
    status = -KERR_PERM;
  if (status == 0)
    klogf(KLOG_OK, "swap: %s on, %u pages (%u MiB), priority %d, %u extents",
          area->name, area->usable, area->usable / 256U, area->priority,
          area->extent_count);
  return status;
}

static int64_t device_on(const char *name, const struct fs_source *source,
                         int32_t priority, bool legacy_only) {
  struct storage_device_info info;
  if (!block_device_get_info(source->index, &info))
    return -KERR_NODEV;
  if (info.sector_size != BLOCK_SECTOR_SIZE)
    return -KERR_INVAL;
  if (!info.writable)
    return -KERR_ACCES;
  if (fs_instance_overlaps(source->device, source->lba, source->sectors) ||
      swap_area_overlaps(source->index, source->lba, source->sectors))
    return -KERR_BUSY;
  struct swap_area *area = area_new(name, priority);
  if (!area)
    return -KERR_NOMEM;
  area->device = source->index;
  int64_t status = -KERR_NOMEM;
  if (source->sectors < SWAP_PAGE_SECTORS)
    status = -KERR_INVAL;
  else if (extent_add(area, 0, source->sectors / SWAP_PAGE_SECTORS, source->lba))
    status = area_start(area, legacy_only);
  if (status < 0)
    area_destroy(area);
  return status;
}

static int64_t file_error(int32_t status) {
  switch (status) {
  case FS_ERROR_NOT_FOUND:
    return -KERR_NOENT;
  case FS_ERROR_DENIED:
    return -KERR_ACCES;
  case FS_ERROR_BUSY:
    return -KERR_BUSY;
  case FS_ERROR_UNSUPPORTED:
    return -KERR_OPNOTSUPP;
  case FS_ERROR_NO_SPACE:
    return -KERR_NOMEM;
  case FS_ERROR_IO:
    return -KERR_IO;
  default:
    return -KERR_INVAL;
  }
}

static int64_t file_on(const char *path, int32_t priority) {
  struct swap_area *area = area_new(path, priority);
  if (!area)
    return -KERR_NOMEM;
  int32_t opened = vfs_swap_activate(path, &area->file, file_page, area);
  if (opened < 0) {
    area_destroy(area);
    return file_error(opened);
  }
  area->is_file = true;
  area->device = area->file.device;
  int64_t status = area_start(area, false);
  if (status < 0)
    area_destroy(area);
  return status;
}

static const char *device_name(const char *path) {
  return strncmp(path, "/dev/", 5) == 0 ? path + 5 : 0;
}

int64_t swap_on(const char *path, uint32_t flags) {
  if (flags & ~(uint32_t)(KSWAP_FLAG_PREFER | KSWAP_FLAG_PRIO_MASK))
    return -KERR_INVAL;
  int32_t priority = flags & KSWAP_FLAG_PREFER
                         ? (int32_t)(flags & KSWAP_FLAG_PRIO_MASK)
                         : -1;
  MUTEX_SCOPE(&control);
  if (swap_area_find(path))
    return -KERR_BUSY;
  const char *device = device_name(path);
  if (!device)
    return file_on(path, priority);
  struct fs_source source;
  if (fs_source_resolve(device, &source, 0) < 0)
    return -KERR_NOENT;
  return device_on(path, &source, priority, false);
}

static int64_t drain(struct swap_area *area) {
  uint64_t room = pmm_available_bytes() / PMM_PAGE_SIZE;
  if (swap_area_used(area) + oom_kernel_reserve_pages() > room)
    return -KERR_NOMEM;
  swap_area_drain(area, true);
  uint32_t left = swap_area_used(area);
  uint32_t stalled = 0;
  while (!swap_area_remove(area)) {
    if (!vmm_swap_unuse(area->id))
      return -KERR_IO;
    uint32_t now = swap_area_used(area);
    stalled = now < left ? 0 : stalled + DRAIN_PAUSE_MS;
    left = now;
    if (stalled >= DRAIN_STALL_MS)
      return -KERR_BUSY;
    if (now)
      scheduler_sleep(DRAIN_PAUSE_MS);
  }
  return 0;
}

int64_t swap_off(const char *path) {
  MUTEX_SCOPE(&control);
  struct swap_area *area = swap_area_find(path);
  if (!area)
    return -KERR_INVAL;
  int64_t status = drain(area);
  if (status < 0) {
    swap_area_drain(area, false);
    klogf(KLOG_WARN, "swap: %s stays on, %u pages still there", area->name,
          swap_area_used(area));
    return status;
  }
  klogf(KLOG_OK, "swap: %s off", area->name);
  area_destroy(area);
  return 0;
}

bool swap_overlaps(uint32_t device_index, uint32_t lba, uint32_t sectors) {
  return swap_area_overlaps(device_index, lba, sectors);
}

bool swap_format(uint32_t device_index, uint32_t start_lba, uint32_t sectors) {
  if (sectors < SWAP_MIN_PARTITION_SECTORS)
    return false;
  struct legacy_header *header = kzalloc(SWAP_PAGE_BYTES);
  if (!header)
    return false;
  memcpy(header->magic, LEGACY_MAGIC, LEGACY_MAGIC_BYTES);
  header->version = LEGACY_VERSION;
  header->pages = sectors / SWAP_PAGE_SECTORS;
  header->page_bytes = SWAP_PAGE_BYTES;
  bool ok = block_device_raw_run(device_index, true, start_lba, header,
                                 SWAP_PAGE_SECTORS);
  if (ok)
    klogf(KLOG_OK, "swap: formatted %u pages (%u MiB) at lba %u", header->pages,
          header->pages / 256U, start_lba);
  kfree(header);
  return ok;
}

struct probe {
  const struct storage_device_info *info;
  uint32_t index;
};

static bool probe_partition(const struct block_partition *partition, void *arg) {
  const struct probe *probe = arg;
  if (!partition->gpt ||
      memcmp(partition->type, swap_gpt_type_guid, sizeof(partition->type)) != 0)
    return false;
  struct fs_source source = {.index = probe->index,
                             .lba = partition->lba,
                             .sectors = partition->sectors};
  strncpy(source.device, probe->info->name, sizeof(source.device) - 1);
  char name[sizeof(source.device) + 20];
  kformat(name, sizeof(name), "/dev/%s%u", source.device, partition->number);
  (void)device_on(name, &source, -1, true);
  return false;
}

void swap_probe(void) {
  MUTEX_SCOPE(&control);
  for (uint32_t index = 0; index < block_device_count(); index++) {
    struct storage_device_info info;
    if (!block_device_get_info(index, &info) ||
        (info.transport != STORAGE_TRANSPORT_ATA_PIO &&
         info.transport != STORAGE_TRANSPORT_AHCI))
      continue;
    struct probe probe = {.info = &info, .index = index};
    (void)block_partition_scan(index, probe_partition, &probe);
  }
  if (!swap_enabled())
    klog(KLOG_INFO, "swap: no swap partition found");
}

static void show_area(const struct swap_area *area, void *context) {
  seq_printf(context, "%-39s %-10s %10llu %10llu %d\n", area->name,
             area->is_file ? "file" : "partition",
             (unsigned long long)area->usable * 4,
             (unsigned long long)area->used * 4, area->priority);
}

void swap_show(struct seq_out *out) {
  seq_printf(out, "%-39s %-10s %10s %10s %s\n", "Filename", "Type", "Size",
             "Used", "Priority");
  swap_area_foreach(show_area, out);
}
