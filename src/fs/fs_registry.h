#pragma once

#include "vfs_ops.h"
#include "../io/storage/storage_types.h"
#include <stdbool.h>
#include <stdint.h>

#define FS_QUERY_STAT_PATH 1
#define FS_QUERY_STAT_INODE 2
#define FS_QUERY_SUPER 3
#define FS_QUERY_BLOCKS_PATH 4
#define FS_QUERY_BLOCKS_INODE 5

#define FS_INSTANCE_READ_ONLY 1u

struct fs_source {
  char device[STORAGE_DEVICE_NAME_CAPACITY];
  uint32_t index;
  uint32_t lba;
  uint32_t sectors;
};

struct fs_driver;

struct fs_instance {
  struct fs_driver *driver;
  void *context;
  struct fs_source source;
  uint32_t refcount;
  uint32_t flags;
  struct fs_instance *next;
};

struct fs_driver {
  const char *name;
  const char *alias;
  const struct vfs_fs_ops *ops;
  void *(*mount)(const struct fs_source *source, uint32_t flags);
  void (*unmount)(void *context);
  bool (*sync)(void *context);
  void (*tick)(void *context);
  void (*tick_global)(void);
  bool (*busy)(void *context);
  int32_t (*query)(void *context, uint32_t kind, const char *path,
                   uint32_t ino, void *out);
  int32_t (*set_meta)(void *context, const char *path, int32_t mode,
                      uint32_t uid, uint32_t gid);
  bool (*probe)(const struct fs_source *source, uint8_t uuid[16]);
  int32_t (*format)(const struct fs_source *source);
  bool (*open_device)(const char *device, const struct vfs_fs_ops **ops,
                      void **context);
  bool (*mount_boot)(void);
  bool (*mount_boot_device)(uint32_t device);
  struct fs_driver *next;
};

bool register_filesystem(struct fs_driver *driver);
bool unregister_filesystem(struct fs_driver *driver);
struct fs_driver *fs_driver_find(const char *name);
struct fs_driver *fs_driver_request(const char *name);
struct fs_driver *fs_driver_first(void);
bool fs_driver_mount_boot(void);
bool fs_driver_mount_boot_device(uint32_t device);

bool fs_source_read(struct fs_source *source, uint32_t sector, void *buffer,
                    uint32_t count);
bool fs_source_write(struct fs_source *source, uint32_t sector,
                     const void *buffer, uint32_t count);
bool fs_source_flush(struct fs_source *source);

int32_t fs_source_resolve(const char *name, struct fs_source *out,
                          bool *whole_device);

struct fs_instance *fs_instance_get(struct fs_driver *driver,
                                    const struct fs_source *source,
                                    uint32_t flags);
struct fs_instance *fs_instance_get_device(struct fs_driver *driver,
                                           const char *name, uint32_t flags);
struct fs_instance *fs_instance_probe_root(void);
struct fs_instance *fs_instance_ref(struct fs_instance *instance);
void fs_instance_put(struct fs_instance *instance);
bool fs_instance_sync(struct fs_instance *instance);
bool fs_instance_busy(struct fs_instance *instance);
bool fs_instance_overlaps(const char *device, uint32_t lba, uint32_t sectors);
void fs_instance_foreach(void (*visit)(const struct fs_instance *instance,
                                       void *arg),
                         void *arg);
bool fs_instances_sync(void);
void fs_instances_tick(void);

int32_t fs_driver_format_source(struct fs_driver *driver,
                                const struct fs_source *source);
int32_t fs_driver_format_device(struct fs_driver *driver, const char *device,
                                const char *serial, const char *erase);
int32_t fs_driver_format_partition(struct fs_driver *driver, const char *disk,
                                   uint32_t number, const char *serial,
                                   const char *erase);
