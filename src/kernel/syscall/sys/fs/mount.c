#include <fs/vfs/vfs.h>
#include <kernel/syscall/syscall.h>
#include <uapi/kernel/errno.h>
#include <fs/vfs/vfs_path.h>
#include <fs/vfs/rootfs.h>
#include <lib/string.h>
#include <kernel/process/process.h>
#include "../common.h"

static bool mount_admin(void)
{
  return process_current_uid() == 0;
}

static int32_t user_path(uint64_t pointer, char *out, uint32_t capacity)
{
  if (!readable_string((const char *)(uintptr_t)pointer))
    return -KERR_FAULT;
  int32_t status = process_resolve_path((const char *)(uintptr_t)pointer, out,
                                        capacity);
  return status < 0 ? -KERR_NAMETOOLONG : 0;
}

long sys_mount(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4,
         uint64_t a5, uint64_t a6)
{
  (void)a6;
  if (!mount_admin())
    return -KERR_PERM;
  char target[VFS_PATH_MAX];
  int32_t status = user_path(a2, target, sizeof(target));
  if (status < 0)
    return status;
  char source[VFS_PATH_MAX];
  const char *source_name = 0;
  if (a1)
  {
    if (!readable_string((const char *)(uintptr_t)a1))
      return -KERR_FAULT;
    uint32_t flags = (uint32_t)a4;
    if (flags & 4096U)
    {
      status = user_path(a1, source, sizeof(source));
      if (status < 0)
        return status;
      source_name = source;
    }
    else
      source_name = (const char *)(uintptr_t)a1;
  }
  const char *fstype = 0;
  if (a3)
  {
    if (!readable_string((const char *)(uintptr_t)a3))
      return -KERR_FAULT;
    fstype = (const char *)(uintptr_t)a3;
  }
  const char *data = 0;
  if (a5)
  {
    if (!readable_string((const char *)(uintptr_t)a5))
      return -KERR_FAULT;
    data = (const char *)(uintptr_t)a5;
  }
  if (!filesystem_syscall_acquire())
    return -KERR_AGAIN;
  long result = vfs_mount_syscall(source_name, target, fstype, (uint32_t)a4,
                                  data);
  filesystem_syscall_unlock();
  return result;
}

long sys_umount2(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4,
         uint64_t a5, uint64_t a6)
{
  (void)a3;
  (void)a4;
  (void)a5;
  (void)a6;
  if (!mount_admin())
    return -KERR_PERM;
  char target[VFS_PATH_MAX];
  int32_t status = user_path(a1, target, sizeof(target));
  if (status < 0)
    return status;
  if (!filesystem_syscall_acquire())
    return -KERR_AGAIN;
  long result = vfs_umount_syscall(target, (uint32_t)a2);
  filesystem_syscall_unlock();
  return result;
}

long sys_root_retry(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4,
         uint64_t a5, uint64_t a6)
{
  (void)a4;
  (void)a5;
  (void)a6;
  if (!mount_admin())
    return -KERR_PERM;
  if (a2 && !writable((void *)(uintptr_t)a2, a3))
    return -KERR_FAULT;
  if (a1)
  {
    if (!readable_string((const char *)(uintptr_t)a1))
      return -KERR_FAULT;
    if (vfs_is_root_mounted())
      return -KERR_BUSY;
    if (!rootfs_set_uuid_override((const char *)(uintptr_t)a1))
      return -KERR_INVAL;
  }
  if (!filesystem_syscall_acquire())
    return -KERR_BUSY;
  bool switched = syscall_root_retry();
  filesystem_syscall_unlock();
  if (a2 && a3)
  {
    char text[256];
    uint32_t n = rootfs_describe(text, sizeof(text));
    if (n >= a3)
      n = (uint32_t)a3 - 1;
    memcpy((void *)(uintptr_t)a2, text, n);
    ((char *)(uintptr_t)a2)[n] = '\0';
  }
  return switched ? 0 : -KERR_NODEV;
}
