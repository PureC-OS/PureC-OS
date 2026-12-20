#include <arch/arch.h>
#include <kernel/postmortem/pm_abi.h>

#define READ_SEG(seg, out)                                \
  do                                                      \
  {                                                       \
    uint16_t __v;                                         \
    __asm__ volatile("mov %%" #seg ", %0" : "=r"(__v));   \
    (out) = __v;                                          \
  } while (0)

#define READ_CTL(reg, out) __asm__ volatile("mov %%" #reg ", %0" : "=r"(out))

void arch_pm_capture_system(struct pm_regs_x86_64 *r)
{
  READ_SEG(cs, r->cs);
  READ_SEG(ss, r->ss);
  READ_SEG(ds, r->ds);
  READ_SEG(es, r->es);
  READ_SEG(fs, r->fs);
  READ_SEG(gs, r->gs);
  r->fs_base = arch_rdmsr(ARCH_MSR_FS_BASE);
  r->gs_base = arch_rdmsr(ARCH_MSR_GS_BASE);
  r->kernel_gs_base = arch_rdmsr(ARCH_MSR_KERNEL_GS_BASE);
  r->efer = arch_rdmsr(ARCH_MSR_EFER);
  r->cr0 = arch_read_cr0();
  r->cr2 = arch_read_cr2();
  r->cr3 = arch_read_cr3();
  r->cr4 = arch_read_cr4();
  READ_CTL(cr8, r->cr8);
  READ_CTL(dr6, r->dr6);
  READ_CTL(dr7, r->dr7);
}
