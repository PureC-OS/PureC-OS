#include "fs_registry.h"
#include "../boot/boot_options.h"
#include "../kernel/devices/device_manager.h"
#include "../kernel/diagnostics/klog.h"
#include "../lib/string.h"

#define FS_MODULE_PATH_PREFIX "/lib/modules/"
#define FS_MODULE_PATH_SUFFIX ".elf"
#define FS_UUID_TEXT 36

static struct fs_driver *drivers;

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
    if (driver->is_mounted && driver->is_mounted())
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

struct fs_driver *fs_driver_root(void) {
  for (struct fs_driver *d = drivers; d; d = d->next)
    if (d->probe_root && d->is_mounted && d->is_mounted())
      return d;
  return 0;
}

struct fs_driver *fs_driver_with_format(void) {
  for (struct fs_driver *d = drivers; d; d = d->next)
    if (d->format_at && d->mount_at)
      return d;
  return 0;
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

static bool cmdline_root_uuid(uint8_t out[16]) {
  const char *cmd = boot_cmdline();
  static const char key[] = "root=UUID=";
  if (!cmd)
    return false;
  for (const char *p = cmd; *p; p++)
    if ((p == cmd || p[-1] == ' ' || p[-1] == '\t') &&
        strncmp(p, key, sizeof(key) - 1) == 0)
      return parse_uuid(p + sizeof(key) - 1, out);
  return false;
}

struct fs_driver *fs_driver_probe_root(void) {
  struct fs_driver *mounted = fs_driver_root();
  if (mounted)
    return mounted;
  uint8_t uuid[16];
  if (!cmdline_root_uuid(uuid))
    return 0;
  for (struct fs_driver *d = drivers; d; d = d->next)
    if (d->probe_root && d->probe_root(uuid))
      return d;
  klog(KLOG_WARN, "fs: root=UUID not found, staying on initramfs");
  return 0;
}

bool fs_driver_mount_boot(void) {
  (void)fs_driver_request("fat32");
  bool any = false;
  for (struct fs_driver *d = drivers; d; d = d->next)
    if (d->mount_boot)
      any = d->mount_boot() || any;
  return any;
}

bool fs_driver_mount_boot_device(uint32_t device) {
  (void)fs_driver_request("fat32");
  for (struct fs_driver *d = drivers; d; d = d->next)
    if (d->mount_boot_device && d->mount_boot_device(device))
      return true;
  return false;
}

bool fs_driver_checkpoint(void) {
  bool ok = true;
  for (struct fs_driver *d = drivers; d; d = d->next)
    if (d->checkpoint && !d->checkpoint())
      ok = false;
  return ok;
}

void fs_driver_tick(void) {
  for (struct fs_driver *d = drivers; d; d = d->next)
    if (d->tick)
      d->tick();
}
