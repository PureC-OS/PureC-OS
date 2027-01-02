/*
  PureC OS Kernel Main 2026
  And so the kernel and all moduler are configured here.
*/

#include "../../drivers/display/gop/include/gop.h"
#include "../../drivers/display/video.h"
#include "../../arch/x86_64/fpu/include/fpu.h"
#include "../../drivers/mouse/vbox_mouse.h"
#include "../../drivers/serial/serial.h"
#include <net/net.h>
#include "../../drivers/power/power.h"
#include "../devices/device_manager.h"
#include "../diagnostics/boot_diag.h"
#include "../../arch/x86_64/mmio.h"
#include "../../mm/oom.h"
#include "../postmortem/bugcheck.h"
#include "../postmortem/region.h"
#include <kernel/klog.h>
#include <uapi/kernel/syscall_nr.h>
#include <kernel/syscall/syscall.h>
#include "../process/process.h"
#include "../random/krandom.h"
#include "../time/wallclock.h"
#include "../../mm/kmalloc.h"
#include "../../lib/string.h"
#include "../tty/vtcon.h"
#include "../../mm/pmm.h"
#include "../../fs/vfs/vfs.h"
#include "../module/kmod_so.h"
#include "../../mm/vmm.h"
#include "system_info.h"
#include "../smp/cpu.h"
#include <mm/debug_memory.h>
#include "../smp/smp.h"
#include <arch/arch.h>
#include "kernel.h"
#include <kernel/init.h>
#include <stdint.h>
#include "init.h"

extern struct limine_memmap_response *memmap_response_ptr; // Pointer to the Limine memory map response
extern struct limine_smp_response *smp_response_ptr; // Pointer to the Limine SMP response
extern uint64_t hhdm_offset_global; // Offset of the higher half direct mapping

// Make a syscall
static inline int64_t do_syscall(uint64_t n, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) { 
  return syscall_kernel_invoke(n, a1, a2, a3, a4, a5); // Invoke the kernel's syscall handler
}

void kernel_main(struct limine_framebuffer *fb) // Main kernel entry point
{

  // Here we are working with a framebuffer
  (void)fb; // Create a void pointer to the framebuffer
  klog(KLOG_INFO, "Entering kernel_main...");
  klog(KLOG_INFO, "Kernel: 64-bit long mode, GOP active");

  boot_diag_checkpoint(BOOT_STAGE_SYSTEM_INFO, "probing CPU and memory map");
  cpu_topology_init(smp_response_ptr);
  system_info_init(memmap_response_ptr);
  if (system_info_usable_ram_bytes() == 0)
    BUGCHECK(BUGCHECK_MM_NO_USABLE_RAM, "memory map contains no usable RAM");
  klogf(KLOG_OK, "CPU detected: %s", system_info_cpu_name());
  klogf(KLOG_OK, "Usable RAM: %lu MB",
        system_info_usable_ram_bytes() / (1024 * 1024));
  klogf(KLOG_INFO, "Framebuffer: %dx%d", gop_get_width(), gop_get_height());

  boot_diag_checkpoint(BOOT_STAGE_SYSTEM_INFO, "initializing physical memory");

  // Initialize the physical memory manager
  pm_region_reserve(memmap_response_ptr, hhdm_offset_global);
  pmm_init(memmap_response_ptr, hhdm_offset_global);
  pm_region_init();

  // Check if the physical memory manager is ready
  if (!pmm_is_ready())
    BUGCHECK(BUGCHECK_MM_PMM_INIT_FAILED, "physical memory manager initialization failed");
  if (!kmalloc_init())
    BUGCHECK(BUGCHECK_MM_HEAP_INIT_FAILED, "kernel heap initialization failed");
  
  // Initialize the out-of-memory gate
  oom_init();
  debug_memory_init();

  // Initialize the virtual memory manager
  vmm_init();

  // Initialize the system call layer
  boot_diag_checkpoint(BOOT_STAGE_SYSCALLS, "initializing syscall layer");
  klog(KLOG_INFO, "Initializing PCI MMIO mapper...");

  // Initialize the PCI MMIO mapper
  mmio_init();

  // Check if the PCI MMIO mapper is ready
  if (mmio_is_ready()) {
    klog(KLOG_OK, "PCI MMIO mapper ready (uncached multi-page mappings)");
  }
  else {
    klog(KLOG_WARN, "PCI MMIO mapper unavailable; AHCI/xHCI/EHCI disabled");
  }
  // Initialize the video subsystem: GPU driver if there is one, else GOP
  video_init();

  // Initialize the virtual terminal
  vtcon_init();

  // Initialize the file system
  if (!vfs_mount_initramfs())
  // If the initramfs cannot be mounted, the system cannot continue
    BUGCHECK(BUGCHECK_VFS_INITRAMFS_MOUNT_FAILED, "cannot mount /boot/initramfs.cpio");
  (void)kmod_load_initramfs_modules();
  
  vfs_selftest(); // Test the file system
  fpu_init(); // Initialize the floating-point unit
  power_init(); // Initialize the power management
  process_init(); // Initialize the process management
  klog(KLOG_INFO, "Testing IDT: int3 breakpoint...");
  arch_breakpoint();
  klog(KLOG_OK, "int3 handled, IDT working");

  (void)vbox_mouse_init();
  smp_start_all(smp_response_ptr);
  syscall_init();
  klog(KLOG_OK, "Syscall entry ready (syscall/sysret)");
  bool net_ready = net_service_init();
  drivers_init(); // Every built-in driver finds its hardware here
  if (net_ready)
    (void)net_service_start();
  const char *msg = "Hello from syscall (Limine)!\n";
  klog(KLOG_INFO, "Testing syscall WRITE...");
  do_syscall(SYS_WRITE, (uint64_t)msg, strlen(msg), 1, 0, 0);
  klog(KLOG_OK, "syscall WRITE done");
  klog(KLOG_INFO, "GOP test deferred to userspace");

  klog(KLOG_INFO, "Boot log complete");
  klogf(KLOG_INFO, "Verbose mode: %s (debug visible)",
        klog_is_verbose() ? "on" : "off");

  klog(KLOG_INFO, "Initializing device manager...");
  wallclock_init();
  devman_init();
  devman_enumerate();
  devman_register_builtin_drivers();
  devman_autoload();
  krandom_init();
  klogf(KLOG_INFO, "random: %s backend", krandom_hardened() ? "purecrypt hash-drbg" : "fallback");
  devman_dump();
  klogf(KLOG_OK, "devman: %u devices registered", devman_get_device_count());
  video_log_status();

  init_process_start();
}