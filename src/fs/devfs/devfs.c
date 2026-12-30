#include "../vfs/vfs_backends.h"
#include "../vfs/vfs_perm.h"
#include <drivers/chardev.h>
#include "../../io/storage/block_device.h"
#include <uapi/fs/fs_types.h>
#include <uapi/fs/stat.h>
#include <uapi/drivers/storage_types.h>
#include "../../kernel/diagnostics/klog.h"
#include "../../kernel/random/krandom.h"
#include "../../lib/string.h"
#include "../../mm/kmalloc.h"

enum devfs_kind {
  DEVFS_NULL,
  DEVFS_ZERO,
  DEVFS_FULL,
  DEVFS_RANDOM,
  DEVFS_KMSG,
  DEVFS_BLOCK,
  DEVFS_TTY,
  DEVFS_DEVICE,
  DEVFS_DIRECTORY
};

struct devfs_node {
  const char *name;
  enum devfs_kind kind;
};

struct devfs_file {
  enum devfs_kind kind;
  char block_name[STORAGE_DEVICE_NAME_CAPACITY];
  uint64_t block_size;
  uint32_t sector_size;
  uint64_t position;
  uint64_t klog_cursor;
  bool klog_data_lost;
};

static const struct devfs_node char_nodes[] = {
    {"null", DEVFS_NULL},     {"zero", DEVFS_ZERO}, {"full", DEVFS_FULL},
    {"random", DEVFS_RANDOM}, {"urandom", DEVFS_RANDOM},
    {"kmsg", DEVFS_KMSG},     {"console", DEVFS_TTY},
    {"tty", DEVFS_TTY},       {"tty0", DEVFS_TTY},  {"tty1", DEVFS_TTY},
    {"tty2", DEVFS_TTY},      {"tty3", DEVFS_TTY},  {"tty4", DEVFS_TTY},
    {"tty5", DEVFS_TTY},      {"tty6", DEVFS_TTY}};

#define CHAR_NODE_COUNT (sizeof(char_nodes) / sizeof(char_nodes[0]))

static struct devfs_file **files;
static uint32_t file_capacity;
static bool block_info_for(const char *name, struct storage_device_info *info) {
  int32_t index = block_device_find(name);
  return index >= 0 && block_device_get_info((uint32_t)index, info);
}

static const struct devfs_node *find_char_node(const char *name) {
  for (uint32_t i = 0; i < CHAR_NODE_COUNT; i++)
    if (strcmp(name, char_nodes[i].name) == 0)
      return &char_nodes[i];
  return 0;
}

/* Папок в devfs нет, они получаются из путей устройств: раз есть "dri/card0",
 * значит, есть и папка "dri". */
static bool is_device_directory(const char *name) {
  size_t length = strlen(name);
  for (const struct chardev *device = chardev_first(); device;
       device = device->next)
    if (strncmp(device->path, name, length) == 0 && device->path[length] == '/')
      return true;
  return false;
}

/* Имя очередного устройства в папке path. В корне вместо "dri/card0" отдаёт
 * "dri", повторы пропускает. */
static const struct chardev *next_device(const struct chardev *device,
                                         const char *path, char *name,
                                         uint32_t capacity, bool *directory) {
  const char *folder = path + 1;
  size_t skip = *folder ? strlen(folder) + 1 : 0;
  for (; device; device = device->next) {
    if (skip && (strncmp(device->path, folder, skip - 1) != 0 ||
                 device->path[skip - 1] != '/'))
      continue;
    const char *rest = device->path + skip;
    uint32_t length = 0;
    while (rest[length] && rest[length] != '/' && length + 1 < capacity) {
      name[length] = rest[length];
      length++;
    }
    name[length] = '\0';
    *directory = rest[length] == '/';
    bool repeated = false;
    for (const struct chardev *seen = chardev_first();
         *directory && seen != device && !repeated; seen = seen->next)
      repeated = strncmp(seen->path, device->path, skip + length + 1) == 0;
    if (!repeated)
      return device;
  }
  return 0;
}

static int32_t lookup(const char *path, enum devfs_kind *kind,
                      struct storage_device_info *block) {
  if (!path || path[0] != '/' || !path[1])
    return FS_ERROR_NOT_FOUND;
  const struct devfs_node *node = find_char_node(path + 1);
  if (node) {
    *kind = node->kind;
    return 0;
  }
  if (chardev_find(path + 1)) {
    *kind = DEVFS_DEVICE;
    return 0;
  }
  if (is_device_directory(path + 1)) {
    *kind = DEVFS_DIRECTORY;
    return 0;
  }
  for (const char *cursor = path + 1; *cursor; cursor++)
    if (*cursor == '/')
      return FS_ERROR_NOT_FOUND;
  if (!block_info_for(path + 1, block))
    return FS_ERROR_NOT_FOUND;
  *kind = DEVFS_BLOCK;
  return 0;
}

static struct devfs_file *get_file(int32_t descriptor) {
  if (descriptor < 0 || (uint32_t)descriptor >= file_capacity)
    return 0;
  return files[descriptor];
}

static int32_t devfs_open(void *context, const char *path) {
  (void)context;
  enum devfs_kind kind;
  struct storage_device_info block;
  int32_t status = lookup(path, &kind, &block);
  if (status < 0)
    return status;
  /* Сами устройства открывает fd_open(), сюда попадают только обходные пути. */
  if (kind == DEVFS_DEVICE)
    return FS_ERROR_UNSUPPORTED;
  if (kind == DEVFS_DIRECTORY)
    return FS_ERROR_NOT_FILE;
  uint32_t slot = 0;
  while (slot < file_capacity && files[slot])
    slot++;
  if (slot >= file_capacity) {
    uint32_t capacity = file_capacity ? file_capacity * 2 : 16;
    struct devfs_file **grown = krealloc(files, sizeof(struct devfs_file *) * capacity);
    if (!grown)
      return FS_ERROR_NO_SPACE;
    memset(grown + file_capacity, 0,
           sizeof(struct devfs_file *) * (capacity - file_capacity));
    files = grown;
    file_capacity = capacity;
  }
  struct devfs_file *file = kzalloc(sizeof(*file));
  if (!file)
    return FS_ERROR_NO_SPACE;
  file->kind = kind;
  if (kind == DEVFS_BLOCK) {
    strncpy(file->block_name, block.name, sizeof(file->block_name) - 1);
    file->sector_size = block.sector_size ? block.sector_size : 512;
    file->block_size = block.sector_count * file->sector_size;
  }
  if (kind == DEVFS_KMSG) {
    uint64_t total = klog_total_bytes();
    file->klog_cursor = total > 65536 ? total - 65536 : 0;
  }
  files[slot] = file;
  return (int32_t)slot;
}

static int32_t devfs_close(void *context, int32_t descriptor) {
  (void)context;
  struct devfs_file *file = get_file(descriptor);
  if (!file)
    return FS_ERROR_INVALID;
  kfree(file);
  files[descriptor] = 0;
  return 0;
}

static int32_t block_read(struct devfs_file *file, uint8_t *buffer,
                          uint32_t count) {
  if (file->position >= file->block_size)
    return 0;
  if (count > file->block_size - file->position)
    count = (uint32_t)(file->block_size - file->position);
  int32_t index = block_device_find(file->block_name);
  if (index < 0)
    return FS_ERROR_NOT_FOUND;
  uint8_t *sector_buffer = kmalloc(file->sector_size);
  if (!sector_buffer)
    return FS_ERROR_NO_SPACE;
  char previous[STORAGE_DEVICE_NAME_CAPACITY];
  strncpy(previous, block_device_name(), sizeof(previous) - 1);
  previous[sizeof(previous) - 1] = '\0';
  if (!block_device_select((uint32_t)index)) {
    kfree(sector_buffer);
    return FS_ERROR_IO;
  }
  uint32_t done = 0;
  int32_t status = 0;
  while (done < count) {
    uint64_t lba = file->position / file->sector_size;
    uint32_t offset = (uint32_t)(file->position % file->sector_size);
    if (lba > 0xFFFFFFFFULL || !block_device_read((uint32_t)lba, sector_buffer)) {
      status = FS_ERROR_IO;
      break;
    }
    uint32_t chunk = file->sector_size - offset;
    if (chunk > count - done)
      chunk = count - done;
    memcpy(buffer + done, sector_buffer + offset, chunk);
    done += chunk;
    file->position += chunk;
  }
  int32_t restore = block_device_find(previous);
  if (restore >= 0 && restore != index)
    (void)block_device_select((uint32_t)restore);
  kfree(sector_buffer);
  if (status < 0 && done == 0)
    return status;
  return (int32_t)done;
}

static int32_t devfs_read(void *context, int32_t descriptor, void *buffer,
                          uint32_t count) {
  (void)context;
  struct devfs_file *file = get_file(descriptor);
  if (!file)
    return FS_ERROR_INVALID;
  uint8_t *bytes = buffer;
  switch (file->kind) {
  case DEVFS_NULL:
    return 0;
  case DEVFS_ZERO:
  case DEVFS_FULL:
    memset(bytes, 0, count);
    return (int32_t)count;
  case DEVFS_RANDOM:
    krandom_fill(bytes, count);
    return (int32_t)count;
  case DEVFS_KMSG:
    return (int32_t)klog_read_since(&file->klog_cursor, (char *)buffer, count,
                                    &file->klog_data_lost);
  case DEVFS_BLOCK:
    return block_read(file, bytes, count);
  case DEVFS_TTY:
  case DEVFS_DEVICE:
  case DEVFS_DIRECTORY:
    return FS_ERROR_UNSUPPORTED;
  }
  return FS_ERROR_INVALID;
}

static int64_t devfs_seek(void *context, int32_t descriptor, int64_t offset,
                          uint32_t whence) {
  (void)context;
  struct devfs_file *file = get_file(descriptor);
  if (!file)
    return FS_ERROR_INVALID;
  if (file->kind == DEVFS_KMSG) {
    uint64_t total = klog_total_bytes();
    int64_t base = whence == SEEK_CUR   ? (int64_t)file->klog_cursor
                   : whence == SEEK_END ? (int64_t)total
                                        : 0;
    int64_t target = base + offset;
    if (target < 0)
      target = 0;
    if ((uint64_t)target > total)
      target = (int64_t)total;
    file->klog_cursor = (uint64_t)target;
    return target;
  }
  if (file->kind != DEVFS_BLOCK)
    return 0;
  int64_t base = whence == SEEK_CUR   ? (int64_t)file->position
                 : whence == SEEK_END ? (int64_t)file->block_size
                                      : 0;
  int64_t target = base + offset;
  if (target < 0)
    return FS_ERROR_INVALID;
  file->position = (uint64_t)target;
  return target;
}

static int32_t devfs_stat(void *context, const char *path,
                          struct file_stat_info *out) {
  (void)context;
  if (strcmp(path, "/") == 0) {
    out->size = 0;
    out->is_directory = 1;
    out->reserved = FS_NODE_FILE;
    return 0;
  }
  enum devfs_kind kind;
  struct storage_device_info block;
  int32_t status = lookup(path, &kind, &block);
  if (status < 0)
    return status;
  out->is_directory = kind == DEVFS_DIRECTORY;
  if (kind == DEVFS_BLOCK) {
    out->size = block.sector_count * (block.sector_size ? block.sector_size : 512);
    out->reserved = FS_NODE_BLOCK_DEVICE;
  } else {
    out->size = 0;
    out->reserved = FS_NODE_CHAR_DEVICE;
  }
  return 0;
}

static uint32_t block_names(struct storage_device_info **devices) {
  uint32_t total = block_device_count();
  *devices = 0;
  if (!total)
    return 0;
  *devices = kmalloc(sizeof(struct storage_device_info) * total);
  if (!*devices)
    return 0;
  int32_t count = block_device_list(*devices, total);
  return count > 0 ? (uint32_t)count : 0;
}

static int32_t devfs_list(void *context, const char *path,
                          struct fs_directory_entry *entries,
                          uint32_t capacity) {
  (void)context;
  bool root = strcmp(path, "/") == 0;
  if (!root && !is_device_directory(path + 1))
    return FS_ERROR_NOT_DIR;
  uint32_t count = 0;
  bool directory;
  for (const struct chardev *device = chardev_first(); count < capacity;
       device = device->next, count++) {
    device = next_device(device, path, entries[count].name, FS_DIRECTORY_NAME_CAPACITY,
                         &directory);
    if (!device)
      break;
    entries[count].size = 0;
    entries[count].attributes =
        directory ? FS_ATTRIBUTE_DIRECTORY : FS_ATTRIBUTE_CHAR_DEVICE;
  }
  if (!root)
    return (int32_t)count;
  for (uint32_t i = 0; i < CHAR_NODE_COUNT && count < capacity; i++, count++) {
    strncpy(entries[count].name, char_nodes[i].name,
            FS_DIRECTORY_NAME_CAPACITY - 1);
    entries[count].name[FS_DIRECTORY_NAME_CAPACITY - 1] = '\0';
    entries[count].size = 0;
    entries[count].attributes = FS_ATTRIBUTE_CHAR_DEVICE;
  }
  struct storage_device_info *devices;
  uint32_t blocks = block_names(&devices);
  for (uint32_t i = 0; i < blocks && count < capacity; i++, count++) {
    strncpy(entries[count].name, devices[i].name,
            FS_DIRECTORY_NAME_CAPACITY - 1);
    entries[count].name[FS_DIRECTORY_NAME_CAPACITY - 1] = '\0';
    entries[count].size = (uint32_t)(devices[i].sector_count *
                                     (devices[i].sector_size ? devices[i].sector_size : 512));
    entries[count].attributes = FS_ATTRIBUTE_BLOCK_DEVICE;
  }
  kfree(devices);
  return (int32_t)count;
}

static int32_t devfs_list_long(void *context, const char *path,
                               struct fs_directory_entry_long *entries,
                               uint32_t capacity) {
  (void)context;
  bool root = strcmp(path, "/") == 0;
  if (!root && !is_device_directory(path + 1))
    return FS_ERROR_NOT_DIR;
  uint32_t count = 0;
  bool directory;
  for (const struct chardev *device = chardev_first(); count < capacity;
       device = device->next, count++) {
    device = next_device(device, path, entries[count].name, FS_LONG_NAME_CAPACITY,
                         &directory);
    if (!device)
      break;
    entries[count].size = 0;
    entries[count].attributes =
        directory ? FS_ATTRIBUTE_DIRECTORY : FS_ATTRIBUTE_CHAR_DEVICE;
  }
  if (!root)
    return (int32_t)count;
  for (uint32_t i = 0; i < CHAR_NODE_COUNT && count < capacity; i++, count++) {
    strncpy(entries[count].name, char_nodes[i].name, FS_LONG_NAME_CAPACITY - 1);
    entries[count].name[FS_LONG_NAME_CAPACITY - 1] = '\0';
    entries[count].size = 0;
    entries[count].attributes = FS_ATTRIBUTE_CHAR_DEVICE;
  }
  struct storage_device_info *devices;
  uint32_t blocks = block_names(&devices);
  for (uint32_t i = 0; i < blocks && count < capacity; i++, count++) {
    strncpy(entries[count].name, devices[i].name, FS_LONG_NAME_CAPACITY - 1);
    entries[count].name[FS_LONG_NAME_CAPACITY - 1] = '\0';
    entries[count].size = (uint32_t)(devices[i].sector_count *
                                     (devices[i].sector_size ? devices[i].sector_size : 512));
    entries[count].attributes = FS_ATTRIBUTE_BLOCK_DEVICE;
  }
  kfree(devices);
  return (int32_t)count;
}

static int32_t devfs_write_file(void *context, const char *path,
                                const void *buffer, uint32_t count) {
  (void)context;
  enum devfs_kind kind;
  struct storage_device_info block;
  int32_t status = lookup(path, &kind, &block);
  if (status < 0)
    return status;
  switch (kind) {
  case DEVFS_NULL:
  case DEVFS_ZERO:
    return (int32_t)count;
  case DEVFS_FULL:
    return FS_ERROR_NO_SPACE;
  case DEVFS_RANDOM:
    krandom_mix(buffer, count);
    return (int32_t)count;
  case DEVFS_KMSG: {
    uint32_t length = count;
    char *message = kmalloc((size_t)length + 1);
    if (!message)
      return FS_ERROR_NO_SPACE;
    memcpy(message, buffer, length);
    while (length && (message[length - 1] == '\n' || message[length - 1] == '\r'))
      length--;
    message[length] = '\0';
    if (length)
      klog(KLOG_INFO, message);
    kfree(message);
    return (int32_t)count;
  }
  case DEVFS_BLOCK:
    return FS_ERROR_READ_ONLY;
  case DEVFS_TTY:
  case DEVFS_DEVICE:
    return FS_ERROR_UNSUPPORTED;
  case DEVFS_DIRECTORY:
    return FS_ERROR_NOT_FILE;
  }
  return FS_ERROR_INVALID;
}

static int32_t devfs_get_meta(void *context, const char *path,
                              struct vfs_perm_meta *out) {
  (void)context;
  out->uid = 0;
  out->gid = 0;
  if (!path || !path[0] || (path[0] == '/' && !path[1])) {
    out->mode = 0755u;
    return 0;
  }
  enum devfs_kind kind;
  struct storage_device_info block;
  int32_t status = lookup(path, &kind, &block);
  if (status < 0)
    return status;
  switch (kind) {
  case DEVFS_NULL:
  case DEVFS_ZERO:
  case DEVFS_FULL:
  case DEVFS_RANDOM:
    out->mode = 0666u;
    break;
  case DEVFS_KMSG:
    out->mode = 0644u;
    break;
  case DEVFS_BLOCK:
    out->mode = 0600u;
    break;
  case DEVFS_TTY:
    out->mode = 0620u;
    break;
  case DEVFS_DEVICE:
    out->mode = 0660u;
    break;
  case DEVFS_DIRECTORY:
    out->mode = 0755u;
    break;
  }
  return 0;
}

static int32_t devfs_set_meta(void *context, const char *path,
                              const struct vfs_perm_meta *meta) {
  (void)context;
  (void)path;
  (void)meta;
  return FS_ERROR_READ_ONLY;
}

const struct vfs_fs_ops vfs_devfs_ops = {
    .name = "devfs",
    .open = devfs_open,
    .read = devfs_read,
    .seek = devfs_seek,
    .close = devfs_close,
    .stat = devfs_stat,
    .list = devfs_list,
    .list_long = devfs_list_long,
    .write_file = devfs_write_file,
    .append_file = devfs_write_file,
    .get_meta = devfs_get_meta,
    .set_meta = devfs_set_meta,
};
