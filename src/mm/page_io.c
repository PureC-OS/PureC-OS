// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 */
#include "swap_area.h"
#include <io/storage/block_device.h>

static uint64_t written;
static uint64_t loaded;

static bool transfer(swap_slot_t slot, bool write, void *page) {
  uint32_t device, lba;
  return page && swap_locate(slot, &device, &lba) &&
         block_device_raw_run(device, write, lba, page, SWAP_PAGE_SECTORS);
}

bool swap_write(swap_slot_t slot, const void *page) {
  if (!transfer(slot, true, (void *)(uintptr_t)page))
    return false;
  __atomic_add_fetch(&written, 1, __ATOMIC_RELAXED);
  return true;
}

bool swap_read(swap_slot_t slot, void *page) {
  if (!transfer(slot, false, page))
    return false;
  __atomic_add_fetch(&loaded, 1, __ATOMIC_RELAXED);
  return true;
}

void swap_io_counts(uint64_t *out, uint64_t *in) {
  *out = __atomic_load_n(&written, __ATOMIC_RELAXED);
  *in = __atomic_load_n(&loaded, __ATOMIC_RELAXED);
}
