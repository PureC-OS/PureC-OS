#pragma once
#include <stdbool.h>
#include <stdint.h>

enum rootfs_status
{
  ROOTFS_PENDING = 0,
  ROOTFS_LIVE,
  ROOTFS_MOUNTED,
  ROOTFS_BAD_PARAM,
  ROOTFS_NO_DISKS,
  ROOTFS_NO_FS_DRIVER,
  ROOTFS_UUID_NOT_FOUND,
  ROOTFS_MOUNT_FAILED,
  ROOTFS_NO_INIT,
};

void rootfs_set_status(enum rootfs_status status, const char *detail);
enum rootfs_status rootfs_status(void);
bool rootfs_failed(void);
const char *rootfs_status_name(enum rootfs_status status);
const char *rootfs_uuid_text(void);
bool rootfs_set_uuid_override(const char *text);
uint32_t rootfs_describe(char *out, uint32_t capacity);
