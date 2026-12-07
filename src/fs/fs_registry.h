#pragma once

#include "vfs_ops.h"
#include <stdbool.h>
#include <stdint.h>

#define FS_QUERY_STAT_PATH 1
#define FS_QUERY_STAT_INODE 2
#define FS_QUERY_SUPER 3
#define FS_QUERY_BLOCKS_PATH 4
#define FS_QUERY_BLOCKS_INODE 5

struct fs_driver {
  const char *name;
  const char *alias;
  const struct vfs_fs_ops *ops;
  bool (*probe_root)(const uint8_t uuid[16]);
  bool (*mount_device)(const char *device);
  bool (*is_mounted)(void);
  const char *(*device_name)(void);
  bool (*open_device)(const char *device, const struct vfs_fs_ops **ops,
                      void **context);
  bool (*mount_boot)(void);
  bool (*mount_boot_device)(uint32_t device);
  int32_t (*format_device)(const char *device, const char *serial,
                           const char *erase);
  int32_t (*format_partition)(const char *disk, uint32_t number,
                              const char *serial, const char *erase);
  int32_t (*format_at)(uint32_t lba, uint32_t sectors);
  bool (*mount_at)(uint32_t lba);
  void (*unmount)(void);
  int32_t (*set_meta)(const char *path, int32_t mode, uint32_t uid,
                      uint32_t gid);
  bool (*checkpoint)(void);
  void (*tick)(void);
  int32_t (*query)(uint32_t kind, const char *path, uint32_t ino, void *out);
  struct fs_driver *next;
};

bool register_filesystem(struct fs_driver *driver);
bool unregister_filesystem(struct fs_driver *driver);
struct fs_driver *fs_driver_find(const char *name);
struct fs_driver *fs_driver_request(const char *name);
struct fs_driver *fs_driver_first(void);
struct fs_driver *fs_driver_root(void);
struct fs_driver *fs_driver_probe_root(void);
struct fs_driver *fs_driver_with_format(void);
bool fs_driver_mount_boot(void);
bool fs_driver_mount_boot_device(uint32_t device);
bool fs_driver_checkpoint(void);
void fs_driver_tick(void);
