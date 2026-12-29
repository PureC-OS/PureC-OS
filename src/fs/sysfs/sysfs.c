#include "../vfs/vfs_backends.h"
#include "../vfs/vfs.h"
#include "../../drivers/pci/pci.h"
#include "../../io/storage/block_device.h"
#include <uapi/fs/fs_types.h>
#include <uapi/fs/stat.h>
#include <uapi/drivers/storage_types.h>
#include "../../kernel/smp/cpu.h"
#include "../../lib/format.h"
#include "../../lib/string.h"
#include "../../mm/kmalloc.h"

extern const char kernel_name[];
extern const char kernel_version[];

enum node_kind {
  KIND_DIR,
  KIND_KERNEL_VERSION,
  KIND_KERNEL_RELEASE,
  KIND_CPU_ONLINE,
  KIND_CPU_APICID,
  KIND_PCI_VENDOR,
  KIND_PCI_DEVICE,
  KIND_PCI_CLASS,
  KIND_PCI_REVISION,
  KIND_BLOCK_SIZE,
  KIND_BLOCK_SECTOR_SIZE,
  KIND_BLOCK_MODEL,
  KIND_BLOCK_RO
};

struct node {
  char *path;
  uint8_t kind;
  uint32_t index;
};

struct snapshot {
  struct node *nodes;
  uint32_t node_count;
  uint32_t node_capacity;
  struct storage_device_info *block_devices;
  int32_t block_count;
};

struct sysfs_file {
  char *data;
  uint32_t length;
  uint32_t position;
};

static struct sysfs_file **files;
static uint32_t file_capacity;
static struct pci_device_info *pci_devices;
static uint32_t pci_count;
static uint32_t pci_capacity;
static bool pci_scanned;

static void collect_pci(const struct pci_device_info *device, void *context) {
  (void)context;
  if (pci_count == pci_capacity) {
    uint32_t capacity = pci_capacity ? pci_capacity * 2 : 32;
    struct pci_device_info *grown =
        krealloc(pci_devices, sizeof(struct pci_device_info) * capacity);
    if (!grown)
      return;
    pci_devices = grown;
    pci_capacity = capacity;
  }
  pci_devices[pci_count++] = *device;
}

static void add_node(struct snapshot *snap, char *path, uint8_t kind,
                     uint32_t index) {
  if (!path)
    return;
  if (snap->node_count == snap->node_capacity) {
    uint32_t capacity = snap->node_capacity ? snap->node_capacity * 2 : 64;
    struct node *grown = krealloc(snap->nodes, sizeof(struct node) * capacity);
    if (!grown) {
      kfree(path);
      return;
    }
    snap->nodes = grown;
    snap->node_capacity = capacity;
  }
  struct node *node = &snap->nodes[snap->node_count++];
  node->path = path;
  node->kind = kind;
  node->index = index;
}

static char *join(const char *directory, const char *name) {
  size_t length = strlen(directory) + strlen(name) + 2;
  char *path = kmalloc(length);
  if (path)
    kformat(path, (uint32_t)length, "%s/%s", directory, name);
  return path;
}

static void add_child(struct snapshot *snap, const char *directory,
                      const char *name, uint8_t kind, uint32_t index) {
  add_node(snap, join(directory, name), kind, index);
}

static void free_snapshot(struct snapshot *snap) {
  for (uint32_t i = 0; i < snap->node_count; i++)
    kfree(snap->nodes[i].path);
  kfree(snap->nodes);
  kfree(snap->block_devices);
}

static void build_tree(struct snapshot *snap) {
  memset(snap, 0, sizeof(*snap));
  if (!pci_scanned) {
    pci_scanned = true;
    pci_enumerate(collect_pci, 0);
  }
  add_node(snap, kstrdup("/"), KIND_DIR, 0);
  add_node(snap, kstrdup("/kernel"), KIND_DIR, 0);
  add_node(snap, kstrdup("/kernel/version"), KIND_KERNEL_VERSION, 0);
  add_node(snap, kstrdup("/kernel/release"), KIND_KERNEL_RELEASE, 0);
  add_node(snap, kstrdup("/devices"), KIND_DIR, 0);
  add_node(snap, kstrdup("/devices/system"), KIND_DIR, 0);
  add_node(snap, kstrdup("/devices/system/cpu"), KIND_DIR, 0);
  uint32_t cpus = cpu_registered_count();
  for (uint32_t id = 0; id < cpus; id++) {
    char name[16];
    kformat(name, sizeof(name), "cpu%u", id);
    char *directory = join("/devices/system/cpu", name);
    if (!directory)
      continue;
    add_child(snap, "/devices/system/cpu", name, KIND_DIR, 0);
    add_child(snap, directory, "online", KIND_CPU_ONLINE, id);
    add_child(snap, directory, "apicid", KIND_CPU_APICID, id);
    kfree(directory);
  }
  add_node(snap, kstrdup("/bus"), KIND_DIR, 0);
  add_node(snap, kstrdup("/bus/pci"), KIND_DIR, 0);
  add_node(snap, kstrdup("/bus/pci/devices"), KIND_DIR, 0);
  for (uint32_t i = 0; i < pci_count; i++) {
    char name[16];
    kformat(name, sizeof(name), "%02x:%02x.%u", pci_devices[i].bus,
            pci_devices[i].slot, pci_devices[i].function);
    char *directory = join("/bus/pci/devices", name);
    if (!directory)
      continue;
    add_child(snap, "/bus/pci/devices", name, KIND_DIR, 0);
    add_child(snap, directory, "vendor", KIND_PCI_VENDOR, i);
    add_child(snap, directory, "device", KIND_PCI_DEVICE, i);
    add_child(snap, directory, "class", KIND_PCI_CLASS, i);
    add_child(snap, directory, "revision", KIND_PCI_REVISION, i);
    kfree(directory);
  }
  add_node(snap, kstrdup("/block"), KIND_DIR, 0);
  uint32_t total = block_device_is_ready() ? block_device_count() : 0;
  if (total) {
    snap->block_devices = kmalloc(sizeof(struct storage_device_info) * total);
    if (snap->block_devices)
      snap->block_count = block_device_list(snap->block_devices, total);
  }
  if (snap->block_count < 0)
    snap->block_count = 0;
  for (int32_t i = 0; i < snap->block_count; i++) {
    char *directory = join("/block", snap->block_devices[i].name);
    if (!directory)
      continue;
    add_child(snap, "/block", snap->block_devices[i].name, KIND_DIR, 0);
    add_child(snap, directory, "size", KIND_BLOCK_SIZE, (uint32_t)i);
    add_child(snap, directory, "sector_size", KIND_BLOCK_SECTOR_SIZE, (uint32_t)i);
    add_child(snap, directory, "model", KIND_BLOCK_MODEL, (uint32_t)i);
    add_child(snap, directory, "ro", KIND_BLOCK_RO, (uint32_t)i);
    kfree(directory);
  }
}

static const struct node *find_node(struct snapshot *snap, const char *path) {
  if (!path || path[0] != '/')
    return 0;
  char *normalized = kstrdup(path);
  if (!normalized)
    return 0;
  uint32_t length = strlen(normalized);
  while (length > 1 && normalized[length - 1] == '/')
    normalized[--length] = '\0';
  const struct node *found = 0;
  for (uint32_t i = 0; i < snap->node_count; i++)
    if (strcmp(snap->nodes[i].path, normalized) == 0) {
      found = &snap->nodes[i];
      break;
    }
  kfree(normalized);
  return found;
}

static void generate(const struct snapshot *snap, const struct node *node, char *out,
                     uint32_t capacity) {
  uint32_t index = node->index;
  out[0] = '\0';
  switch (node->kind) {
  case KIND_KERNEL_VERSION:
    kformat(out, capacity, "%s kernel %s (x86_64)\n", kernel_name, kernel_version);
    break;
  case KIND_KERNEL_RELEASE:
    kformat(out, capacity, "%s\n", kernel_version);
    break;
  case KIND_CPU_ONLINE:
    kformat(out, capacity, "%d\n", cpu_is_online(index) ? 1 : 0);
    break;
  case KIND_CPU_APICID: {
    const struct cpu_info *info = cpu_get_info(index);
    kformat(out, capacity, "%u\n", info ? info->lapic_id : 0);
    break;
  }
  case KIND_PCI_VENDOR:
    kformat(out, capacity, "0x%04x\n", pci_devices[index].vendor_id);
    break;
  case KIND_PCI_DEVICE:
    kformat(out, capacity, "0x%04x\n", pci_devices[index].device_id);
    break;
  case KIND_PCI_CLASS:
    kformat(out, capacity, "0x%02x%02x%02x\n", pci_devices[index].class_code,
            pci_devices[index].subclass,
            pci_devices[index].programming_interface);
    break;
  case KIND_PCI_REVISION:
    kformat(out, capacity, "0x%02x\n", pci_devices[index].revision);
    break;
  case KIND_BLOCK_SIZE:
    kformat(out, capacity, "%llu\n", snap->block_devices[index].sector_count);
    break;
  case KIND_BLOCK_SECTOR_SIZE:
    kformat(out, capacity, "%u\n", snap->block_devices[index].sector_size);
    break;
  case KIND_BLOCK_MODEL:
    kformat(out, capacity, "%s\n", snap->block_devices[index].model);
    break;
  case KIND_BLOCK_RO:
    kformat(out, capacity, "%d\n", snap->block_devices[index].writable ? 0 : 1);
    break;
  default:
    break;
  }
}

static int32_t sysfs_open(void *context, const char *path) {
  (void)context;
  struct snapshot snap;
  build_tree(&snap);
  const struct node *node = find_node(&snap, path);
  int32_t status = 0;
  char *data = 0;
  if (!node)
    status = FS_ERROR_NOT_FOUND;
  else if (node->kind == KIND_DIR)
    status = FS_ERROR_NOT_FILE;
  else {
    uint32_t capacity = 128;
    for (;;) {
      char *grown = krealloc(data, capacity);
      if (!grown) {
        status = FS_ERROR_NO_SPACE;
        break;
      }
      data = grown;
      generate(&snap, node, data, capacity);
      if (strlen(data) + 1 < capacity || capacity >= 65536)
        break;
      capacity *= 2;
    }
  }
  free_snapshot(&snap);
  if (status < 0) {
    kfree(data);
    return status;
  }
  uint32_t slot = 0;
  while (slot < file_capacity && files[slot])
    slot++;
  if (slot >= file_capacity) {
    uint32_t capacity = file_capacity ? file_capacity * 2 : 16;
    struct sysfs_file **grown = krealloc(files, sizeof(struct sysfs_file *) * capacity);
    if (!grown) {
      kfree(data);
      return FS_ERROR_NO_SPACE;
    }
    memset(grown + file_capacity, 0,
           sizeof(struct sysfs_file *) * (capacity - file_capacity));
    files = grown;
    file_capacity = capacity;
  }
  struct sysfs_file *file = kzalloc(sizeof(*file));
  if (!file) {
    kfree(data);
    return FS_ERROR_NO_SPACE;
  }
  file->data = data;
  file->length = strlen(data);
  files[slot] = file;
  return (int32_t)slot;
}

static struct sysfs_file *get_file(int32_t descriptor) {
  if (descriptor < 0 || (uint32_t)descriptor >= file_capacity)
    return 0;
  return files[descriptor];
}

static int32_t sysfs_read(void *context, int32_t descriptor, void *buffer,
                          uint32_t count) {
  (void)context;
  struct sysfs_file *file = get_file(descriptor);
  if (!file)
    return FS_ERROR_INVALID;
  if (file->position >= file->length)
    return 0;
  uint32_t remaining = file->length - file->position;
  uint32_t amount = count < remaining ? count : remaining;
  memcpy(buffer, file->data + file->position, amount);
  file->position += amount;
  return (int32_t)amount;
}

static int64_t sysfs_seek(void *context, int32_t descriptor, int64_t offset,
                          uint32_t whence) {
  (void)context;
  struct sysfs_file *file = get_file(descriptor);
  if (!file)
    return FS_ERROR_INVALID;
  int64_t base = whence == SEEK_CUR   ? (int64_t)file->position
                 : whence == SEEK_END ? (int64_t)file->length
                                      : 0;
  int64_t target = base + offset;
  if (target < 0)
    return FS_ERROR_INVALID;
  if (target > (int64_t)file->length)
    target = file->length;
  file->position = (uint32_t)target;
  return target;
}

static int32_t sysfs_close(void *context, int32_t descriptor) {
  (void)context;
  struct sysfs_file *file = get_file(descriptor);
  if (!file)
    return FS_ERROR_INVALID;
  kfree(file->data);
  kfree(file);
  files[descriptor] = 0;
  return 0;
}

static int32_t sysfs_stat(void *context, const char *path,
                          struct file_stat_info *out) {
  (void)context;
  struct snapshot snap;
  build_tree(&snap);
  const struct node *node = find_node(&snap, path);
  if (!node) {
    free_snapshot(&snap);
    return FS_ERROR_NOT_FOUND;
  }
  out->size = 0;
  out->is_directory = node->kind == KIND_DIR;
  out->reserved = FS_NODE_FILE;
  free_snapshot(&snap);
  return 0;
}

static bool child_name(const struct node *node, const char *directory,
                       uint32_t directory_length, const char **name) {
  const char *path = node->path;
  if (strncmp(path, directory, directory_length) != 0)
    return false;
  path += directory_length;
  if (directory_length > 1) {
    if (*path != '/')
      return false;
    path++;
  }
  if (!*path)
    return false;
  for (const char *c = path; *c; c++)
    if (*c == '/')
      return false;
  *name = path;
  return true;
}

static int32_t list_node(const char *path, void *entries, uint32_t capacity,
                         bool long_names) {
  struct snapshot snap;
  build_tree(&snap);
  const struct node *self = find_node(&snap, path);
  if (!self) {
    free_snapshot(&snap);
    return FS_ERROR_NOT_FOUND;
  }
  if (self->kind != KIND_DIR) {
    free_snapshot(&snap);
    return FS_ERROR_NOT_DIR;
  }
  const char *directory = self->path;
  uint32_t directory_length = strlen(directory);
  uint32_t count = 0;
  for (uint32_t i = 0; i < snap.node_count && count < capacity; i++) {
    const char *name;
    if (!child_name(&snap.nodes[i], directory, directory_length, &name))
      continue;
    uint8_t attributes = snap.nodes[i].kind == KIND_DIR ? FS_ATTRIBUTE_DIRECTORY : 0;
    if (long_names) {
      struct fs_directory_entry_long *entry =
          &((struct fs_directory_entry_long *)entries)[count];
      strncpy(entry->name, name, FS_LONG_NAME_CAPACITY - 1);
      entry->name[FS_LONG_NAME_CAPACITY - 1] = '\0';
      entry->size = 0;
      entry->attributes = attributes;
    } else {
      struct fs_directory_entry *entry =
          &((struct fs_directory_entry *)entries)[count];
      strncpy(entry->name, name, FS_DIRECTORY_NAME_CAPACITY - 1);
      entry->name[FS_DIRECTORY_NAME_CAPACITY - 1] = '\0';
      entry->size = 0;
      entry->attributes = attributes;
    }
    count++;
  }
  free_snapshot(&snap);
  return (int32_t)count;
}

static int32_t sysfs_list(void *context, const char *path,
                          struct fs_directory_entry *entries,
                          uint32_t capacity) {
  (void)context;
  return list_node(path, entries, capacity, false);
}

static int32_t sysfs_list_long(void *context, const char *path,
                               struct fs_directory_entry_long *entries,
                               uint32_t capacity) {
  (void)context;
  return list_node(path, entries, capacity, true);
}

const struct vfs_fs_ops vfs_sysfs_ops = {
    .name = "sysfs",
    .open = sysfs_open,
    .read = sysfs_read,
    .seek = sysfs_seek,
    .close = sysfs_close,
    .stat = sysfs_stat,
    .list = sysfs_list,
    .list_long = sysfs_list_long,
};
