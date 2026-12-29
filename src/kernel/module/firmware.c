#include "firmware.h"
#include <uapi/fs/stat.h>
#include <arch/x86_64/boot/install_source.h>
#include "../../fs/initramfs/initramfs.h"
#include "../../fs/vfs/vfs.h"
#include "../../lib/string.h"
#include "../../mm/kmalloc.h"
#include "../diagnostics/klog.h"

#define FIRMWARE_DIR "/lib/firmware/"
#define FIRMWARE_CHUNK 65536U

static bool firmware_from_vfs(const char *path, void **data, uint64_t *size) {
  struct file_stat_info st = {0};
  if (vfs_stat(path, &st) < 0 || st.is_directory || !st.size)
    return false;
  int32_t fd = vfs_open(path);
  if (fd < 0)
    return false;
  uint8_t *buffer = kmalloc(st.size);
  if (!buffer) {
    vfs_close(fd);
    return false;
  }
  uint64_t done = 0;
  while (done < st.size) {
    uint64_t left = st.size - done;
    uint32_t want = left > FIRMWARE_CHUNK ? FIRMWARE_CHUNK : (uint32_t)left;
    int32_t got = vfs_read(fd, buffer + done, want);
    if (got <= 0)
      break;
    done += (uint64_t)got;
  }
  vfs_close(fd);
  if (done != st.size) {
    kfree(buffer);
    return false;
  }
  *data = buffer;
  *size = done;
  return true;
}

bool firmware_load(const char *name, void **data, uint64_t *size) {
  if (!name || !data || !size)
    return false;
  while (*name == '/')
    name++;
  size_t length = strlen(name);
  size_t prefix = sizeof(FIRMWARE_DIR) - 1;
  char *path = kmalloc(prefix + length + 1);
  if (!path)
    return false;
  memcpy(path, FIRMWARE_DIR, prefix);
  memcpy(path + prefix, name, length + 1);
  bool ok = firmware_from_vfs(path, data, size);
  if (ok) {
    klogf(KLOG_INFO, "firmware: %s from vfs (%llu bytes)", path,
          (unsigned long long)*size);
  } else if (initramfs_is_mounted()) {
    const void *image = 0;
    uint64_t image_size = 0;
    if (boot_get_module(path, &image, &image_size) && image && image_size) {
      void *copy = kmemdup(image, image_size);
      if (copy) {
        *data = copy;
        *size = image_size;
        ok = true;
        klogf(KLOG_INFO, "firmware: %s from boot module (%llu bytes)", path,
              (unsigned long long)image_size);
      }
    }
  }
  if (!ok)
    klogf(KLOG_WARN, "firmware: %s not found", path);
  kfree(path);
  return ok;
}

void firmware_free(void *data) { kfree(data); }
