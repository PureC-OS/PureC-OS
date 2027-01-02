#pragma once

#include <uapi/fs/ext2.h>
#include <uapi/fs/fs_types.h>
#include <uapi/fs/stat.h>
#include <uapi/kernel/user.h>
#include "../../kernel/install/install.h"
#include <stdbool.h>
#include <stdint.h>

#define VFS_FD_STDIN 0
#define VFS_FD_STDOUT 1
#define VFS_FD_STDERR 2
#define VFS_FD_BASE 3

#define VFS_FS_EXT2 1
#define VFS_FS_INITRAMFS 2
#define VFS_FS_AUTO 255

/* true when "/" is a disk file system: its files win over the boot image copies */
bool vfs_root_on_disk(void);

typedef void (*vfs_mounts_fn)(const char *source, const char *path,
                            const char *type, bool read_only, void *arg);

struct vfs_super;

struct vfs_swap_file {
  struct vfs_super *super;
  uint32_t inode;
  uint32_t device;
};

int32_t vfs_swap_activate(const char *path, struct vfs_swap_file *out,
                          bool (*add)(void *arg, uint32_t page, uint32_t lba),
                          void *arg);
void vfs_swap_deactivate(struct vfs_swap_file *file);

void vfs_selftest(void);
int32_t vfs_mounts_visit(uint32_t pid, vfs_mounts_fn emit, void *arg);
void vfs_mounts_sync(void);
int32_t vfs_mount_syscall(const char *source, const char *target,
                          const char *fstype, uint32_t flags,
                          const char *data);
int32_t vfs_umount_syscall(const char *target, uint32_t flags);
bool vfs_mount_root(void);
bool vfs_mount_initramfs(void);
bool vfs_mount_root_with_fs(uint8_t fs_type);
bool vfs_is_root_mounted(void);
const char *vfs_root_device_name(void);
uint8_t vfs_root_fs_type(void);
void vfs_set_active_fs(uint8_t fs_type);
struct fs_instance;
bool vfs_root_adopt(struct fs_instance *instance);
bool vfs_root_release_device(const char *device);
bool vfs_mount_boot(int32_t device);
const char *vfs_fs_type_name(uint8_t fs_type);
int32_t vfs_open(const char *path);
int32_t vfs_read(int32_t descriptor, void *buffer, uint32_t count);
int64_t vfs_seek(int32_t descriptor, int64_t offset, uint32_t whence);
int32_t vfs_stat(const char *path, struct file_stat_info *out);
int32_t vfs_close(int32_t descriptor);
int32_t vfs_ref(int32_t descriptor);
int32_t vfs_handle_path(int32_t descriptor, char *out, uint32_t capacity);
int32_t vfs_open_flags(const char *path, uint32_t flags);
int32_t vfs_write(int32_t descriptor, const void *buffer, uint32_t count);
int32_t vfs_handle_truncate(int32_t descriptor, uint64_t length);
int32_t vfs_handle_stat(int32_t descriptor, struct file_stat_info *out);
int32_t vfs_delete(const char *path);
int32_t vfs_rename(const char *path, const char *new_name);
int32_t vfs_move(const char *path, const char *destination_directory);
int32_t vfs_rename_path(const char *from, const char *to);
int32_t vfs_list(const char *path, struct fs_directory_entry *entries,
                 uint32_t capacity);
int32_t vfs_list_long(const char *path, struct fs_directory_entry_long *entries,
                      uint32_t capacity);
int32_t vfs_create_file(const char *path);
int32_t vfs_write_file(const char *path, const void *buffer, uint32_t count);
int32_t vfs_append_file(const char *path, const void *buffer, uint32_t count);
int32_t vfs_create_directory(const char *path);
int32_t vfs_stat_ex(const char *path, struct file_stat_ex *out);
int32_t vfs_lstat_ex(const char *path, struct file_stat_ex *out);
int32_t vfs_readlink(const char *path, char *out, uint32_t capacity);
struct ns_common;
struct ns_common *vfs_handle_ns(int32_t descriptor);
int32_t vfs_symlink(const char *target, const char *path);
int32_t vfs_chmod(const char *path, uint16_t mode);
int32_t vfs_chown(const char *path, uint32_t uid, uint32_t gid);
int32_t vfs_utimes(const char *path, uint32_t atime, uint32_t mtime);
int32_t vfs_get_perm(const char *path, struct file_perm_info *out);
struct vfs_perm_meta;
int32_t vfs_get_exec_perm(const char *path, struct vfs_perm_meta *meta,
                          bool *directory, bool *known);
int32_t vfs_open_trusted(const char *path);
int32_t vfs_access_dir(const char *path);
int32_t vfs_user_lookup(const char *name, uint32_t uid, struct user_info *out);
int32_t vfs_format_device(const char *device_name,
                          const char *serial_confirmation,
                          const char *erase_confirmation);
int32_t vfs_format_device_force(const char *device_name,
                                const char *serial_confirmation);
int32_t vfs_format_device_ex(const char *device_name,
                             const char *serial_confirmation,
                             const char *erase_confirmation, uint8_t fs_type);
int32_t vfs_install_device(const char *device_name,
                           const char *serial_confirmation,
                           install_progress_callback callback);
int32_t vfs_save_klog_to_device(const char *device, const char *path);
int32_t vfs_ext2_stat(const char *path, struct ext2_stat_info *out);
int32_t vfs_ext2_inode(uint32_t ino, struct ext2_stat_info *out);
int32_t vfs_ext2_super(struct ext2_super_info *out);
int32_t vfs_ext2_blocks(const char *path, struct ext2_blocks_info *out);
int32_t vfs_ext2_inode_blocks(uint32_t ino, struct ext2_blocks_info *out);
int32_t vfs_sync(void);
void vfs_writeback_start(void);
