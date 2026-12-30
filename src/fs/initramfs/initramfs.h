#pragma once

#include <uapi/fs/fs_types.h>
#include <stdbool.h>
#include <stdint.h>

#define INITRAMFS_BOOT_PATH "/boot/initramfs.cpio"
#define INITRAMFS_ESP_ALIAS "/boot/initra~1.cpi"
#define INITRAMFS_ESP_ALIAS_NAME "INITRA~1.CPI"
bool initramfs_boot_image(const void **data, uint64_t *size);
bool initramfs_mount(void);
bool initramfs_is_mounted(void);
uint64_t initramfs_release(void);
bool initramfs_find_meta(const char *path, uint32_t *mode, uint32_t *uid,
                         uint32_t *gid);
bool initramfs_directory_exists(const char *path);
bool initramfs_find(const char *path, const void **data, uint32_t *size);
int32_t initramfs_list(const char *path, struct fs_directory_entry *entries,
                       uint32_t capacity);
int32_t initramfs_list_long(const char *path,
                            struct fs_directory_entry_long *entries,
                            uint32_t capacity);
