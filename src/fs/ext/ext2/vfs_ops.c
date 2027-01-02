#include "include/ext2.h"
#include <uapi/fs/fs_types.h>
#include <uapi/fs/stat.h>
#include "include/ext2_super.h"
#include "include/ext2_block.h"
#include "include/ext2_dir.h"
#include "include/ext2_file.h"
#include "include/ext2_inode.h"
#include "include/ext2_meta.h"
#include "include/ext2_swap.h"
#include "include/ext2_types.h"
#include "../../vfs/vfs_ops.h"
#include "../../vfs/vfs_perm.h"
#include "../../../lib/string.h"

static bool ext2_ready(void *context) {
  struct ext2_volume *vol = context;
  return vol && vol->mounted;
}

static int32_t ext2_op_open(void *context, const char *path) {
  struct ext2_volume *vol = context;
  return ext2_file_open(vol, path);
}

static int32_t ext2_op_read(void *context, int32_t descriptor, void *buffer,
                            uint32_t count) {
  struct ext2_volume *vol = context;
  return ext2_file_read(vol, descriptor, buffer, count);
}

static int64_t ext2_op_seek(void *context, int32_t descriptor, int64_t offset,
                            uint32_t whence) {
  struct ext2_volume *vol = context;
  return ext2_file_seek(vol, descriptor, offset, whence);
}

static int32_t ext2_op_close(void *context, int32_t descriptor) {
  struct ext2_volume *vol = context;
  return ext2_file_close(vol, descriptor);
}

static int32_t ext2_op_stat(void *context, const char *path,
                            struct file_stat_info *out) {
  struct ext2_volume *vol = context;
  uint32_t ino;
  int32_t status = ext2_dir_resolve(vol, path, &ino);
  if (status < 0)
    return status;
  uint8_t inode[256];
  if (!ext2_inode_read(vol, ino, inode))
    return FS_ERROR_IO;
  out->size = ext2_read_u32(inode + 4);
  out->is_directory = ((ext2_read_u16(inode) & 0xF000) == EXT2_S_IFDIR) ? 1 : 0;
  out->reserved = 0;
  return 0;
}

static int32_t ext2_op_list(void *context, const char *path,
                            struct fs_directory_entry *entries,
                            uint32_t capacity) {
  struct ext2_volume *vol = context;
  return ext2_list(vol, path, entries, capacity);
}

static int32_t ext2_op_list_long(void *context, const char *path,
                                 struct fs_directory_entry_long *entries,
                                 uint32_t capacity) {
  struct ext2_volume *vol = context;
  return ext2_list_long(vol, path, entries, capacity);
}

static int32_t ext2_op_create_file(void *context, const char *path) {
  struct ext2_volume *vol = context;
  return ext2_file_create(vol, path);
}

static int32_t ext2_op_create_directory(void *context, const char *path) {
  struct ext2_volume *vol = context;
  return ext2_file_create_dir(vol, path);
}

static int32_t ext2_op_unlink(void *context, const char *path) {
  struct ext2_volume *vol = context;
  return ext2_unlink_path(vol, path);
}

static int32_t ext2_op_rename(void *context, const char *path,
                              const char *new_name) {
  struct ext2_volume *vol = context;
  return ext2_rename_path(vol, path, new_name);
}

static int32_t ext2_op_move(void *context, const char *path,
                            const char *destination) {
  struct ext2_volume *vol = context;
  return ext2_move_path(vol, path, destination);
}

static int32_t ext2_op_write_file(void *context, const char *path,
                                  const void *buffer, uint32_t count) {
  struct ext2_volume *vol = context;
  return ext2_file_write(vol, path, buffer, count);
}

static int32_t ext2_op_append_file(void *context, const char *path,
                                   const void *buffer, uint32_t count) {
  struct ext2_volume *vol = context;
  return ext2_file_append(vol, path, buffer, count);
}

static int32_t ext2_op_stat_ex(void *context, const char *path,
                               struct file_stat_ex *out) {
  struct ext2_volume *vol = context;
  struct ext2_meta meta;
  int32_t status = ext2_meta_get(vol, path, &meta);
  if (status < 0)
    return status;
  memset(out, 0, sizeof(*out));
  out->size = meta.size;
  out->mode = meta.mode;
  out->uid = meta.uid;
  out->gid = meta.gid;
  out->is_directory = meta.directory ? 1 : 0;
  out->atime = meta.atime;
  out->mtime = meta.mtime;
  out->ctime = meta.ctime;
  out->flags = meta.symlink ? FILE_STAT_FLAG_SYMLINK : 0;
  return 0;
}

static int32_t ext2_op_link_walk(void *context, const char *path,
                                 bool follow_last, char *target,
                                 uint32_t capacity, uint32_t *consumed) {
  struct ext2_volume *vol = context;
  return ext2_link_walk(vol, path, follow_last, target, capacity, consumed);
}

static int32_t ext2_op_readlink(void *context, const char *path, char *out,
                                uint32_t capacity) {
  struct ext2_volume *vol = context;
  return ext2_readlink_path(vol, path, out, capacity);
}

static int32_t ext2_op_symlink(void *context, const char *path,
                               const char *target) {
  struct ext2_volume *vol = context;
  return ext2_symlink_path(vol, path, target);
}

static int32_t ext2_op_pwrite(void *context, int32_t descriptor,
                              uint64_t offset, const void *buffer,
                              uint32_t count) {
  struct ext2_volume *vol = context;
  return ext2_file_pwrite(vol, descriptor, offset, buffer, count);
}

static int32_t ext2_op_ftruncate(void *context, int32_t descriptor,
                                 uint64_t length) {
  struct ext2_volume *vol = context;
  return ext2_file_truncate(vol, descriptor, length);
}

static int32_t ext2_op_fsize(void *context, int32_t descriptor,
                             uint64_t *size) {
  struct ext2_volume *vol = context;
  return ext2_file_size(vol, descriptor, size);
}

static int32_t ext2_op_get_meta(void *context, const char *path,
                                struct vfs_perm_meta *out) {
  struct ext2_volume *vol = context;
  struct ext2_meta meta;
  int32_t status = ext2_meta_get(vol, path, &meta);
  if (status < 0)
    return status;
  out->mode = meta.mode;
  out->uid = meta.uid;
  out->gid = meta.gid;
  return 0;
}

static int32_t ext2_op_set_meta(void *context, const char *path,
                                const struct vfs_perm_meta *meta) {
  struct ext2_volume *vol = context;
  return ext2_meta_set(vol, path, meta->mode, meta->uid, meta->gid);
}

static int32_t ext2_op_set_times(void *context, const char *path,
                                 uint32_t atime, uint32_t mtime) {
  struct ext2_volume *vol = context;
  return ext2_meta_set_times(vol, path, atime, mtime);
}

static int32_t ext2_op_swap_activate(void *context, const char *path,
                                     uint32_t *inode, uint32_t *device,
                                     vfs_swap_page_fn add, void *arg) {
  return ext2_swap_activate(context, path, inode, device, add, arg);
}

static void ext2_op_swap_deactivate(void *context, uint32_t inode) {
  ext2_swap_deactivate(context, inode);
}

const struct vfs_fs_ops ext2_vfs_ops = {
    .name = "ext2",
    .open = ext2_op_open,
    .read = ext2_op_read,
    .seek = ext2_op_seek,
    .close = ext2_op_close,
    .stat = ext2_op_stat,
    .list = ext2_op_list,
    .list_long = ext2_op_list_long,
    .create_file = ext2_op_create_file,
    .create_directory = ext2_op_create_directory,
    .unlink = ext2_op_unlink,
    .rename = ext2_op_rename,
    .move = ext2_op_move,
    .write_file = ext2_op_write_file,
    .append_file = ext2_op_append_file,
    .stat_ex = ext2_op_stat_ex,
    .get_meta = ext2_op_get_meta,
    .set_meta = ext2_op_set_meta,
    .set_times = ext2_op_set_times,
    .link_walk = ext2_op_link_walk,
    .readlink = ext2_op_readlink,
    .symlink = ext2_op_symlink,
    .pwrite = ext2_op_pwrite,
    .ftruncate = ext2_op_ftruncate,
    .fsize = ext2_op_fsize,
    .is_ready = ext2_ready,
    .swap_activate = ext2_op_swap_activate,
    .swap_deactivate = ext2_op_swap_deactivate,
};

