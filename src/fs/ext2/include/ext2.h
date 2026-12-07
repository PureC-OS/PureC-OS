#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "../../types/fs_types.h"

struct ext2_volume;

typedef void (*ext2_progress_callback)(uint32_t progress, const char *stage);

bool ext2_init(void);
bool ext2_probe_root(const uint8_t uuid[16]);
bool ext2_is_mounted(void);
const char *ext2_device_name(void);
int32_t ext2_open(const char *path);
int32_t ext2_read(int32_t descriptor, void *buffer, uint32_t count);
int64_t ext2_seek(int32_t descriptor, int64_t offset, uint32_t whence);
int32_t ext2_close(int32_t descriptor);
int32_t ext2_delete(const char *path);
int32_t ext2_rename(const char *path, const char *new_name);
int32_t ext2_move(const char *path, const char *destination_directory);
int32_t ext2_list(struct ext2_volume *vol, const char *path, struct fs_directory_entry *entries, uint32_t capacity);
int32_t ext2_list_long(struct ext2_volume *vol, const char *path, struct fs_directory_entry_long *entries, uint32_t capacity);
int32_t ext2_create_file(const char *path);
int32_t ext2_write_file(const char *path, const void *buffer, uint32_t count);
int32_t ext2_append_file(const char *path, const void *buffer, uint32_t count);
int32_t ext2_create_directory(const char *path);
int32_t ext2_format_device(const char *device_name, const char *serial_confirmation, const char *erase_confirmation);
int32_t ext2_format_device_force(const char *device_name, const char *serial_confirmation);
int32_t ext2_format_partition_device(const char *device_name, uint32_t number, const char *serial_confirmation, const char *erase_confirmation);
bool ext2_mount_specific(const char *device);
