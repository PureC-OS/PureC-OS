// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 */
#pragma once
#include "ext2_types.h"
#include "../../../vfs/vfs_ops.h"

bool ext2_inode_pinned(const struct ext2_volume *vol, uint32_t ino);
int32_t ext2_swap_activate(struct ext2_volume *vol, const char *path,
                           uint32_t *ino, uint32_t *device,
                           vfs_swap_page_fn add, void *arg);
void ext2_swap_deactivate(struct ext2_volume *vol, uint32_t ino);
