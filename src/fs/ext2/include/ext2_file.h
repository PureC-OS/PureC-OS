#pragma once

#include <stdint.h>

struct ext2_volume;

int32_t ext2_file_open(struct ext2_volume *vol, const char *path);
int32_t ext2_file_read(struct ext2_volume *vol, int32_t descriptor, void *buffer, uint32_t count);
int64_t ext2_file_seek(struct ext2_volume *vol, int32_t descriptor, int64_t offset, uint32_t whence);
int32_t ext2_file_close(struct ext2_volume *vol, int32_t descriptor);
int32_t ext2_file_create(struct ext2_volume *vol, const char *path);
int32_t ext2_file_write(struct ext2_volume *vol, const char *path, const void *buffer, uint32_t count);
int32_t ext2_file_append(struct ext2_volume *vol, const char *path, const void *buffer, uint32_t count);
int32_t ext2_file_create_dir(struct ext2_volume *vol, const char *path);
void ext2_file_handles_reset(void);
bool ext2_file_inode_open(struct ext2_volume *vol, uint32_t ino);
int32_t ext2_file_pwrite(struct ext2_volume *vol, int32_t descriptor, uint64_t offset, const void *buffer, uint32_t count);
int32_t ext2_file_truncate(struct ext2_volume *vol, int32_t descriptor, uint64_t length);
int32_t ext2_file_size(struct ext2_volume *vol, int32_t descriptor, uint64_t *size);
