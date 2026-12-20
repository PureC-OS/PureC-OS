#include "kmod_so.h"
#include "../../fs/initramfs/initramfs.h"
#include "../../lib/string.h"
#include "../../mm/kmalloc.h"
#include "../diagnostics/klog.h"

#define KMOD_LIST_PATH "/etc/initramfs.modules"
#define KMOD_MODULE_ROOT "/lib/modules/"

extern const char kernel_version[];

static bool kmod_load_named(const char *name, uint32_t length)
{
  char *modname = kmalloc(length + 1);
  if (!modname)
    return false;
  memcpy(modname, name, length);
  modname[length] = 0;
  if (kmod_is_loaded(modname))
  {
    kfree(modname);
    return true;
  }
  uint32_t version_length = (uint32_t)strlen(kernel_version);
  char *path = kmalloc(sizeof(KMOD_MODULE_ROOT) + version_length + length + 5);
  bool loaded = false;
  if (path)
  {
    uint32_t at = sizeof(KMOD_MODULE_ROOT) - 1;
    memcpy(path, KMOD_MODULE_ROOT, at);
    memcpy(path + at, kernel_version, version_length);
    at += version_length;
    path[at++] = '/';
    memcpy(path + at, modname, length);
    at += length;
    memcpy(path + at, ".so", 4);
    const void *image = 0;
    uint32_t size = 0;
    if (initramfs_find(path, &image, &size))
      loaded = kmod_load_so(modname, image, size) != 0;
    else
      klogf(KLOG_WARN, "kmod: %s not found in initramfs", path);
    kfree(path);
  }
  if (!loaded)
    klogf(KLOG_WARN, "kmod: initramfs module '%s' failed to load", modname);
  kfree(modname);
  return loaded;
}

uint32_t kmod_load_initramfs_modules(void)
{
  const void *list = 0;
  uint32_t size = 0;
  if (!kmod_syms_ready())
  {
    klog(KLOG_WARN, "kmod: symbol table not ready, initramfs modules skipped");
    return 0;
  }
  if (!initramfs_find(KMOD_LIST_PATH, &list, &size))
  {
    klog(KLOG_WARN, "kmod: " KMOD_LIST_PATH " missing in initramfs");
    return 0;
  }
  const char *text = (const char *)list;
  uint32_t loaded = 0;
  uint32_t pos = 0;
  while (pos < size)
  {
    uint32_t start = pos;
    while (pos < size && text[pos] != '\n')
      pos++;
    uint32_t end = pos;
    if (pos < size)
      pos++;
    while (start < end && (text[start] == ' ' || text[start] == '\t'))
      start++;
    while (end > start && (text[end - 1] == ' ' || text[end - 1] == '\t' ||
                           text[end - 1] == '\r'))
      end--;
    if (start == end || text[start] == '#')
      continue;
    if (kmod_load_named(text + start, end - start))
      loaded++;
  }
  klogf(KLOG_INFO, "kmod: %u initramfs module(s) loaded", loaded);
  return loaded;
}
