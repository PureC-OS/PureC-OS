#pragma once

#include <stdint.h>
#include "../../../vfs/fs_types.h"

struct ext2_volume;

int32_t ext2_dir_find(struct ext2_volume *vol, uint32_t dir_ino, const char *name, uint32_t *out_ino, uint8_t *out_type);
int32_t ext2_dir_resolve(struct ext2_volume *vol, const char *path, uint32_t *out_ino);
int32_t ext2_dir_list(struct ext2_volume *vol, uint32_t dir_ino, struct fs_directory_entry *entries, uint32_t capacity);
int32_t ext2_dir_list_long(struct ext2_volume *vol, uint32_t dir_ino, struct fs_directory_entry_long *entries, uint32_t capacity);
int32_t ext2_dir_add_entry(struct ext2_volume *vol, uint32_t dir_ino, const char *name, uint32_t ino, uint8_t file_type);
int32_t ext2_dir_create(struct ext2_volume *vol, uint32_t parent_ino, const char *name);
