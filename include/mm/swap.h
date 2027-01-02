// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 */
#pragma once
#include <fs/proc_dir.h>
#include <stdbool.h>
#include <stdint.h>

#define SWAP_PAGE_BYTES 4096U
#define SWAP_PAGE_SECTORS 8U
#define SWAP_MIN_PARTITION_SECTORS 16384U

typedef uint64_t swap_slot_t;

#define SWAP_AREA_SHIFT 32U
#define SWAP_AREAS 256U

static inline uint32_t swap_slot_area(swap_slot_t slot) {
  return (uint32_t)(slot >> SWAP_AREA_SHIFT);
}

static inline uint32_t swap_slot_page(swap_slot_t slot) {
  return (uint32_t)slot;
}

struct swap_info {
  bool enabled;
  uint64_t total_pages;
  uint64_t used_pages;
  uint64_t pages_out;
  uint64_t pages_in;
};

extern const uint8_t swap_gpt_type_guid[16];

bool swap_enabled(void);
swap_slot_t swap_alloc(void);
bool swap_dup(swap_slot_t slot);
void swap_free(swap_slot_t slot);
void swap_mark_bad(swap_slot_t slot);
bool swap_write(swap_slot_t slot, const void *page);
bool swap_read(swap_slot_t slot, void *page);
void swap_info_get(struct swap_info *out);

bool swap_format(uint32_t device_index, uint32_t start_lba, uint32_t sectors);
int64_t swap_on(const char *path, uint32_t flags);
int64_t swap_off(const char *path);
bool swap_overlaps(uint32_t device_index, uint32_t lba, uint32_t sectors);
void swap_probe(void);
void swap_show(struct seq_out *out);
void swap_daemon_start(void);
