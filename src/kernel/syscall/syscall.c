#include <arch/arch.h>
#include <kernel/syscall/syscall.h>
#include <uapi/fs/ext2.h>
#include <drivers/audio/audio.h>
#include <io/storage/block_device.h>
#include <io/storage/storage_probe.h>
#include <fs/initramfs/initramfs.h>
#include <fs/vfs/vfs.h>
#include <fs/vfs/fs_registry.h>
#include <fs/vfs/rootfs.h>
#include <kernel/trace/trace.h>
#include <lib/format.h>
#include <lib/string.h>
#include <kernel/time/wallclock.h>
#include <kernel/diagnostics/boot_diag.h>
#include <kernel/diagnostics/klog.h>
#include <kernel/ns/uts.h>
#include <kernel/process/process.h>
#include "sys/common.h"

int64_t syscall_kernel_invoke(uint64_t n, uint64_t a1, uint64_t a2,
                              uint64_t a3, uint64_t a4, uint64_t a5)
{
  struct syscall_regs r;
  memset(&r, 0, sizeof(r));
  r.rax = n;
  r.rdi = a1;
  r.rsi = a2;
  r.rdx = a3;
  r.r10 = a4;
  r.r8 = a5;
  r.vector = 0x80;
  r.cs = ARCH_KERNEL_CS;
  r.ss = ARCH_KERNEL_DS;
  uint64_t flags = arch_irq_save();
  int64_t ret = syscall_handler(&r);
  arch_irq_restore(flags);
  return ret;
}

int64_t syscall_handler(struct syscall_regs *r)
{
  struct process *p = process_current();
  if (!p || !p->trace_slot)
    return do_syscall_64(r);
  uint64_t nr = r->rax;
  uint64_t args[6] = {r->rdi, r->rsi, r->rdx, r->r10, r->r8, r->r9};
  uint64_t start = trace_syscall_enter(p, nr, args);
  int64_t ret = do_syscall_64(r);
  trace_syscall_exit(process_current(), nr, args, ret, start);
  return ret;
}

static bool disk_root_has_init(void)
{
  struct ext2_stat_info info;
  return vfs_ext2_stat("/sbin/init", &info) >= 0 ||
         vfs_ext2_stat("/bin/init", &info) >= 0;
}

static bool root_switch_from_initramfs(void)
{
  if (!initramfs_is_mounted())
    return true;
  if (!disk_root_has_init())
  {
    char detail[96];
    kformat(detail, sizeof(detail), "%s has no /sbin/init or /bin/init", vfs_root_device_name());
    rootfs_set_status(ROOTFS_NO_INIT, detail);
    return false;
  }
  rootfs_set_status(ROOTFS_MOUNTED, 0);
  uint64_t freed = initramfs_release();
  if (!freed)
  {
    klog(KLOG_ERROR, "initramfs: released, but pages could not be returned");
    return true;
  }
  klogf(KLOG_OK, "initramfs: switched root to %s, freed %llu KiB",
        vfs_root_device_name(), (unsigned long long)(freed / 1024));
  return true;
}

static void root_load_config(void);

static bool root_mount_and_switch(void)
{
  if (!vfs_mount_root())
  {
    vfs_mount_boot(-1);
    if (rootfs_status() == ROOTFS_LIVE)
      klog(KLOG_INFO, "vfs: no root=UUID=, running from the initramfs");
    return false;
  }
  klogf(KLOG_OK, "vfs: root mounted from %s", vfs_root_device_name());
  bool switched = root_switch_from_initramfs();
  vfs_mount_boot(-1);
  audio_restore_system_settings();
  wallclock_load_zone();
  root_load_config();
  return switched;
}

bool syscall_root_retry(void)
{
  if (rootfs_status() == ROOTFS_MOUNTED)
    return true;
  (void)block_device_rescan_usb();
  if (vfs_is_root_mounted())
  {
    if (!root_switch_from_initramfs())
      return false;
    root_load_config();
    return true;
  }
  return root_mount_and_switch();
}

static void root_load_config(void)
{
  int32_t fd = vfs_open("/purec/install.cfg");
  if (fd >= 0)
  {
    char cfg_buf[512] = {0};
    int32_t r = vfs_read(fd, cfg_buf, sizeof(cfg_buf) - 1);
    (void)vfs_close(fd);
    if (r > 0)
    {
      klogf(KLOG_INFO, "config: /purec/install.cfg (%d bytes)", r);
      cfg_buf[r] = 0;
      char *p = cfg_buf;
      while (*p)
      {
        char line[128] = {0};
        uint32_t i = 0;
        while (*p && *p != '\n' && i < 127)
        {
          line[i++] = *p++;
        }
        if (*p == '\n')
          p++;
        if (line[0])
          klogf(KLOG_INFO, "  cfg: %s", line);
      }
    }
  }
  fd = vfs_open("/etc/hostname");
  if (fd >= 0)
  {
    char hn[64] = {0};
    int32_t r = vfs_read(fd, hn, sizeof(hn) - 1);
    (void)vfs_close(fd);
    if (r > 0)
    {
      hn[r] = 0;
      for (int i = 0; i < r; i++)
        if (hn[i] == '\n' || hn[i] == '\r')
        {
          hn[i] = 0;
          break;
        }
      uts_set_nodename(&init_uts_ns, hn, (uint32_t)strlen(hn));
      klogf(KLOG_INFO, "config: hostname='%s'", hn);
    }
  }
  fd = vfs_open("/boot/loader.cfg");
  if (fd >= 0)
  {
    char lb[256] = {0};
    int32_t r = vfs_read(fd, lb, sizeof(lb) - 1);
    (void)vfs_close(fd);
    if (r > 0)
    {
      lb[r] = 0;
      klogf(KLOG_DEBUG, "config: /boot/loader.cfg %d bytes", r);
    }
  }
}

void syscall_init(void)
{
  static bool filesystem_checked;
  static bool audio_checked;
  klog(KLOG_DEBUG, "syscall: LSTAR entry ready, int 0x80 removed");
  if (!audio_checked)
  {
    audio_checked = true;
    bool screen_logging = klog_is_screen_enabled();
    klog_set_screen_enabled(false);
    audio_init();
    klog_set_screen_enabled(screen_logging);
    klog(KLOG_INFO, "audio: PC speaker backend ready");
  }
  if (!filesystem_checked)
  {
    filesystem_checked = true;
    boot_diag_checkpoint(BOOT_STAGE_SYSCALLS,
                         "storage: scanning PCI controllers");
    storage_probe_init();
    boot_diag_checkpoint(BOOT_STAGE_SYSCALLS,
                         "storage: initializing block transports");
    (void)block_device_init();
    klogf(KLOG_INFO, "pci: %u storage/USB controller(s) detected",
          storage_controller_count());
    klogf(KLOG_INFO, "storage: %u operational disk(s) detected",
          block_device_count());
    (void)root_mount_and_switch();
    boot_diag_checkpoint(BOOT_STAGE_SYSCALLS,
                         "storage and filesystem probe complete");
  }
}
