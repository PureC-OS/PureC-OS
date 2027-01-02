// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 */
#pragma once
#include <fs/vfs/vfs.h>
#include <mm/swap.h>
#include <stdbool.h>
#include <stdint.h>

#define SWAP_CLUSTER_PAGES 512U
#define SWAP_REFS_BAD UINT16_MAX

struct swap_extent {
  uint32_t page;
  uint32_t pages;
  uint32_t lba;
};

struct swap_cluster {
  uint16_t *refs;
  uint32_t taken;
};

struct swap_area {
  struct swap_area *next;
  char *name;
  uint32_t id;
  int32_t priority;
  uint32_t device;
  uint32_t pages;
  uint32_t usable;
  uint32_t used;
  uint32_t cursor;
  bool draining;
  bool is_file;
  struct vfs_swap_file file;
  struct swap_extent *extents;
  uint32_t extent_count;
  uint32_t extent_capacity;
  struct swap_cluster *clusters;
  uint32_t cluster_count;
};

bool swap_table_create(struct swap_area *area);
void swap_table_destroy(struct swap_area *area);
void swap_table_reject(struct swap_area *area, uint32_t page);

bool swap_area_add(struct swap_area *area);
void swap_area_drain(struct swap_area *area, bool draining);
bool swap_area_remove(struct swap_area *area);
uint32_t swap_area_used(const struct swap_area *area);
struct swap_area *swap_area_find(const char *name);
void swap_area_foreach(void (*visit)(const struct swap_area *area, void *context),
                       void *context);
bool swap_area_overlaps(uint32_t device, uint32_t lba, uint32_t sectors);
bool swap_locate(swap_slot_t slot, uint32_t *device, uint32_t *lba);
void swap_io_counts(uint64_t *out, uint64_t *in);
