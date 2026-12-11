#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "../../../vfs/fs_types.h"

struct ext2_volume;
struct fs_source;

bool ext2_probe_source(const struct fs_source *source, uint8_t uuid[16]);
struct ext2_volume *ext2_volume_mount(const struct fs_source *source);
void ext2_volume_release(struct ext2_volume *vol);
void ext2_volume_unmount(struct ext2_volume *vol);
bool ext2_volume_sync(struct ext2_volume *vol);
bool ext2_volume_busy(struct ext2_volume *vol);
int32_t ext2_list(struct ext2_volume *vol, const char *path, struct fs_directory_entry *entries, uint32_t capacity);
int32_t ext2_list_long(struct ext2_volume *vol, const char *path, struct fs_directory_entry_long *entries, uint32_t capacity);
