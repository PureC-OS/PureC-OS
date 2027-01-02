#include "fs_registry.h"
#include <uapi/fs/fs_types.h>
#include <uapi/drivers/storage_types.h>
#include "../../kernel/devices/device_manager.h"
#include <kernel/klog.h>
#include "../../io/storage/block_device.h"
#include "../../kernel/sync/mutex.h"
#include "../../lib/format.h"
#include "../../lib/string.h"
#include "rootfs.h"
#include <mm/swap.h>
#include <mm/kmalloc.h>

#define FS_MODULE_PATH_PREFIX "/lib/modules/"
#define FS_MODULE_PATH_SUFFIX ".elf"
#define FS_UUID_TEXT 36

static struct fs_driver *drivers;
static struct fs_instance *instances;
static mutex_t instances_lock;

static bool driver_in_use(const struct fs_driver *driver) {
  MUTEX_SCOPE(&instances_lock);
  for (const struct fs_instance *i = instances; i; i = i->next)
    if (i->driver == driver)
      return true;
  return false;
}

bool register_filesystem(struct fs_driver *driver) {
  if (!driver || !driver->name || !driver->ops)
    return false;
  for (struct fs_driver *d = drivers; d; d = d->next)
    if (d == driver || strcmp(d->name, driver->name) == 0)
      return false;
  struct fs_driver **tail = &drivers;
  while (*tail)
    tail = &(*tail)->next;
  driver->next = 0;
  *tail = driver;
  klogf(KLOG_OK, "fs: registered %s", driver->name);
  return true;
}

bool unregister_filesystem(struct fs_driver *driver) {
  for (struct fs_driver **link = &drivers; *link; link = &(*link)->next) {
    if (*link != driver)
      continue;
    if (driver_in_use(driver))
      return false;
    *link = driver->next;
    driver->next = 0;
    klogf(KLOG_INFO, "fs: unregistered %s", driver->name);
    return true;
  }
  return false;
}

struct fs_driver *fs_driver_find(const char *name) {
  if (!name)
    return 0;
  for (struct fs_driver *d = drivers; d; d = d->next)
    if (strcmp(d->name, name) == 0 || (d->alias && strcmp(d->alias, name) == 0))
      return d;
  return 0;
}

struct fs_driver *fs_driver_request(const char *name) {
  struct fs_driver *driver = fs_driver_find(name);
  if (driver || !name || !name[0])
    return driver;
  uint32_t length = (uint32_t)strlen(name);
  char path[96];
  if (length + sizeof(FS_MODULE_PATH_PREFIX) + sizeof(FS_MODULE_PATH_SUFFIX) >
      sizeof(path))
    return 0;
  memcpy(path, FS_MODULE_PATH_PREFIX, sizeof(FS_MODULE_PATH_PREFIX) - 1);
  memcpy(path + sizeof(FS_MODULE_PATH_PREFIX) - 1, name, length);
  memcpy(path + sizeof(FS_MODULE_PATH_PREFIX) - 1 + length,
         FS_MODULE_PATH_SUFFIX, sizeof(FS_MODULE_PATH_SUFFIX));
  (void)devman_load_module(name, path);
  return fs_driver_find(name);
}

struct fs_driver *fs_driver_first(void) { return drivers; }

static bool source_bind(struct fs_source *source) {
  int32_t index = block_device_find(source->device);
  if (index < 0)
    return false;
  source->index = (uint32_t)index;
  return true;
}

static bool source_io(struct fs_source *source, bool write, uint32_t sector,
                      void *buffer, uint32_t count) {
  if (!count)
    return true;
  if (source->sectors && (uint64_t)sector + count > source->sectors)
    return false;
  if ((uint64_t)source->lba + sector + count > UINT32_MAX)
    return false;
  uint32_t lba = source->lba + sector;
  if (block_device_raw_run(source->index, write, lba, buffer, count))
    return true;
  uint32_t previous = source->index;
  if (!source_bind(source) || source->index == previous)
    return false;
  return block_device_raw_run(source->index, write, lba, buffer, count);
}

bool fs_source_read(struct fs_source *source, uint32_t sector, void *buffer,
                    uint32_t count) {
  return source_io(source, false, sector, buffer, count);
}

bool fs_source_write(struct fs_source *source, uint32_t sector,
                     const void *buffer, uint32_t count) {
  return source_io(source, true, sector, (void *)buffer, count);
}

bool fs_source_flush(struct fs_source *source) {
  if (block_device_raw_flush(source->index))
    return true;
  uint32_t previous = source->index;
  if (!source_bind(source) || source->index == previous)
    return false;
  return block_device_raw_flush(source->index);
}

static void source_set_device(struct fs_source *source, const char *name,
                              uint32_t index) {
  memset(source, 0, sizeof(*source));
  strncpy(source->device, name, sizeof(source->device) - 1);
  source->index = index;
}

static int32_t find_disk(const char *name) {
  int32_t index = block_device_find(name);
  if (index >= 0 || strncmp(name, "/dev/", 5) == 0)
    return index;
  char full[STORAGE_DEVICE_NAME_CAPACITY + 8];
  uint32_t length = (uint32_t)strlen(name);
  if (length + 6 > sizeof(full))
    return -1;
  memcpy(full, "/dev/", 5);
  memcpy(full + 5, name, length + 1);
  return block_device_find(full);
}

static bool source_whole_disk(const char *name, struct fs_source *out) {
  int32_t index = find_disk(name);
  struct storage_device_info info;
  if (index < 0 || !block_device_get_info((uint32_t)index, &info))
    return false;
  source_set_device(out, info.name, (uint32_t)index);
  out->lba = 0;
  out->sectors =
      info.sector_count > UINT32_MAX ? UINT32_MAX : (uint32_t)info.sector_count;
  return true;
}

struct number_lookup {
  uint32_t number;
  struct fs_source *out;
  bool found;
};

static bool number_visit(const struct block_partition *part, void *arg) {
  struct number_lookup *lookup = arg;
  if (part->number != lookup->number)
    return false;
  lookup->out->lba = part->lba;
  lookup->out->sectors = part->sectors;
  lookup->found = true;
  return true;
}

static bool source_partition(const char *disk, uint32_t number,
                             struct fs_source *out) {
  if (!number || !source_whole_disk(disk, out))
    return false;
  struct number_lookup lookup = {number, out, false};
  (void)block_partition_scan(out->index, number_visit, &lookup);
  return lookup.found;
}

int32_t fs_source_resolve(const char *name, struct fs_source *out,
                          bool *whole_device) {
  if (!name || !name[0] || !out)
    return FS_ERROR_INVALID;
  if (source_whole_disk(name, out)) {
    if (whole_device)
      *whole_device = true;
    return 0;
  }
  uint32_t length = (uint32_t)strlen(name);
  uint32_t digits = 0;
  while (digits < length && name[length - 1 - digits] >= '0' &&
         name[length - 1 - digits] <= '9')
    digits++;
  if (!digits || digits >= length || digits > 3)
    return FS_ERROR_NOT_FOUND;
  uint32_t number = 0;
  for (uint32_t i = length - digits; i < length; i++)
    number = number * 10 + (uint32_t)(name[i] - '0');
  char disk[STORAGE_DEVICE_NAME_CAPACITY + 8];
  uint32_t base = length - digits;
  if (base >= sizeof(disk))
    return FS_ERROR_NOT_FOUND;
  memcpy(disk, name, base);
  disk[base] = '\0';
  if (source_partition(disk, number, out)) {
    if (whole_device)
      *whole_device = false;
    return 0;
  }
  if (base > 1 && disk[base - 1] == 'p') {
    disk[base - 1] = '\0';
    if (source_partition(disk, number, out)) {
      if (whole_device)
        *whole_device = false;
      return 0;
    }
  }
  return FS_ERROR_NOT_FOUND;
}

static bool same_source(const struct fs_source *a, const struct fs_source *b) {
  return a->lba == b->lba && strcmp(a->device, b->device) == 0;
}

struct fs_instance *fs_instance_get(struct fs_driver *driver,
                                    const struct fs_source *source,
                                    uint32_t flags) {
  if (!driver || !driver->mount || !source)
    return 0;
  MUTEX_SCOPE(&instances_lock);
  for (struct fs_instance *i = instances; i; i = i->next)
    if (i->driver == driver && same_source(&i->source, source)) {
      i->refcount++;
      return i;
    }
  struct fs_instance *instance = kzalloc(sizeof(*instance));
  if (!instance)
    return 0;
  instance->source = *source;
  if (!source_bind(&instance->source))
    instance->source.index = source->index;
  instance->context = driver->mount(&instance->source, flags);
  if (!instance->context) {
    kfree(instance);
    return 0;
  }
  instance->driver = driver;
  instance->refcount = 1;
  instance->flags = flags;
  struct fs_instance **tail = &instances;
  while (*tail)
    tail = &(*tail)->next;
  *tail = instance;
  klogf(KLOG_OK, "fs: %s mounted from %s lba %u", driver->name, source->device,
        source->lba);
  return instance;
}

struct fs_instance *fs_instance_ref(struct fs_instance *instance) {
  if (!instance)
    return 0;
  MUTEX_SCOPE(&instances_lock);
  instance->refcount++;
  return instance;
}

void fs_instance_put(struct fs_instance *instance) {
  if (!instance)
    return;
  MUTEX_SCOPE(&instances_lock);
  if (--instance->refcount)
    return;
  for (struct fs_instance **link = &instances; *link; link = &(*link)->next)
    if (*link == instance) {
      *link = instance->next;
      break;
    }
  if (instance->driver->unmount)
    instance->driver->unmount(instance->context);
  klogf(KLOG_INFO, "fs: %s released from %s lba %u", instance->driver->name,
        instance->source.device, instance->source.lba);
  kfree(instance);
}

bool fs_instance_sync(struct fs_instance *instance) {
  if (!instance || !instance->driver->sync)
    return true;
  return instance->driver->sync(instance->context);
}

bool fs_instance_busy(struct fs_instance *instance) {
  if (!instance || !instance->driver->busy)
    return false;
  return instance->driver->busy(instance->context);
}

bool fs_instance_overlaps(const char *device, uint32_t lba, uint32_t sectors) {
  MUTEX_SCOPE(&instances_lock);
  uint64_t end = (uint64_t)lba + sectors;
  for (const struct fs_instance *i = instances; i; i = i->next) {
    if (strcmp(i->source.device, device) != 0)
      continue;
    uint64_t start = i->source.lba;
    uint64_t stop = start + (i->source.sectors ? i->source.sectors : 1);
    if (start < end && lba < stop)
      return true;
  }
  return false;
}

void fs_instance_foreach(void (*visit)(const struct fs_instance *instance,
                                       void *arg),
                         void *arg) {
  MUTEX_SCOPE(&instances_lock);
  for (const struct fs_instance *i = instances; i; i = i->next)
    visit(i, arg);
}

bool fs_instances_sync(void) {
  MUTEX_SCOPE(&instances_lock);
  bool ok = true;
  for (struct fs_instance *i = instances; i; i = i->next)
    if (i->driver->sync && !i->driver->sync(i->context))
      ok = false;
  return ok;
}

void fs_instances_tick(void) {
  MUTEX_SCOPE(&instances_lock);
  for (struct fs_instance *i = instances; i; i = i->next)
    if (i->driver->tick)
      i->driver->tick(i->context);
  for (struct fs_driver *d = drivers; d; d = d->next)
    if (d->tick_global)
      d->tick_global();
}

static void ksnprintf_device(char *out, uint32_t cap, const char *device, uint32_t number) {
  kformat(out, cap, "%s partition %u", device, number);
}

struct discover {
  struct fs_driver *driver;
  struct fs_source base;
  const uint8_t *uuid;
  struct fs_instance *result;
  bool uuid_matched;
  char matched_device[32];
};

static struct fs_instance *discover_candidate(struct discover *d,
                                              const struct block_partition *p) {
  struct fs_source candidate = d->base;
  candidate.lba = p->lba;
  candidate.sectors = p->sectors;
  uint8_t found[16];
  memset(found, 0, sizeof(found));
  for (struct fs_driver *driver = d->driver ? d->driver : drivers; driver;
       driver = d->driver ? 0 : driver->next) {
    if (!driver->probe || !driver->probe(&candidate, found))
      continue;
    if (d->uuid && memcmp(found, d->uuid, 16) != 0)
      continue;
    if (d->uuid && !d->uuid_matched) {
      d->uuid_matched = true;
      ksnprintf_device(d->matched_device, sizeof(d->matched_device), candidate.device, p->number);
    }
    struct fs_instance *instance = fs_instance_get(driver, &candidate, 0);
    if (instance && d->uuid)
      klogf(KLOG_OK, "%s: root UUID found on %s partition %u", driver->name,
            candidate.device, p->number);
    return instance;
  }
  return 0;
}

static bool discover_visit(const struct block_partition *part, void *arg) {
  struct discover *d = arg;
  d->result = discover_candidate(d, part);
  return d->result != 0;
}

struct fs_instance *fs_instance_get_device(struct fs_driver *driver,
                                           const char *name, uint32_t flags) {
  (void)flags;
  if (!driver || !driver->probe)
    return 0;
  struct fs_source source;
  bool whole = false;
  if (fs_source_resolve(name, &source, &whole) < 0)
    return 0;
  struct discover d = {driver, source, 0, 0};
  if (!whole) {
    struct block_partition part = {0, source.lba, source.sectors, false, {0}};
    return discover_candidate(&d, &part);
  }
  (void)block_partition_scan(source.index, discover_visit, &d);
  return d.result;
}

static int hex_value(char c) {
  if (c >= '0' && c <= '9')
    return c - '0';
  if (c >= 'a' && c <= 'f')
    return c - 'a' + 10;
  if (c >= 'A' && c <= 'F')
    return c - 'A' + 10;
  return -1;
}

static bool parse_uuid(const char *text, uint8_t out[16]) {
  uint32_t n = 0;
  for (uint32_t i = 0; i < FS_UUID_TEXT; i++) {
    char c = text[i];
    if (i == 8 || i == 13 || i == 18 || i == 23) {
      if (c != '-')
        return false;
      continue;
    }
    int hi = hex_value(c);
    int lo = hex_value(text[i + 1]);
    if (hi < 0 || lo < 0)
      return false;
    out[n++] = (uint8_t)((hi << 4) | lo);
    i++;
  }
  char end = text[FS_UUID_TEXT];
  return n == 16 && (end == '\0' || end == ' ' || end == '\t');
}

static bool any_probe_driver(void) {
  for (struct fs_driver *d = drivers; d; d = d->next)
    if (d->probe)
      return true;
  return false;
}

static const uint8_t esp_type_guid[16] = {0x28, 0x73, 0x2A, 0xC1, 0x1F, 0xF8,
                                          0xD2, 0x11, 0xBA, 0x4B, 0x00, 0xA0,
                                          0xC9, 0x3E, 0xC9, 0x3B};

struct esp_search {
  struct fs_driver *driver;
  struct fs_source base;
  struct fs_instance *result;
};

static bool esp_visit(const struct block_partition *part, void *arg) {
  struct esp_search *search = arg;
  if (!part->gpt || memcmp(part->type, esp_type_guid, 16) != 0)
    return false;
  struct fs_source candidate = search->base;
  candidate.lba = part->lba;
  candidate.sectors = part->sectors;
  search->result = fs_instance_get(search->driver, &candidate, 0);
  return search->result != 0;
}

struct fs_instance *fs_instance_get_esp(struct fs_driver *driver,
                                        int32_t device) {
  if (!driver || !driver->mount)
    return 0;
  if (!block_device_init())
    return 0;
  uint32_t first = device < 0 ? 0 : (uint32_t)device;
  uint32_t last = device < 0 ? block_device_count() : first + 1;
  for (uint32_t index = first; index < last; index++) {
    struct storage_device_info info;
    if (!block_device_get_info(index, &info))
      continue;
    struct esp_search search;
    memset(&search, 0, sizeof(search));
    search.driver = driver;
    source_set_device(&search.base, info.name, index);
    (void)block_partition_scan(index, esp_visit, &search);
    if (search.result)
      return search.result;
  }
  return 0;
}

struct fs_instance *fs_instance_probe_root(void) {
  uint8_t uuid[16];
  const char *text = rootfs_uuid_text();
  if (!text[0]) {
    rootfs_set_status(ROOTFS_LIVE, "no root=UUID= on the kernel command line");
    return 0;
  }
  if (!parse_uuid(text, uuid)) {
    rootfs_set_status(ROOTFS_BAD_PARAM, "root=UUID= is not a valid UUID");
    return 0;
  }
  if (!block_device_init() || !block_device_count()) {
    rootfs_set_status(ROOTFS_NO_DISKS, "no block devices were detected");
    return 0;
  }
  if (!any_probe_driver()) {
    rootfs_set_status(ROOTFS_NO_FS_DRIVER, "no filesystem module is loaded (ext2.so missing from the initramfs?)");
    return 0;
  }
  bool matched = false;
  char matched_device[32] = "";
  uint32_t count = block_device_count();
  for (uint32_t index = 0; index < count; index++) {
    struct storage_device_info info;
    if (!block_device_get_info(index, &info))
      continue;
    struct discover d;
    memset(&d, 0, sizeof(d));
    source_set_device(&d.base, info.name, index);
    d.uuid = uuid;
    (void)block_partition_scan(index, discover_visit, &d);
    if (d.result)
      return d.result;
    if (d.uuid_matched && !matched) {
      matched = true;
      memcpy(matched_device, d.matched_device, sizeof(matched_device));
    }
  }
  if (matched) {
    char detail[96];
    kformat(detail, sizeof(detail), "found on %s, but the filesystem could not be mounted", matched_device);
    rootfs_set_status(ROOTFS_MOUNT_FAILED, detail);
  } else {
    char detail[64];
    kformat(detail, sizeof(detail), "searched %u disk(s)", count);
    rootfs_set_status(ROOTFS_UUID_NOT_FOUND, detail);
  }
  return 0;
}

int32_t fs_driver_format_source(struct fs_driver *driver,
                                const struct fs_source *source) {
  if (!driver || !driver->format || !source)
    return FS_ERROR_UNSUPPORTED;
  if (fs_instance_overlaps(source->device, source->lba, source->sectors) ||
      swap_overlaps(source->index, source->lba, source->sectors))
    return -12;
  return driver->format(source);
}

static int32_t check_target(const char *device, const char *serial,
                            const char *erase, struct fs_source *out) {
  if (!device || !serial || !erase)
    return -3;
  int32_t index = find_disk(device);
  if (index < 0)
    return -2;
  struct storage_device_info info;
  if (!block_device_get_info((uint32_t)index, &info))
    return -3;
  if (!info.operational || !info.writable)
    return -10;
  if (!info.serial[0] || strcmp(info.serial, serial) != 0 ||
      strcmp(erase, "ERASE") != 0)
    return -11;
  if (info.sector_size != BLOCK_SECTOR_SIZE)
    return -8;
  if (!source_whole_disk(device, out))
    return -3;
  return 0;
}

int32_t fs_driver_format_device(struct fs_driver *driver, const char *device,
                                const char *serial, const char *erase) {
  struct fs_source source;
  int32_t status = check_target(device, serial, erase, &source);
  if (status < 0)
    return status;
  if (source.sectors / (1024 / BLOCK_SECTOR_SIZE) < 1024)
    return -13;
  return fs_driver_format_source(driver, &source);
}

struct format_lookup {
  uint32_t number;
  bool seen_gpt;
  bool found;
  uint32_t lba;
  uint32_t sectors;
};

static bool format_visit(const struct block_partition *part, void *arg) {
  struct format_lookup *lookup = arg;
  if (part->gpt)
    lookup->seen_gpt = true;
  if (!part->gpt || part->number != lookup->number)
    return false;
  lookup->found = true;
  lookup->lba = part->lba;
  lookup->sectors = part->sectors;
  return true;
}

int32_t fs_driver_format_partition(struct fs_driver *driver, const char *disk,
                                   uint32_t number, const char *serial,
                                   const char *erase) {
  struct fs_source source;
  int32_t status = check_target(disk, serial, erase, &source);
  if (status < 0)
    return status;
  struct format_lookup lookup = {number, false, false, 0, 0};
  (void)block_partition_scan(source.index, format_visit, &lookup);
  if (!lookup.seen_gpt)
    return -14;
  if (!number || !lookup.found)
    return -15;
  source.lba = lookup.lba;
  source.sectors = lookup.sectors;
  return fs_driver_format_source(driver, &source);
}
