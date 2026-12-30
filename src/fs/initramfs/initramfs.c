#include "initramfs.h"
#include <uapi/fs/fs_types.h>
#include <arch/x86_64/boot/install_source.h>
#include "../../kernel/diagnostics/klog.h"
#include "../../lib/string.h"
#include "../vfs/vfs.h"
#include "../../mm/pmm.h"

#define CPIO_HEADER_SIZE 110u
#define CPIO_ALIGNMENT 4u
#define INITRAMFS_MAX_FILES 4096u

struct initramfs_entry {
  uint64_t path_hash;
  uint32_t path_length;
  const void *data;
  uint32_t size;
  uint32_t ino;
  uint32_t nlink;
  uint32_t mode;
  uint32_t uid;
  uint32_t gid;
};

static const uint8_t *archive;
static uint64_t archive_size;
static struct initramfs_entry file_index[INITRAMFS_MAX_FILES];
static uint32_t file_count;

static uint32_t align4(uint32_t value) { return (value + 3u) & ~3u; }

static uint64_t path_hash(const char *path, uint32_t length) {
  uint64_t hash = 1469598103934665603ULL;
  for (uint32_t i = 0; i < length; i++) {
    hash ^= (uint8_t)path[i];
    hash *= 1099511628211ULL;
  }
  return hash;
}

static bool hex8(const uint8_t *text, uint32_t *value) {
  uint32_t result = 0;
  for (uint32_t i = 0; i < 8; i++) {
    uint8_t c = text[i];
    uint32_t digit;
    if (c >= '0' && c <= '9')
      digit = c - '0';
    else if (c >= 'a' && c <= 'f')
      digit = c - 'a' + 10;
    else if (c >= 'A' && c <= 'F')
      digit = c - 'A' + 10;
    else
      return false;
    result = (result << 4) | digit;
  }
  *value = result;
  return true;
}

static bool next_entry_links(uint32_t *offset, const char **name, uint32_t *name_size,
                             const void **data, uint32_t *data_size, uint32_t *ino,
                             uint32_t *nlink, uint32_t *mode, uint32_t *uid,
                             uint32_t *gid) {
  if (!archive || !offset || *offset > archive_size ||
      archive_size - *offset < CPIO_HEADER_SIZE)
    return false;
  const uint8_t *header = archive + *offset;
  if (memcmp(header, "070701", 6) && memcmp(header, "070702", 6))
    return false;
  uint32_t size, namesize, inode, links;
  if (!hex8(header + 54, &size) || !hex8(header + 94, &namesize) || !namesize ||
      !hex8(header + 6, &inode) || !hex8(header + 38, &links))
    return false;
  uint64_t name_at = (uint64_t)*offset + CPIO_HEADER_SIZE;
  uint64_t data_at = (uint64_t)align4((uint32_t)(name_at + namesize));
  uint64_t next = (uint64_t)align4((uint32_t)(data_at + size));
  if (name_at + namesize > archive_size || data_at + size > archive_size ||
      next > archive_size)
    return false;
  *name = (const char *)(archive + name_at);
  *name_size = namesize - 1;
  *data = archive + data_at;
  *data_size = size;
  *offset = (uint32_t)next;
  if (ino)
    *ino = inode;
  if (nlink)
    *nlink = links;
  uint32_t file_mode = 0, file_uid = 0, file_gid = 0;
  hex8(header + 14, &file_mode);
  hex8(header + 22, &file_uid);
  hex8(header + 30, &file_gid);
  if (mode)
    *mode = file_mode;
  if (uid)
    *uid = file_uid;
  if (gid)
    *gid = file_gid;
  return true;
}

static bool next_entry(uint32_t *offset, const char **name, uint32_t *name_size,
                       const void **data, uint32_t *data_size) {
  return next_entry_links(offset, name, name_size, data, data_size, 0, 0, 0, 0, 0);
}

static void resolve_links(void) {
  uint32_t linked = 0;
  for (uint32_t i = 0; i < file_count; i++) {
    struct initramfs_entry *e = &file_index[i];
    if (e->size || e->nlink < 2 || !e->ino)
      continue;
    for (uint32_t j = 0; j < file_count; j++) {
      struct initramfs_entry *t = &file_index[j];
      if (j != i && t->ino == e->ino && t->size) {
        e->data = t->data;
        e->size = t->size;
        linked++;
        break;
      }
    }
  }
  if (linked)
    klogf(KLOG_INFO, "initramfs: %u hard links resolved", linked);
}

static uint32_t indexed_size(const char *name, uint32_t length, uint32_t fallback) {
  uint64_t hash = path_hash(name, length);
  for (uint32_t i = 0; i < file_count; i++)
    if (file_index[i].path_length == length && file_index[i].path_hash == hash)
      return file_index[i].size;
  return fallback;
}

static bool cpio_module(const void *data, uint64_t size) {
  return data && size >= CPIO_HEADER_SIZE &&
         (memcmp(data, "070701", 6) == 0 || memcmp(data, "070702", 6) == 0);
}

bool initramfs_boot_image(const void **data, uint64_t *size) {
  if (!data || !size)
    return false;
  if (boot_get_module(INITRAMFS_BOOT_PATH, data, size) ||
      boot_get_module(INITRAMFS_ESP_ALIAS, data, size) ||
      boot_get_module("/boot/" INITRAMFS_ESP_ALIAS_NAME, data, size))
    return true;
  uint64_t count = boot_get_module_count();
  for (uint64_t i = 0; i < count; i++) {
    const void *module = 0;
    uint64_t module_size = 0;
    const char *path = 0;
    if (boot_get_module_by_index(i, &module, &module_size, &path) &&
        cpio_module(module, module_size)) {
      klogf(KLOG_INFO, "initramfs: using CPIO module %s", path ? path : "?");
      *data = module;
      *size = module_size;
      return true;
    }
  }
  return false;
}

bool initramfs_mount(void) {
  const void *data = 0;
  uint64_t size = 0;
  if (!initramfs_boot_image(&data, &size) || !data || size < CPIO_HEADER_SIZE ||
      size > UINT32_MAX)
    return false;
  archive = data;
  archive_size = size;
  file_count = 0;
  memset(file_index, 0, sizeof(file_index));
  uint32_t offset = 0;
  const char *name;
  uint32_t namesize, filesize, ino, nlink, fmode, fuid, fgid;
  const void *filedata;
  while (next_entry_links(&offset, &name, &namesize, &filedata, &filesize, &ino, &nlink,
                          &fmode, &fuid, &fgid)) {
    if (namesize == 10 && memcmp(name, "TRAILER!!!", 10) == 0) {
      resolve_links();
      klogf(KLOG_OK, "initramfs: mounted %u files (%llu KiB)", file_count,
            (unsigned long long)(archive_size / 1024));
      return true;
    }
    if (file_count >= INITRAMFS_MAX_FILES) {
      klog(KLOG_ERROR, "initramfs: file index capacity exceeded");
      break;
    }
    file_index[file_count].path_hash = path_hash(name, namesize);
    file_index[file_count].path_length = namesize;
    file_index[file_count].data = filedata;
    file_index[file_count].size = filesize;
    file_index[file_count].ino = ino;
    file_index[file_count].nlink = nlink;
    file_index[file_count].mode = fmode;
    file_index[file_count].uid = fuid;
    file_index[file_count].gid = fgid;
    file_count++;
  }
  archive = 0;
  archive_size = 0;
  file_count = 0;
  klog(KLOG_ERROR, "initramfs: invalid CPIO archive");
  return false;
}

bool initramfs_is_mounted(void) { return archive != 0; }

uint64_t initramfs_release(void) {
  if (!archive)
    return 0;
  const uint8_t *base = archive;
  uint64_t size = archive_size;
  archive = 0;
  archive_size = 0;
  file_count = 0;
  memset(file_index, 0, sizeof(file_index));
  uint64_t physical = pmm_virtual_to_physical((uint64_t)(uintptr_t)base);
  if (!physical)
    return 0;
  return pmm_release_range(physical, size) * PMM_PAGE_SIZE;
}

bool initramfs_find(const char *path, const void **data, uint32_t *size) {
  if (!archive || !path || !data || !size)
    return false;
  while (*path == '/')
    path++;
  uint32_t length = (uint32_t)strlen(path);
  uint64_t hash = path_hash(path, length);
  for (uint32_t i = 0; i < file_count; i++) {
    if (file_index[i].path_length == length &&
        file_index[i].path_hash == hash) {
      *data = file_index[i].data;
      *size = file_index[i].size;
      return true;
    }
  }
  return false;
}

bool initramfs_find_meta(const char *path, uint32_t *mode, uint32_t *uid,
                         uint32_t *gid) {
  if (!archive || !path)
    return false;
  while (*path == '/')
    path++;
  uint32_t length = (uint32_t)strlen(path);
  uint64_t hash = path_hash(path, length);
  for (uint32_t i = 0; i < file_count; i++) {
    if (file_index[i].path_length == length &&
        file_index[i].path_hash == hash) {
      *mode = file_index[i].mode & 07777u;
      *uid = file_index[i].uid;
      *gid = file_index[i].gid;
      return true;
    }
  }
  return false;
}

bool initramfs_directory_exists(const char *path) {
  if (!archive || !path)
    return false;
  while (*path == '/')
    path++;
  uint32_t prefix = (uint32_t)strlen(path);
  while (prefix && path[prefix - 1] == '/')
    prefix--;
  if (!prefix)
    return true;
  uint32_t offset = 0, namesize, filesize;
  const char *name;
  const void *filedata;
  while (next_entry(&offset, &name, &namesize, &filedata, &filesize)) {
    if (namesize == 10 && memcmp(name, "TRAILER!!!", 10) == 0)
      break;
    if (namesize > prefix + 1 && memcmp(name, path, prefix) == 0 &&
        name[prefix] == '/')
      return true;
  }
  return false;
}

static int32_t list_common(const char *path, void *entries, uint32_t capacity,
                           bool long_names) {
  if (!archive || !path || !entries || !capacity)
    return FS_ERROR_INVALID;
  while (*path == '/')
    path++;
  uint32_t prefix = (uint32_t)strlen(path);
  if (prefix && path[prefix - 1] != '/')
    return FS_ERROR_NOT_DIR;
  uint32_t offset = 0, count = 0, namesize, filesize;
  const char *name;
  const void *filedata;
  while (next_entry(&offset, &name, &namesize, &filedata, &filesize)) {
    if (namesize == 10 && memcmp(name, "TRAILER!!!", 10) == 0)
      break;
    if (namesize <= prefix || memcmp(name, path, prefix) != 0)
      continue;
    const char *base = name + prefix;
    uint32_t length = namesize - prefix;
    bool child = true;
    for (uint32_t i = 0; i < length; i++)
      if (base[i] == '/') {
        child = false;
        length = i;
        break;
      }
    if (!length || count >= capacity)
      continue;
    if (long_names) {
      struct fs_directory_entry_long *out = entries;
      uint32_t n = length < FS_LONG_NAME_CAPACITY - 1
                       ? length
                       : FS_LONG_NAME_CAPACITY - 1;
      bool seen = false;
      for (uint32_t k = 0; k < count && !child; k++)
        if (strlen(out[k].name) == n && memcmp(out[k].name, base, n) == 0)
          seen = true;
      if (seen)
        continue;
      memcpy(out[count].name, base, n);
      out[count].name[n] = 0;
      out[count].size = child ? indexed_size(name, namesize, filesize) : 0;
      out[count].attributes = child ? 0 : FS_ATTRIBUTE_DIRECTORY;
      memset(out[count].reserved, 0, 3);
    } else {
      struct fs_directory_entry *out = entries;
      uint32_t n = length < FS_DIRECTORY_NAME_CAPACITY - 1
                       ? length
                       : FS_DIRECTORY_NAME_CAPACITY - 1;
      bool seen = false;
      for (uint32_t k = 0; k < count && !child; k++)
        if (strlen(out[k].name) == n && memcmp(out[k].name, base, n) == 0)
          seen = true;
      if (seen)
        continue;
      memcpy(out[count].name, base, n);
      out[count].name[n] = 0;
      out[count].size = child ? indexed_size(name, namesize, filesize) : 0;
      out[count].attributes = child ? 0 : FS_ATTRIBUTE_DIRECTORY;
    }
    count++;
  }
  return (int32_t)count;
}

int32_t initramfs_list(const char *path, struct fs_directory_entry *entries,
                       uint32_t capacity) {
  return list_common(path, entries, capacity, false);
}
int32_t initramfs_list_long(const char *path,
                            struct fs_directory_entry_long *entries,
                            uint32_t capacity) {
  return list_common(path, entries, capacity, true);
}
