#include "rootfs.h"
#include <arch/x86_64/boot/boot_options.h>
#include <kernel/diagnostics/klog.h>
#include <lib/format.h>
#include <lib/string.h>

#define ROOTFS_UUID_TEXT 36

static enum rootfs_status status;
static char detail_text[160];
static char uuid_text[ROOTFS_UUID_TEXT + 1];
static bool uuid_overridden;

static const char *const names[] = {
    [ROOTFS_PENDING] = "pending",
    [ROOTFS_LIVE] = "live",
    [ROOTFS_MOUNTED] = "mounted",
    [ROOTFS_BAD_PARAM] = "bad-root-parameter",
    [ROOTFS_NO_DISKS] = "no-disks",
    [ROOTFS_NO_FS_DRIVER] = "no-filesystem-driver",
    [ROOTFS_UUID_NOT_FOUND] = "uuid-not-found",
    [ROOTFS_MOUNT_FAILED] = "mount-failed",
    [ROOTFS_NO_INIT] = "no-init",
};

const char *rootfs_status_name(enum rootfs_status s)
{
  return (uint32_t)s < sizeof(names) / sizeof(names[0]) && names[s] ? names[s] : "unknown";
}

static void load_uuid_from_cmdline(void)
{
  static const char key[] = "root=UUID=";
  const char *cmd = boot_cmdline();
  uuid_text[0] = '\0';
  if (!cmd)
    return;
  for (const char *p = cmd; *p; p++)
  {
    if ((p != cmd && p[-1] != ' ' && p[-1] != '\t') || strncmp(p, key, sizeof(key) - 1) != 0)
      continue;
    p += sizeof(key) - 1;
    uint32_t n = 0;
    while (p[n] && p[n] != ' ' && p[n] != '\t' && n < ROOTFS_UUID_TEXT)
    {
      uuid_text[n] = p[n];
      n++;
    }
    uuid_text[n] = '\0';
    return;
  }
}

const char *rootfs_uuid_text(void)
{
  if (!uuid_overridden)
    load_uuid_from_cmdline();
  return uuid_text;
}

bool rootfs_set_uuid_override(const char *text)
{
  uint32_t n = 0;
  while (text[n] && n < ROOTFS_UUID_TEXT)
  {
    uuid_text[n] = text[n];
    n++;
  }
  if (text[n])
    return false;
  uuid_text[n] = '\0';
  uuid_overridden = true;
  return true;
}

void rootfs_set_status(enum rootfs_status s, const char *detail)
{
  status = s;
  strncpy(detail_text, detail ? detail : "", sizeof(detail_text) - 1);
  detail_text[sizeof(detail_text) - 1] = '\0';
  if (s == ROOTFS_MOUNTED || s == ROOTFS_LIVE)
    return;
  klogf(KLOG_ERROR, "rootfs: failed to mount UUID=%s: %s%s%s", rootfs_uuid_text(),
        rootfs_status_name(s), detail_text[0] ? ": " : "", detail_text);
}

enum rootfs_status rootfs_status(void)
{
  return status;
}

bool rootfs_failed(void)
{
  return status >= ROOTFS_BAD_PARAM;
}

uint32_t rootfs_describe(char *out, uint32_t capacity)
{
  int32_t n = kformat(out, capacity, "status=%s\nuuid=%s\ndetail=%s\n", rootfs_status_name(status),
                      rootfs_uuid_text(), detail_text);
  return n > 0 ? (uint32_t)n : 0;
}
