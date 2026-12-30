#include "fat32.h"
#include <uapi/fs/fs_types.h>
#include <uapi/fs/stat.h>
#include "../../vfs/fs_registry.h"
#include "../../../kernel/diagnostics/klog.h"
#include "../../../kernel/sync/mutex.h"
#include "../../../lib/string.h"
#include "../../../mm/kmalloc.h"

#define SECTOR 512u
#define BURST 32u
#define HANDLE_GROW 8u
#define CLUSTER_END 0x0FFFFFF8u
#define ATTR_VOLUME 0x08
#define ATTR_DIRECTORY 0x10
#define ATTR_LONG_NAME 0x0F
#define NAME_MAX_LEN 255

struct handle {
  bool used;
  uint32_t first;
  uint32_t size;
  uint32_t position;
  uint32_t current;
  uint32_t current_index;
};

struct fat_geometry {
  uint32_t sectors_per_cluster;
  uint32_t fat_lba;
  uint32_t data_lba;
  uint32_t root_cluster;
  uint32_t cluster_count;
  uint32_t fat_count;
  uint32_t fat_size;
  uint32_t total_sectors;
  uint32_t fsinfo_lba;
  uint32_t serial;
  bool has_serial;
};

struct fat_volume {
  mutex_t lock;
  bool ready;
  struct fs_source source;
  uint32_t sectors_per_cluster;
  uint32_t fat_lba;
  uint32_t data_lba;
  uint32_t root_cluster;
  uint32_t cluster_count;
  uint32_t fat_count;
  uint32_t fat_size;
  uint32_t total_sectors;
  uint32_t fsinfo_lba;
  uint32_t alloc_hint;
  bool fsinfo_touched;
  bool fat_valid;
  uint32_t fat_lba_cached;
  uint8_t fat_sector[SECTOR];
  bool scan_valid;
  uint32_t scan_lba_cached;
  uint8_t scan_sector[SECTOR];
  struct handle *handles;
  uint32_t handle_count;
  uint32_t open_count;
};

struct entry {
  char name[NAME_MAX_LEN + 1];
  char alias[13];
  uint8_t attributes;
  uint32_t cluster;
  uint32_t size;
  uint32_t entry_lba;
  uint32_t entry_offset;
};

struct dir_iter {
  uint32_t cluster;
  uint32_t sector;
  uint32_t index;
  bool long_valid;
  uint8_t long_checksum;
  char long_name[NAME_MAX_LEN + 1];
};


static uint16_t le16(const uint8_t *p) {
  return (uint16_t)(p[0] | (p[1] << 8));
}

static uint32_t le32(const uint8_t *p) {
  return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
         ((uint32_t)p[3] << 24);
}

static bool read_run(struct fat_volume *vol, uint32_t lba, void *buffer,
                     uint32_t count) {
  uint8_t *out = buffer;
  while (count) {
    uint32_t now = count > BURST ? BURST : count;
    if (!fs_source_read(&vol->source, lba, out, now))
      return false;
    lba += now;
    out += now * SECTOR;
    count -= now;
  }
  return true;
}

static bool lba_allowed(struct fat_volume *vol, uint32_t lba, uint32_t count) {
  return (uint64_t)lba + count <= vol->total_sectors;
}

static bool write_run(struct fat_volume *vol, uint32_t lba, const void *buffer,
                      uint32_t count) {
  const uint8_t *in = buffer;
  if (!lba_allowed(vol, lba, count))
    return false;
  vol->scan_valid = false;
  while (count) {
    uint32_t now = count > BURST ? BURST : count;
    if (!fs_source_write(&vol->source, lba, in, now))
      return false;
    lba += now;
    in += now * SECTOR;
    count -= now;
  }
  return true;
}

static const uint8_t *scan_sector(struct fat_volume *vol, uint32_t lba) {
  if (!vol->scan_valid || vol->scan_lba_cached != lba) {
    if (!read_run(vol, lba, vol->scan_sector, 1)) {
      vol->scan_valid = false;
      return 0;
    }
    vol->scan_valid = true;
    vol->scan_lba_cached = lba;
  }
  return vol->scan_sector;
}

static bool cluster_valid(struct fat_volume *vol, uint32_t cluster) {
  return cluster >= 2 && cluster < vol->cluster_count + 2;
}

static uint32_t cluster_lba(struct fat_volume *vol, uint32_t cluster) {
  return vol->data_lba + (cluster - 2) * vol->sectors_per_cluster;
}

static bool fat_load(struct fat_volume *vol, uint32_t relative) {
  uint32_t lba = vol->fat_lba + relative;
  if (vol->fat_valid && vol->fat_lba_cached == lba)
    return true;
  if (!read_run(vol, lba, vol->fat_sector, 1)) {
    vol->fat_valid = false;
    return false;
  }
  vol->fat_valid = true;
  vol->fat_lba_cached = lba;
  return true;
}

static uint32_t fat_next(struct fat_volume *vol, uint32_t cluster) {
  if (!cluster_valid(vol, cluster))
    return CLUSTER_END;
  uint32_t offset = cluster * 4;
  if (!fat_load(vol, offset / SECTOR))
    return CLUSTER_END;
  return le32(vol->fat_sector + offset % SECTOR) & 0x0FFFFFFFu;
}

static char lower(char c) {
  return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c;
}

static bool equal_nocase(const char *a, const char *b) {
  while (*a && *b) {
    if (lower(*a) != lower(*b))
      return false;
    a++;
    b++;
  }
  return *a == *b;
}

static uint8_t short_checksum(const uint8_t *name) {
  uint8_t sum = 0;
  for (int i = 0; i < 11; i++)
    sum = (uint8_t)(((sum & 1) ? 0x80 : 0) + (sum >> 1) + name[i]);
  return sum;
}

static void build_alias(const uint8_t *raw, char out[13]) {
  uint8_t flags = raw[12];
  uint32_t n = 0;
  uint32_t base = 8;
  while (base && raw[base - 1] == ' ')
    base--;
  for (uint32_t i = 0; i < base; i++) {
    char c = (char)raw[i];
    if (i == 0 && (uint8_t)c == 0x05)
      c = (char)0xE5;
    out[n++] = (flags & 0x08) ? lower(c) : c;
  }
  uint32_t ext = 3;
  while (ext && raw[8 + ext - 1] == ' ')
    ext--;
  if (ext) {
    out[n++] = '.';
    for (uint32_t i = 0; i < ext; i++) {
      char c = (char)raw[8 + i];
      out[n++] = (flags & 0x10) ? lower(c) : c;
    }
  }
  out[n] = 0;
}

static void store_long_part(struct dir_iter *it, const uint8_t *raw) {
  static const uint8_t offsets[13] = {1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30};
  uint32_t seq = raw[0] & 0x1Fu;
  if (!seq)
    return;
  if (raw[0] & 0x40) {
    memset(it->long_name, 0, sizeof(it->long_name));
    it->long_valid = true;
    it->long_checksum = raw[13];
  }
  if (!it->long_valid || raw[13] != it->long_checksum)
    return;
  uint32_t base = (seq - 1) * 13;
  for (uint32_t k = 0; k < 13; k++) {
    uint16_t unit = le16(raw + offsets[k]);
    if (base + k >= NAME_MAX_LEN)
      return;
    if (unit == 0x0000 || unit == 0xFFFF)
      continue;
    it->long_name[base + k] = unit < 0x80 ? (char)unit : '?';
  }
}

static bool dir_next(struct fat_volume *vol, struct dir_iter *it, struct entry *out) {
  while (cluster_valid(vol, it->cluster)) {
    const uint8_t *sector = scan_sector(vol, cluster_lba(vol, it->cluster) + it->sector);
    if (!sector) {
      it->cluster = CLUSTER_END;
      return false;
    }
    const uint8_t *raw = sector + it->index * 32;
    uint32_t previous_cluster = it->cluster;
    uint32_t previous_sector = it->sector;
    uint32_t previous_index = it->index;
    it->index++;
    if (it->index == SECTOR / 32) {
      it->index = 0;
      it->sector++;
      if (it->sector == vol->sectors_per_cluster) {
        it->sector = 0;
        it->cluster = fat_next(vol, it->cluster);
      }
    }
    if (raw[0] == 0x00) {
      it->cluster = CLUSTER_END;
      return false;
    }
    uint32_t here_lba = cluster_lba(vol, previous_cluster) + previous_sector;
    uint32_t here_offset = previous_index * 32;
    if (raw[0] == 0xE5) {
      it->long_valid = false;
      continue;
    }
    uint8_t attributes = raw[11];
    if ((attributes & ATTR_LONG_NAME) == ATTR_LONG_NAME) {
      store_long_part(it, raw);
      continue;
    }
    if (attributes & ATTR_VOLUME) {
      it->long_valid = false;
      continue;
    }
    build_alias(raw, out->alias);
    if (it->long_valid && it->long_name[0] &&
        it->long_checksum == short_checksum(raw))
      memcpy(out->name, it->long_name, sizeof(out->name));
    else
      memcpy(out->name, out->alias, sizeof(out->alias));
    out->name[NAME_MAX_LEN] = 0;
    it->long_valid = false;
    out->attributes = attributes;
    out->cluster = ((uint32_t)le16(raw + 20) << 16) | le16(raw + 26);
    out->size = le32(raw + 28);
    out->entry_lba = here_lba;
    out->entry_offset = here_offset;
    return true;
  }
  return false;
}

static bool is_dot(const struct entry *e) {
  return strcmp(e->alias, ".") == 0 || strcmp(e->alias, "..") == 0;
}

static void iter_start(struct dir_iter *it, uint32_t cluster) {
  memset(it, 0, sizeof(*it));
  it->cluster = cluster;
}

static int32_t find_child(struct fat_volume *vol, uint32_t dir_cluster, const char *name,
                          struct entry *out) {
  struct dir_iter it;
  iter_start(&it, dir_cluster);
  while (dir_next(vol, &it, out)) {
    if (is_dot(out))
      continue;
    if (equal_nocase(out->name, name) || equal_nocase(out->alias, name))
      return 0;
  }
  return FS_ERROR_NOT_FOUND;
}

static int32_t resolve(struct fat_volume *vol, const char *path, struct entry *out) {
  memset(out, 0, sizeof(*out));
  out->attributes = ATTR_DIRECTORY;
  out->cluster = vol->root_cluster;
  while (*path) {
    while (*path == '/')
      path++;
    if (!*path)
      break;
    char part[NAME_MAX_LEN + 1];
    uint32_t n = 0;
    while (*path && *path != '/') {
      if (n >= NAME_MAX_LEN)
        return FS_ERROR_INVALID;
      part[n++] = *path++;
    }
    part[n] = 0;
    if (strcmp(part, ".") == 0)
      continue;
    if (!(out->attributes & ATTR_DIRECTORY))
      return FS_ERROR_NOT_DIR;
    struct entry next;
    int32_t status = find_child(vol, out->cluster ? out->cluster : vol->root_cluster,
                                part, &next);
    if (status < 0)
      return status;
    *out = next;
    if ((out->attributes & ATTR_DIRECTORY) && out->cluster == 0)
      out->cluster = vol->root_cluster;
  }
  return 0;
}

static struct handle *handle_of(struct fat_volume *vol, int32_t descriptor) {
  if (descriptor < 0 || (uint32_t)descriptor >= vol->handle_count ||
      !vol->handles[descriptor].used)
    return 0;
  return &vol->handles[descriptor];
}

static int32_t fat32_open(void *context, const char *path) {
  struct fat_volume *vol = context;
  MUTEX_SCOPE(&vol->lock);
  struct entry found;
  int32_t status = resolve(vol, path, &found);
  if (status < 0)
    return status;
  if (found.attributes & ATTR_DIRECTORY)
    return FS_ERROR_NOT_FILE;
  uint32_t slot = 0;
  while (slot < vol->handle_count && vol->handles[slot].used)
    slot++;
  if (slot == vol->handle_count) {
    uint32_t grown = vol->handle_count + HANDLE_GROW;
    struct handle *table = krealloc(vol->handles, grown * sizeof(*table));
    if (!table)
      return FS_ERROR_NO_SPACE;
    memset(table + vol->handle_count, 0,
           (grown - vol->handle_count) * sizeof(*table));
    vol->handles = table;
    vol->handle_count = grown;
  }
  struct handle *h = &vol->handles[slot];
  h->used = true;
  h->first = found.cluster;
  h->size = found.size;
  h->position = 0;
  h->current = found.cluster;
  h->current_index = 0;
  vol->open_count++;
  return (int32_t)slot;
}

static int32_t fat32_read(void *context, int32_t descriptor, void *buffer,
                          uint32_t count) {
  struct fat_volume *vol = context;
  MUTEX_SCOPE(&vol->lock);
  struct handle *h = handle_of(vol, descriptor);
  if (!h || !buffer)
    return FS_ERROR_INVALID;
  if (h->position >= h->size)
    return 0;
  if (count > h->size - h->position)
    count = h->size - h->position;
  uint32_t cluster_bytes = vol->sectors_per_cluster * SECTOR;
  uint8_t *out = buffer;
  uint32_t done = 0;
  while (done < count) {
    uint32_t index = h->position / cluster_bytes;
    if (index < h->current_index || !cluster_valid(vol, h->current)) {
      h->current = h->first;
      h->current_index = 0;
    }
    while (h->current_index < index && cluster_valid(vol, h->current)) {
      h->current = fat_next(vol, h->current);
      h->current_index++;
    }
    if (!cluster_valid(vol, h->current))
      break;
    uint32_t within = h->position % cluster_bytes;
    uint32_t sector_in_cluster = within / SECTOR;
    uint32_t offset = within % SECTOR;
    uint32_t lba = cluster_lba(vol, h->current) + sector_in_cluster;
    uint32_t left = count - done;
    if (offset == 0 && left >= SECTOR) {
      uint32_t sectors = left / SECTOR;
      uint32_t room = vol->sectors_per_cluster - sector_in_cluster;
      if (sectors > room)
        sectors = room;
      if (sectors > BURST)
        sectors = BURST;
      if (!read_run(vol, lba, out + done, sectors))
        return done ? (int32_t)done : FS_ERROR_IO;
      done += sectors * SECTOR;
      h->position += sectors * SECTOR;
      continue;
    }
    const uint8_t *sector = scan_sector(vol, lba);
    if (!sector)
      return done ? (int32_t)done : FS_ERROR_IO;
    uint32_t chunk = SECTOR - offset;
    if (chunk > left)
      chunk = left;
    memcpy(out + done, sector + offset, chunk);
    done += chunk;
    h->position += chunk;
  }
  return (int32_t)done;
}

static int64_t fat32_seek(void *context, int32_t descriptor, int64_t offset,
                          uint32_t whence) {
  struct fat_volume *vol = context;
  MUTEX_SCOPE(&vol->lock);
  struct handle *h = handle_of(vol, descriptor);
  if (!h)
    return FS_ERROR_INVALID;
  int64_t base = whence == SEEK_SET   ? 0
                 : whence == SEEK_CUR ? (int64_t)h->position
                 : whence == SEEK_END ? (int64_t)h->size
                                      : -1;
  if (base < 0)
    return FS_ERROR_INVALID;
  int64_t target = base + offset;
  if (target < 0 || target > (int64_t)h->size)
    return FS_ERROR_INVALID;
  h->position = (uint32_t)target;
  return target;
}

static int32_t fat32_close(void *context, int32_t descriptor) {
  struct fat_volume *vol = context;
  MUTEX_SCOPE(&vol->lock);
  struct handle *h = handle_of(vol, descriptor);
  if (!h)
    return FS_ERROR_INVALID;
  h->used = false;
  vol->open_count--;
  return 0;
}

static int32_t fat32_stat(void *context, const char *path,
                          struct file_stat_info *out) {
  struct fat_volume *vol = context;
  MUTEX_SCOPE(&vol->lock);
  struct entry found;
  int32_t status = resolve(vol, path, &found);
  if (status < 0)
    return status;
  out->size = (found.attributes & ATTR_DIRECTORY) ? 0 : found.size;
  out->is_directory = (found.attributes & ATTR_DIRECTORY) ? 1 : 0;
  out->reserved = 0;
  return 0;
}

static int32_t list_names(struct fat_volume *vol, const char *path, void *entries, uint32_t capacity,
                          bool long_names) {
  struct entry dir;
  int32_t status = resolve(vol, path, &dir);
  if (status < 0)
    return status;
  if (!(dir.attributes & ATTR_DIRECTORY))
    return FS_ERROR_NOT_DIR;
  struct dir_iter it;
  iter_start(&it, dir.cluster ? dir.cluster : vol->root_cluster);
  struct entry e;
  uint32_t count = 0;
  while (count < capacity && dir_next(vol, &it, &e)) {
    if (is_dot(&e))
      continue;
    uint8_t attributes = (e.attributes & ATTR_DIRECTORY) ? FS_ATTRIBUTE_DIRECTORY : 0;
    uint32_t size = (e.attributes & ATTR_DIRECTORY) ? 0 : e.size;
    if (long_names) {
      struct fs_directory_entry_long *slot =
          &((struct fs_directory_entry_long *)entries)[count];
      memset(slot, 0, sizeof(*slot));
      strncpy(slot->name, e.name, FS_LONG_NAME_CAPACITY - 1);
      slot->size = size;
      slot->attributes = attributes;
    } else {
      struct fs_directory_entry *slot =
          &((struct fs_directory_entry *)entries)[count];
      memset(slot, 0, sizeof(*slot));
      strncpy(slot->name, e.alias, FS_DIRECTORY_NAME_CAPACITY - 1);
      slot->size = size;
      slot->attributes = attributes;
    }
    count++;
  }
  return (int32_t)count;
}

static int32_t fat32_list(void *context, const char *path,
                          struct fs_directory_entry *entries, uint32_t capacity) {
  struct fat_volume *vol = context;
  MUTEX_SCOPE(&vol->lock);
  return list_names(vol, path, entries, capacity, false);
}

static int32_t fat32_list_long(void *context, const char *path,
                               struct fs_directory_entry_long *entries,
                               uint32_t capacity) {
  struct fat_volume *vol = context;
  MUTEX_SCOPE(&vol->lock);
  return list_names(vol, path, entries, capacity, true);
}

static void put32(uint8_t *p, uint32_t v) {
  p[0] = (uint8_t)v;
  p[1] = (uint8_t)(v >> 8);
  p[2] = (uint8_t)(v >> 16);
  p[3] = (uint8_t)(v >> 24);
}

static void put16(uint8_t *p, uint16_t v) {
  p[0] = (uint8_t)v;
  p[1] = (uint8_t)(v >> 8);
}

static void touch_fsinfo(struct fat_volume *vol) {
  if (vol->fsinfo_touched || !vol->fsinfo_lba)
    return;
  vol->fsinfo_touched = true;
  uint8_t info[SECTOR];
  if (!read_run(vol, vol->fsinfo_lba, info, 1))
    return;
  if (le32(info) != 0x41615252u || le32(info + 484) != 0x61417272u)
    return;
  put32(info + 488, 0xFFFFFFFFu);
  put32(info + 492, 0xFFFFFFFFu);
  (void)write_run(vol, vol->fsinfo_lba, info, 1);
}

static bool fat_set(struct fat_volume *vol, uint32_t cluster, uint32_t value) {
  if (!cluster_valid(vol, cluster))
    return false;
  uint32_t offset = cluster * 4;
  uint32_t relative = offset / SECTOR;
  if (!fat_load(vol, relative))
    return false;
  uint8_t *entry = vol->fat_sector + offset % SECTOR;
  put32(entry, (le32(entry) & 0xF0000000u) | (value & 0x0FFFFFFFu));
  for (uint32_t copy = 0; copy < vol->fat_count; copy++) {
    if (!write_run(vol, vol->fat_lba + copy * vol->fat_size + relative,
                   vol->fat_sector, 1))
      return false;
  }
  return true;
}

static uint32_t fat_alloc(struct fat_volume *vol) {
  uint32_t total = vol->cluster_count;
  uint32_t start = vol->alloc_hint;
  if (start < 2 || start >= total + 2)
    start = 2;
  for (uint32_t i = 0; i < total; i++) {
    uint32_t cluster = 2 + (start - 2 + i) % total;
    if (fat_next(vol, cluster) != 0)
      continue;
    if (!fat_set(vol, cluster, 0x0FFFFFFFu))
      return 0;
    vol->alloc_hint = cluster + 1;
    return cluster;
  }
  return 0;
}

static void chain_free(struct fat_volume *vol, uint32_t cluster) {
  uint32_t guard = vol->cluster_count + 2;
  while (cluster_valid(vol, cluster) && guard--) {
    uint32_t next = fat_next(vol, cluster);
    if (!fat_set(vol, cluster, 0))
      return;
    cluster = next;
  }
}

static int32_t update_entry(struct fat_volume *vol, const struct entry *e) {
  if (!e->entry_lba)
    return FS_ERROR_INVALID;
  uint8_t sector[SECTOR];
  if (!read_run(vol, e->entry_lba, sector, 1))
    return FS_ERROR_IO;
  uint8_t *raw = sector + e->entry_offset;
  put16(raw + 20, (uint16_t)(e->cluster >> 16));
  put16(raw + 26, (uint16_t)e->cluster);
  put32(raw + 28, e->size);
  if (!write_run(vol, e->entry_lba, sector, 1))
    return FS_ERROR_IO;
  return 0;
}

static bool file_is_open(struct fat_volume *vol, uint32_t first) {
  for (uint32_t i = 0; i < vol->handle_count; i++)
    if (vol->handles[i].used && first && vol->handles[i].first == first)
      return true;
  return false;
}

static int32_t file_write_at(struct fat_volume *vol, struct entry *e, uint32_t offset,
                             const uint8_t *data, uint32_t count) {
  if (offset > e->size)
    return FS_ERROR_INVALID;
  if ((uint64_t)offset + count > 0xFFFFFFFFull)
    return FS_ERROR_NO_SPACE;
  touch_fsinfo(vol);
  uint32_t cluster_bytes = vol->sectors_per_cluster * SECTOR;
  uint32_t end = offset + count;
  uint32_t need = (end + cluster_bytes - 1) / cluster_bytes;
  uint32_t have = 0;
  uint32_t last = 0;
  uint32_t walk = e->cluster;
  while (have < need && cluster_valid(vol, walk)) {
    last = walk;
    have++;
    walk = fat_next(vol, walk);
  }
  bool grown = false;
  while (have < need) {
    uint32_t fresh = fat_alloc(vol);
    if (!fresh)
      return FS_ERROR_NO_SPACE;
    if (last) {
      if (!fat_set(vol, last, fresh))
        return FS_ERROR_IO;
    } else {
      e->cluster = fresh;
    }
    last = fresh;
    have++;
    grown = true;
  }
  uint32_t position = offset;
  const uint8_t *source = data;
  uint32_t current = e->cluster;
  uint32_t index = 0;
  while (position < end) {
    uint32_t wanted = position / cluster_bytes;
    while (index < wanted) {
      current = fat_next(vol, current);
      index++;
    }
    if (!cluster_valid(vol, current))
      return FS_ERROR_IO;
    uint32_t within = position % cluster_bytes;
    uint32_t sector_in_cluster = within / SECTOR;
    uint32_t sector_offset = within % SECTOR;
    uint32_t lba = cluster_lba(vol, current) + sector_in_cluster;
    uint32_t left = end - position;
    if (sector_offset == 0 && left >= SECTOR) {
      uint32_t sectors = left / SECTOR;
      uint32_t room = vol->sectors_per_cluster - sector_in_cluster;
      if (sectors > room)
        sectors = room;
      if (sectors > BURST)
        sectors = BURST;
      if (!write_run(vol, lba, source, sectors))
        return FS_ERROR_IO;
      source += sectors * SECTOR;
      position += sectors * SECTOR;
      continue;
    }
    uint8_t scratch[SECTOR];
    uint32_t chunk = SECTOR - sector_offset;
    if (chunk > left)
      chunk = left;
    if (position - sector_offset < e->size) {
      if (!read_run(vol, lba, scratch, 1))
        return FS_ERROR_IO;
    } else {
      memset(scratch, 0, SECTOR);
    }
    memcpy(scratch + sector_offset, source, chunk);
    if (!write_run(vol, lba, scratch, 1))
      return FS_ERROR_IO;
    source += chunk;
    position += chunk;
  }
  (void)grown;
  if (end > e->size)
    e->size = end;
  return update_entry(vol, e);
}

static int32_t file_truncate(struct fat_volume *vol, struct entry *e) {
  touch_fsinfo(vol);
  uint32_t first = e->cluster;
  e->cluster = 0;
  e->size = 0;
  int32_t status = update_entry(vol, e);
  if (status < 0)
    return status;
  chain_free(vol, first);
  return 0;
}

static bool short_char_ok(char c) {
  if (c >= 'A' && c <= 'Z')
    return true;
  if (c >= 'a' && c <= 'z')
    return true;
  if (c >= '0' && c <= '9')
    return true;
  return c == '_' || c == '-' || c == '$' || c == '~' || c == '!' || c == '#' ||
         c == '%' || c == '&' || c == '@' || c == '^' || c == '(' || c == ')';
}

static int32_t short_name_of(const char *leaf, uint8_t raw[11], uint8_t *flags) {
  uint32_t length = (uint32_t)strlen(leaf);
  if (!length)
    return FS_ERROR_INVALID;
  if (length > 12)
    return FS_ERROR_UNSUPPORTED;
  int32_t dot = -1;
  for (uint32_t i = 0; i < length; i++) {
    if (leaf[i] == '.') {
      if (dot >= 0)
        return FS_ERROR_UNSUPPORTED;
      dot = (int32_t)i;
    } else if (!short_char_ok(leaf[i])) {
      return FS_ERROR_UNSUPPORTED;
    }
  }
  uint32_t base_length = dot < 0 ? length : (uint32_t)dot;
  uint32_t ext_length = dot < 0 ? 0 : length - (uint32_t)dot - 1;
  if (!base_length || base_length > 8 || ext_length > 3)
    return FS_ERROR_UNSUPPORTED;
  bool base_lower = false, base_upper = false, ext_lower = false, ext_upper = false;
  memset(raw, ' ', 11);
  for (uint32_t i = 0; i < base_length; i++) {
    char c = leaf[i];
    if (c >= 'a' && c <= 'z') {
      base_lower = true;
      c = (char)(c - 32);
    } else if (c >= 'A' && c <= 'Z') {
      base_upper = true;
    }
    raw[i] = (uint8_t)c;
  }
  for (uint32_t i = 0; i < ext_length; i++) {
    char c = leaf[base_length + 1 + i];
    if (c >= 'a' && c <= 'z') {
      ext_lower = true;
      c = (char)(c - 32);
    } else if (c >= 'A' && c <= 'Z') {
      ext_upper = true;
    }
    raw[8 + i] = (uint8_t)c;
  }
  if ((base_lower && base_upper) || (ext_lower && ext_upper))
    return FS_ERROR_UNSUPPORTED;
  *flags = (uint8_t)((base_lower ? 0x08 : 0) | (ext_lower ? 0x10 : 0));
  return 0;
}

static bool dir_free_slot(struct fat_volume *vol, uint32_t dir_cluster, uint32_t *lba, uint32_t *offset) {
  uint32_t cluster = dir_cluster;
  uint32_t last = 0;
  uint32_t guard = vol->cluster_count + 2;
  while (cluster_valid(vol, cluster) && guard--) {
    for (uint32_t s = 0; s < vol->sectors_per_cluster; s++) {
      const uint8_t *sector = scan_sector(vol, cluster_lba(vol, cluster) + s);
      if (!sector)
        return false;
      for (uint32_t i = 0; i < SECTOR / 32; i++) {
        uint8_t first = sector[i * 32];
        if (first == 0x00 || first == 0xE5) {
          *lba = cluster_lba(vol, cluster) + s;
          *offset = i * 32;
          return true;
        }
      }
    }
    last = cluster;
    cluster = fat_next(vol, cluster);
  }
  if (!last)
    return false;
  uint32_t fresh = fat_alloc(vol);
  if (!fresh)
    return false;
  uint8_t zero[SECTOR];
  memset(zero, 0, SECTOR);
  for (uint32_t s = 0; s < vol->sectors_per_cluster; s++)
    if (!write_run(vol, cluster_lba(vol, fresh) + s, zero, 1))
      return false;
  if (!fat_set(vol, last, fresh))
    return false;
  *lba = cluster_lba(vol, fresh);
  *offset = 0;
  return true;
}

static int32_t split_parent(struct fat_volume *vol, const char *path, struct entry *parent, char *leaf) {
  uint32_t length = (uint32_t)strlen(path);
  while (length && path[length - 1] == '/')
    length--;
  uint32_t cut = length;
  while (cut && path[cut - 1] != '/')
    cut--;
  uint32_t leaf_length = length - cut;
  if (!leaf_length || leaf_length > NAME_MAX_LEN)
    return FS_ERROR_INVALID;
  memcpy(leaf, path + cut, leaf_length);
  leaf[leaf_length] = 0;
  char directory[NAME_MAX_LEN * 4];
  if (cut >= sizeof(directory))
    return FS_ERROR_INVALID;
  memcpy(directory, path, cut);
  directory[cut] = 0;
  int32_t status = resolve(vol, directory, parent);
  if (status < 0)
    return status;
  if (!(parent->attributes & ATTR_DIRECTORY))
    return FS_ERROR_NOT_DIR;
  if (!parent->cluster)
    parent->cluster = vol->root_cluster;
  return 0;
}

static int32_t create_entry(struct fat_volume *vol, const char *path, struct entry *out) {
  struct entry parent;
  char leaf[NAME_MAX_LEN + 1];
  int32_t status = split_parent(vol, path, &parent, leaf);
  if (status < 0)
    return status;
  struct entry existing;
  if (find_child(vol, parent.cluster, leaf, &existing) == 0)
    return FS_ERROR_EXISTS;
  uint8_t raw[11];
  uint8_t flags = 0;
  status = short_name_of(leaf, raw, &flags);
  if (status < 0)
    return status;
  touch_fsinfo(vol);
  uint32_t lba = 0, offset = 0;
  if (!dir_free_slot(vol, parent.cluster, &lba, &offset))
    return FS_ERROR_NO_SPACE;
  uint8_t sector[SECTOR];
  if (!read_run(vol, lba, sector, 1))
    return FS_ERROR_IO;
  uint8_t *entry = sector + offset;
  memset(entry, 0, 32);
  memcpy(entry, raw, 11);
  entry[11] = 0x20;
  entry[12] = flags;
  put16(entry + 16, 0x0021);
  put16(entry + 18, 0x0021);
  put16(entry + 24, 0x0021);
  if (!write_run(vol, lba, sector, 1))
    return FS_ERROR_IO;
  memset(out, 0, sizeof(*out));
  build_alias(entry, out->alias);
  memcpy(out->name, out->alias, sizeof(out->alias));
  out->attributes = 0x20;
  out->entry_lba = lba;
  out->entry_offset = offset;
  return 0;
}

static int32_t obtain_file(struct fat_volume *vol, const char *path, struct entry *out) {
  int32_t status = resolve(vol, path, out);
  if (status == FS_ERROR_NOT_FOUND)
    return create_entry(vol, path, out);
  if (status < 0)
    return status;
  if (out->attributes & ATTR_DIRECTORY)
    return FS_ERROR_NOT_FILE;
  return 0;
}

static int32_t fat32_create_file(void *context, const char *path) {
  struct fat_volume *vol = context;
  MUTEX_SCOPE(&vol->lock);
  struct entry created;
  return create_entry(vol, path, &created);
}

static int32_t fat32_write_file(void *context, const char *path,
                                const void *buffer, uint32_t count) {
  struct fat_volume *vol = context;
  MUTEX_SCOPE(&vol->lock);
  struct entry e;
  int32_t status = obtain_file(vol, path, &e);
  if (status < 0)
    return status;
  if (file_is_open(vol, e.cluster))
    return FS_ERROR_BUSY;
  status = file_truncate(vol, &e);
  if (status < 0)
    return status;
  if (count) {
    status = file_write_at(vol, &e, 0, buffer, count);
    if (status < 0)
      return status;
  }
  return (int32_t)count;
}

static int32_t fat32_append_file(void *context, const char *path,
                                 const void *buffer, uint32_t count) {
  struct fat_volume *vol = context;
  MUTEX_SCOPE(&vol->lock);
  struct entry e;
  int32_t status = obtain_file(vol, path, &e);
  if (status < 0)
    return status;
  if (file_is_open(vol, e.cluster))
    return FS_ERROR_BUSY;
  if (!count)
    return 0;
  status = file_write_at(vol, &e, e.size, buffer, count);
  if (status < 0)
    return status;
  return (int32_t)count;
}

static bool fat32_is_ready(void *context) {
  struct fat_volume *vol = context;
  return vol->ready;
}

const struct vfs_fs_ops fat32_ops = {
    .name = "fat32",
    .open = fat32_open,
    .read = fat32_read,
    .seek = fat32_seek,
    .close = fat32_close,
    .stat = fat32_stat,
    .list = fat32_list,
    .list_long = fat32_list_long,
    .create_file = fat32_create_file,
    .write_file = fat32_write_file,
    .append_file = fat32_append_file,
    .is_ready = fat32_is_ready,
};

static bool bpb_parse(const uint8_t *boot, struct fat_geometry *geo) {
  if (boot[510] != 0x55 || boot[511] != 0xAA)
    return false;
  uint32_t spc = boot[13];
  uint32_t reserved = le16(boot + 14);
  uint32_t fats = boot[16];
  uint32_t total = le16(boot + 19) ? le16(boot + 19) : le32(boot + 32);
  uint32_t fat_size = le32(boot + 36);
  uint32_t root = le32(boot + 44);
  if (le16(boot + 11) != SECTOR || !spc || (spc & (spc - 1)) || spc > 128)
    return false;
  if (!reserved || !fats || le16(boot + 17) != 0 || le16(boot + 22) != 0)
    return false;
  if (!fat_size || !total || root < 2)
    return false;
  uint64_t overhead = (uint64_t)reserved + (uint64_t)fats * fat_size;
  if (overhead >= total)
    return false;
  uint32_t clusters = (uint32_t)((total - overhead) / spc);
  if (clusters < 65525)
    return false;
  geo->sectors_per_cluster = spc;
  geo->fat_lba = reserved;
  geo->data_lba = reserved + fats * fat_size;
  geo->root_cluster = root;
  geo->cluster_count = clusters;
  geo->fat_count = fats;
  geo->fat_size = fat_size;
  geo->total_sectors = total;
  geo->fsinfo_lba = le16(boot + 48);
  geo->has_serial = boot[66] == 0x29;
  geo->serial = geo->has_serial ? le32(boot + 67) : 0;
  return true;
}

bool fat32_probe(const struct fs_source *source, uint8_t uuid[16]) {
  struct fs_source local = *source;
  uint8_t boot[SECTOR];
  struct fat_geometry geo;
  if (!fs_source_read(&local, 0, boot, 1) || !bpb_parse(boot, &geo))
    return false;
  if (uuid) {
    memset(uuid, 0, 16);
    if (geo.has_serial)
      put32(uuid, geo.serial);
  }
  return true;
}

void *fat32_mount(const struct fs_source *source, uint32_t flags) {
  (void)flags;
  struct fat_volume *vol = kzalloc(sizeof(*vol));
  if (!vol)
    return 0;
  vol->source = *source;
  uint8_t boot[SECTOR];
  struct fat_geometry geo;
  if (!read_run(vol, 0, boot, 1) || !bpb_parse(boot, &geo)) {
    kfree(vol);
    return 0;
  }
  if (source->sectors && geo.total_sectors > source->sectors)
    geo.total_sectors = source->sectors;
  vol->sectors_per_cluster = geo.sectors_per_cluster;
  vol->fat_lba = geo.fat_lba;
  vol->data_lba = geo.data_lba;
  vol->root_cluster = geo.root_cluster;
  vol->cluster_count = geo.cluster_count;
  vol->fat_count = geo.fat_count;
  vol->fat_size = geo.fat_size;
  vol->total_sectors = geo.total_sectors;
  vol->fsinfo_lba = geo.fsinfo_lba;
  vol->alloc_hint = 2;
  vol->ready = true;
  return vol;
}

void fat32_unmount(void *context) {
  struct fat_volume *vol = context;
  if (vol->open_count)
    klogf(KLOG_WARN, "fat32: %s unmounted with %u open files",
          vol->source.device, vol->open_count);
  (void)fs_source_flush(&vol->source);
  vol->ready = false;
  kfree(vol->handles);
  kfree(vol);
}

bool fat32_sync(void *context) {
  struct fat_volume *vol = context;
  MUTEX_SCOPE(&vol->lock);
  return fs_source_flush(&vol->source);
}

bool fat32_busy(void *context) {
  struct fat_volume *vol = context;
  return vol->open_count != 0;
}
