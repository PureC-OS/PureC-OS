#include "include/ext2.h"
#include <uapi/fs/fs_types.h>
#include "include/ext2_bcache.h"
#include "include/ext2_debug.h"
#include "include/ext2_format.h"
#include "include/ext2_meta.h"
#include "include/ext2_types.h"
#include "../../vfs/fs_registry.h"

extern const struct vfs_fs_ops ext2_vfs_ops;

static void *ext2_driver_mount(const struct fs_source *source, uint32_t flags) {
  (void)flags;
  return ext2_volume_mount(source);
}

static void ext2_driver_unmount(void *context) {
  ext2_volume_unmount(context);
}

static bool ext2_driver_sync(void *context) { return ext2_volume_sync(context); }

static void ext2_driver_tick(void *context) { ext2_bcache_tick(context); }

static bool ext2_driver_busy(void *context) { return ext2_volume_busy(context); }

static bool ext2_driver_probe(const struct fs_source *source, uint8_t uuid[16]) {
  return ext2_probe_source(source, uuid);
}

static int32_t ext2_driver_format(const struct fs_source *source) {
  return ext2_format_source(source);
}

static int32_t ext2_driver_set_meta(void *context, const char *path,
                                    int32_t mode, uint32_t uid, uint32_t gid) {
  return ext2_meta_set(context, path, mode, uid, gid);
}

static int32_t ext2_driver_query(void *context, uint32_t kind, const char *path,
                                 uint32_t ino, void *out) {
  switch (kind) {
  case FS_QUERY_STAT_PATH:
    return ext2_stat_path(context, path, out);
  case FS_QUERY_STAT_INODE:
    return ext2_stat_ino(context, ino, out);
  case FS_QUERY_SUPER:
    return ext2_super_info(context, out);
  case FS_QUERY_BLOCKS_PATH:
    return ext2_file_blocks(context, path, out);
  case FS_QUERY_BLOCKS_INODE:
    return ext2_inode_blocks(context, ino, out);
  default:
    return FS_ERROR_UNSUPPORTED;
  }
}

static struct fs_driver ext2_driver = {
    .name = "ext2",
    .ops = &ext2_vfs_ops,
    .mount = ext2_driver_mount,
    .unmount = ext2_driver_unmount,
    .sync = ext2_driver_sync,
    .tick = ext2_driver_tick,
    .tick_global = ext2_bcache_tick_global,
    .busy = ext2_driver_busy,
    .query = ext2_driver_query,
    .set_meta = ext2_driver_set_meta,
    .probe = ext2_driver_probe,
    .format = ext2_driver_format,
};

void module_init(void) { (void)register_filesystem(&ext2_driver); }
