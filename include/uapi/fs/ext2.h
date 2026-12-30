// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 *
 * Потроха ext2 для debugfs и друзей.
 */
#pragma once
#include <stdint.h>

struct ext2_stat_info {
  uint32_t ino;
  uint16_t mode;
  uint16_t links;
  uint32_t size;
  uint32_t blocks;
  uint32_t uid;
  uint32_t gid;
  uint32_t atime;
  uint32_t ctime;
  uint32_t mtime;
  uint32_t dtime;
  uint32_t flags;
  uint32_t blocks_ptr[15];
  uint32_t generation;
  uint32_t file_acl;
  uint32_t dir_acl;
};

struct ext2_super_info {
  uint32_t total_inodes;
  uint32_t total_blocks;
  uint32_t free_blocks;
  uint32_t free_inodes;
  uint32_t block_size;
  uint32_t blocks_per_group;
  uint32_t inodes_per_group;
  uint32_t groups_count;
  uint32_t first_data_block;
  uint32_t inodes_per_block;
  uint16_t inode_size;
  uint16_t magic;
  uint32_t partition_lba;
  uint32_t state;
  uint32_t errors;
};

struct ext2_blocks_info {
  uint32_t ino;
  uint32_t logical_count;
  uint32_t blocks[64];
};
