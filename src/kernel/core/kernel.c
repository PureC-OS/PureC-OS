/*
  PureC OS Kernel Main 2026
  And so the kernel and all moduler are configured here.
*/

#include "../../drivers/display/gop/include/gop.h"
#include "../../arch/x86_64/fpu/include/fpu.h"
#include "../../drivers/mouse/vbox_mouse.h"
#include "../../drivers/display/svga3d.h"
#include "../../drivers/serial/serial.h"
#include "../../drivers/display/svga.h"
#include "../../net/core/net_service.h"
#include "../../drivers/display/vbe.h"
#include "../../drivers/power/power.h"
#include "../devices/device_manager.h"
#include "../diagnostics/boot_diag.h"
#include "../../arch/x86_64/mmio.h"
#include "../../mm/oom.h"
#include "../diagnostics/panic.h"
#include "../diagnostics/klog.h"
#include "../syscall/syscall.h"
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
#include "../smp/smp.h"
#include <arch/arch.h>
#include "kernel.h"
#include <stdint.h>
#include "init.h"

extern struct limine_memmap_response *memmap_response_ptr; // Pointer to the Limine memory map response
extern struct limine_smp_response *smp_response_ptr; // Pointer to the Limine SMP response
extern uint64_t hhdm_offset_global; // Offset of the higher half direct mapping
static uint16_t g_vbe_probe_id = 0xFFFFu; // VBE probe ID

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
    kernel_panic("memory map contains no usable RAM");
  klogf(KLOG_OK, "CPU detected: %s", system_info_cpu_name());
  klogf(KLOG_OK, "Usable RAM: %lu MB",
        system_info_usable_ram_bytes() / (1024 * 1024));
  klogf(KLOG_INFO, "Framebuffer: %dx%d", gop_get_width(), gop_get_height());

  boot_diag_checkpoint(BOOT_STAGE_SYSTEM_INFO, "initializing physical memory");

  // Initialize the physical memory manager
  pmm_init(memmap_response_ptr, hhdm_offset_global);

  // Check if the physical memory manager is ready
  if (!pmm_is_ready())
    kernel_panic("physical memory manager initialization failed");
  if (!kmalloc_init())
    kernel_panic("kernel heap initialization failed");
  
  // Initialize the out-of-memory gate
  oom_init();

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
  {
    // Initialize the video subsystem
    extern int boot_video_pref_get(void);
    int pref = boot_video_pref_get(); 
    {
      extern uint16_t vbe_debug_id(void);
      g_vbe_probe_id = vbe_debug_id();
      int vbe_alive = g_vbe_probe_id >= 0xB0C0 && g_vbe_probe_id <= 0xB0C5;
      klogf(vbe_alive ? KLOG_INFO : KLOG_WARN, "vbe: dispi probe id=0x%x %s", g_vbe_probe_id, vbe_alive ? "VBE_ALIVE" : "VBE_SILENT");
    }

    // Initialize the video mode
    if (pref != 1 && mmio_is_ready())
    {
      if (svga_init(1920, 1080, 32))
      {
        void *front3d = 0;
        if (pref != 3 && svga3d_start())
          front3d = svga3d_screen_setup(svga_width(), svga_height());
        bool live = front3d ? gop_apply_live(front3d, svga_width(), svga_height(), svga_width(), 32) : gop_apply_live(svga_fb_virt(), svga_width(), svga_height(), svga_pitch_pixels(), svga_bpp());
        svga_log_mode();
        if (live && front3d)
          klog(KLOG_OK, "video: VMware SVGA 3D active (screen target)");
        else if (live)
          klog(KLOG_OK, "video: VMware SVGA II active (FIFO UPDATE)");
        else
          klog(KLOG_WARN, "video: svga mapped but gop_apply_live failed, keep GOP");
      }
      else if (pref == 2)
      {
        klog(KLOG_WARN, "video: SVGA requested but failed, keep GOP (safe)");
      }
    }
    else
    {
      klog(KLOG_INFO, "video: GOP forced by cmdline (video=gop)");
    }
  }

  // Initialize the virtual terminal
  vtcon_init();

  // Initialize the file system
  if (!vfs_mount_initramfs())
  // If the initramfs cannot be mounted, the system cannot continue
    kernel_panic("cannot mount /boot/initramfs.cpio");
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
  (void)net_service_init();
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
  {
    extern const char *svga_status_line(void);
    klogf(KLOG_INFO, "video late: %s vbe=0x%x %s", svga_status_line(), g_vbe_probe_id, svga3d_status());
  }

  init_process_start();
}