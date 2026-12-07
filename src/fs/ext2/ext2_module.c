#include "include/ext2.h"
#include "include/ext2_bcache.h"
#include "include/ext2_block.h"
#include "include/ext2_debug.h"
#include "include/ext2_format.h"
#include "include/ext2_meta.h"
#include "include/ext2_super.h"
#include "include/ext2_types.h"
#include "../fs_registry.h"
#include "../../lib/string.h"

extern const struct vfs_fs_ops ext2_vfs_ops;

static bool ext2_driver_open_device(const char *device,
                                    const struct vfs_fs_ops **ops,
                                    void **context) {
  if (!ext2_is_mounted() || strcmp(device, ext2_device_name()) != 0)
    return false;
  *ops = &ext2_vfs_ops;
  *context = 0;
  return true;
}

static void ext2_driver_unmount(void) { ext2_volume()->mounted = false; }

static bool ext2_driver_checkpoint(void) { return ext2_bcache_checkpoint(); }

static int32_t ext2_driver_query(uint32_t kind, const char *path, uint32_t ino,
                                 void *out) {
  switch (kind) {
  case FS_QUERY_STAT_PATH:
    return ext2_stat_path(path, out);
  case FS_QUERY_STAT_INODE:
    return ext2_stat_ino(ino, out);
  case FS_QUERY_SUPER:
    return ext2_super_info(out);
  case FS_QUERY_BLOCKS_PATH:
    return ext2_file_blocks(path, out);
  case FS_QUERY_BLOCKS_INODE:
    return ext2_inode_blocks(ino, out);
  default:
    return FS_ERROR_UNSUPPORTED;
  }
}

static struct fs_driver ext2_driver = {
    .name = "ext2",
    .ops = &ext2_vfs_ops,
    .probe_root = ext2_probe_root,
    .mount_device = ext2_mount_specific,
    .is_mounted = ext2_is_mounted,
    .device_name = ext2_device_name,
    .open_device = ext2_driver_open_device,
    .format_device = ext2_format_device,
    .format_partition = ext2_format_partition_device,
    .format_at = ext2_format_at,
    .mount_at = ext2_super_mount_at,
    .unmount = ext2_driver_unmount,
    .set_meta = ext2_meta_set,
    .checkpoint = ext2_driver_checkpoint,
    .tick = ext2_bcache_tick,
    .query = ext2_driver_query,
};

void module_init(void) { (void)register_filesystem(&ext2_driver); }
