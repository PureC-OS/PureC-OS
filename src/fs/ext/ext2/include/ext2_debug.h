#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "../../../../kernel/syscall/syscall.h"

struct ext2_volume;

int32_t ext2_stat_path(struct ext2_volume *vol, const char *path, struct ext2_stat_info *out);
int32_t ext2_stat_ino(struct ext2_volume *vol, uint32_t ino, struct ext2_stat_info *out);
int32_t ext2_super_info(struct ext2_volume *vol, struct ext2_super_info *out);
int32_t ext2_file_blocks(struct ext2_volume *vol, const char *path, struct ext2_blocks_info *out);
int32_t ext2_inode_blocks(struct ext2_volume *vol, uint32_t ino, struct ext2_blocks_info *out);
