#include "vfs_backends.h"
#include <uapi/fs/fs_types.h>
#include <uapi/fs/stat.h>
#include "../../io/storage/block_device.h"
#include "../../kernel/diagnostics/build_stamp.h"
#include "../../lib/string.h"
#include <arch/x86_64/boot/install_source.h>
#include "../initramfs/initramfs.h"
#include "vfs_path.h"
#include "vfs_perm.h"

static bool initramfs_ready(void *context) {
  (void)context;
  return initramfs_is_mounted();
}

static int32_t initramfs_op_map(void *context, const char *path,
                                const void **data, uint32_t *size) {
  (void)context;
  return initramfs_find(path, data, size) ? 0 : FS_ERROR_NOT_FOUND;
}

static int32_t initramfs_op_stat(void *context, const char *path,
                                 struct file_stat_info *out) {
  (void)context;
  const void *data = 0;
  uint32_t size = 0;
  out->reserved = 0;
  if (initramfs_find(path, &data, &size)) {
    out->size = size;
    out->is_directory = 0;
    return 0;
  }
  if (!initramfs_directory_exists(path))
    return FS_ERROR_NOT_FOUND;
  out->size = 0;
  out->is_directory = 1;
  return 0;
}

static int32_t directory_with_slash(const char *path, char *out,
                                    uint32_t capacity) {
  uint32_t length = (uint32_t)strlen(path);
  if (length + 2 > capacity)
    return FS_ERROR_INVALID;
  memcpy(out, path, length);
  if (length && out[length - 1] != '/')
    out[length++] = '/';
  out[length] = '\0';
  return 0;
}

static int32_t initramfs_op_list(void *context, const char *path,
                                 struct fs_directory_entry *entries,
                                 uint32_t capacity) {
  (void)context;
  char directory[VFS_PATH_MAX];
  int32_t status = directory_with_slash(path, directory, sizeof(directory));
  if (status < 0)
    return status;
  return initramfs_list(directory, entries, capacity);
}

static int32_t initramfs_op_list_long(void *context, const char *path,
                                      struct fs_directory_entry_long *entries,
                                      uint32_t capacity) {
  (void)context;
  char directory[VFS_PATH_MAX];
  int32_t status = directory_with_slash(path, directory, sizeof(directory));
  if (status < 0)
    return status;
  return initramfs_list_long(directory, entries, capacity);
}

static int32_t initramfs_op_get_meta(void *context, const char *path,
                                     struct vfs_perm_meta *out) {
  (void)context;
  if (vfs_perm_get(path, out))
    return 0;
  const void *data = 0;
  uint32_t size = 0;
  out->uid = 0;
  out->gid = 0;
  if (initramfs_find(path, &data, &size)) {
    uint32_t cpio_mode, cpio_uid, cpio_gid;
    if (initramfs_find_meta(path, &cpio_mode, &cpio_uid, &cpio_gid) &&
        (cpio_mode & 07777u) != 0644u) {
      out->mode = (uint16_t)cpio_mode;
      out->uid = cpio_uid;
      out->gid = cpio_gid;
      return 0;
    }
    const uint8_t *bytes = (const uint8_t *)data;
    bool elf = size >= 4 && bytes[0] == 0x7F && bytes[1] == 'E' &&
               bytes[2] == 'L' && bytes[3] == 'F';
    bool script = size >= 2 && bytes[0] == '#' && bytes[1] == '!';
    out->mode = (elf || script) ? 0755u : 0644u;
    return 0;
  }
  if (!initramfs_directory_exists(path))
    return FS_ERROR_NOT_FOUND;
  out->mode = 0755u;
  return 0;
}

static int32_t initramfs_op_set_meta(void *context, const char *path,
                                     const struct vfs_perm_meta *meta) {
  (void)context;
  return vfs_perm_set(path, meta);
}

const struct vfs_fs_ops vfs_initramfs_ops = {
    .name = "initramfs",
    .map = initramfs_op_map,
    .stat = initramfs_op_stat,
    .list = initramfs_op_list,
    .list_long = initramfs_op_list_long,
    .get_meta = initramfs_op_get_meta,
    .set_meta = initramfs_op_set_meta,
    .is_ready = initramfs_ready,
};

#define ESP_IMAGE_MODULE "/boot/esp.img"

struct kernelfs_file {
  const char *name;
  const char *content;
  const char *module;
};

static const struct kernelfs_file kernelfs_files[] = {
    {"version", kernel_banner, 0},
    {"panic.cfg", "panic-screan=classic\n #panic-screan=qr\n", 0},
    {"init",
     "pid1=/bin/init shell=/bin/program/terminal editor=/bin/program/nano\n", 0},
    {"abi",
     "syscall=int80 process=exec,args,env,wait,exit fd=per-process "
     "vfs=ext2\n",
     0},
    {"esp.img", 0, ESP_IMAGE_MODULE}};

#define KERNELFS_COUNT (sizeof(kernelfs_files) / sizeof(kernelfs_files[0]))

static bool kernelfs_data(const struct kernelfs_file *file, const void **data,
                          uint32_t *size) {
  if (!file->module) {
    *data = file->content;
    *size = (uint32_t)strlen(file->content);
    return true;
  }
  uint64_t length;
  if (!boot_get_module(file->module, data, &length) || length > UINT32_MAX)
    return false;
  *size = (uint32_t)length;
  return true;
}

static const struct kernelfs_file *kernelfs_find(const char *path,
                                                 const void **data,
                                                 uint32_t *size) {
  if (path[0] != '/')
    return 0;
  for (uint32_t i = 0; i < KERNELFS_COUNT; i++)
    if (strcmp(path + 1, kernelfs_files[i].name) == 0)
      return kernelfs_data(&kernelfs_files[i], data, size) ? &kernelfs_files[i]
                                                           : 0;
  return 0;
}

static int32_t kernelfs_op_map(void *context, const char *path,
                               const void **data, uint32_t *size) {
  (void)context;
  return kernelfs_find(path, data, size) ? 0 : FS_ERROR_NOT_FOUND;
}

static int32_t kernelfs_op_stat(void *context, const char *path,
                                struct file_stat_info *out) {
  (void)context;
  out->reserved = 0;
  out->size = 0;
  out->is_directory = strcmp(path, "/") == 0;
  if (out->is_directory)
    return 0;
  const void *data;
  uint32_t size;
  if (!kernelfs_find(path, &data, &size))
    return FS_ERROR_NOT_FOUND;
  out->size = size;
  return 0;
}

static int32_t kernelfs_op_get_meta(void *context, const char *path,
                                    struct vfs_perm_meta *out) {
  (void)context;
  const void *data;
  uint32_t size;
  const struct kernelfs_file *file = kernelfs_find(path, &data, &size);
  if (!file)
    return FS_ERROR_NOT_FOUND;
  out->uid = 0;
  out->gid = 0;
  out->mode = file->module ? 0400 : 0444;
  return 0;
}

static int32_t kernelfs_op_list(void *context, const char *path,
                                struct fs_directory_entry *entries,
                                uint32_t capacity) {
  (void)context;
  if (strcmp(path, "/") != 0)
    return FS_ERROR_NOT_DIR;
  uint32_t count = 0;
  for (uint32_t i = 0; i < KERNELFS_COUNT && count < capacity; i++) {
    const void *data;
    uint32_t size;
    if (!kernelfs_data(&kernelfs_files[i], &data, &size))
      continue;
    strncpy(entries[count].name, kernelfs_files[i].name,
            FS_DIRECTORY_NAME_CAPACITY - 1);
    entries[count].name[FS_DIRECTORY_NAME_CAPACITY - 1] = '\0';
    entries[count].size = size;
    entries[count++].attributes = 0;
  }
  return (int32_t)count;
}

static int32_t kernelfs_op_list_long(void *context, const char *path,
                                     struct fs_directory_entry_long *entries,
                                     uint32_t capacity) {
  (void)context;
  if (strcmp(path, "/") != 0)
    return FS_ERROR_NOT_DIR;
  uint32_t count = 0;
  for (uint32_t i = 0; i < KERNELFS_COUNT && count < capacity; i++) {
    const void *data;
    uint32_t size;
    if (!kernelfs_data(&kernelfs_files[i], &data, &size))
      continue;
    strncpy(entries[count].name, kernelfs_files[i].name,
            FS_LONG_NAME_CAPACITY - 1);
    entries[count].name[FS_LONG_NAME_CAPACITY - 1] = '\0';
    entries[count].size = size;
    entries[count++].attributes = 0;
  }
  return (int32_t)count;
}

const struct vfs_fs_ops vfs_kernelfs_ops = {
    .name = "kernelfs",
    .map = kernelfs_op_map,
    .stat = kernelfs_op_stat,
    .get_meta = kernelfs_op_get_meta,
    .list = kernelfs_op_list,
    .list_long = kernelfs_op_list_long,
};
