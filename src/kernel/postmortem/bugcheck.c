#include <arch/arch.h>
#include <acpi/acpi.h>
#include <stdarg.h>
#include "bugcheck.h"
#include "region.h"
#include "panic/drm/panic_qr.h"
#include "panic/drm/panic_screen.h"
#include "../../arch/x86_64/gdt/include/gdt.h"
#include "../../drivers/display/gop/include/gop.h"
#include "../../drivers/display/video.h"
#include "../../drivers/interrupts/timer.h"
#include "../../drivers/serial/serial.h"
#include "../../lib/format.h"
#include "../../lib/string.h"
#include "../../mm/pmm.h"
#include "../../mm/vmm.h"
#include "../core/system_info.h"
#include "../diagnostics/boot_diag.h"
#include "../diagnostics/build_stamp.h"
#include <kernel/klog.h>
#include "../diagnostics/ksym.h"
#include "../process/scheduler.h"
#include "../smp/cpu.h"
#include "../smp/smp.h"

#define BUGCHECK_REBOOT_SECONDS CONFIG_BUGCHECK_REBOOT_SECONDS

#define BC_NO_OWNER 0xFFFFFFFFU
#define PM_STORAGE_SIZE (sizeof(struct pm_info) + CPU_MAX_COUNT * sizeof(struct pm_cpu))

static _Alignas(64) uint8_t pm_storage[PM_STORAGE_SIZE];
static struct pm_info *pm = (struct pm_info *)pm_storage;
static uint32_t bc_owner = BC_NO_OWNER;
static uint32_t bc_depth;

static const char *exception_name(uint64_t vec)
{
  static const char *const names[32] = {
      "Divide Error", "Debug", "NMI", "Breakpoint", "Overflow",
      "Bound Range Exceeded", "Invalid Opcode", "Device Not Available",
      "Double Fault", "Coprocessor Segment Overrun", "Invalid TSS",
      "Segment Not Present", "Stack-Segment Fault", "General Protection Fault",
      "Page Fault", "Reserved", "x87 FP Exception", "Alignment Check",
      "Machine Check", "SIMD FP Exception", "Virtualization Exception",
      "Control Protection Exception", "Reserved", "Reserved", "Reserved",
      "Reserved", "Reserved", "Reserved", "Hypervisor Injection",
      "VMM Communication Exception", "Security Exception", "Reserved",
  };
  return vec < 32 ? names[vec] : "Unknown Interrupt";
}

static void copy_str(char *dst, uint32_t cap, const char *src)
{
  uint32_t i = 0;
  if (src)
    for (; src[i] && i + 1 < cap; i++)
      dst[i] = src[i];
  dst[i] = '\0';
}

static uint64_t tsc_hz(void)
{
  uint64_t hz = timer_tsc_hz();
  if (!hz)
    hz = arch_cpuid_tsc_hz();
  return hz ? hz : 2000000000ULL;
}

static void spin_seconds(uint32_t seconds)
{
  uint64_t deadline = arch_read_timestamp() + tsc_hz() * seconds;
  while ((int64_t)(arch_read_timestamp() - deadline) < 0)
    arch_cpu_relax();
}

static uint64_t read_rflags(void)
{
  uint64_t f;
  __asm__ volatile("pushfq; pop %0" : "=r"(f));
  return f;
}

static struct pm_cpu *cpu_slot(uint32_t id)
{
  return id < CPU_MAX_COUNT ? &pm->cpus[id] : 0;
}

static void fill_identity(struct pm_cpu *c, uint32_t id)
{
  const struct cpu_info *info = cpu_get_info(id);
  struct thread *t = scheduler_current_thread();
  c->logical_id = id;
  c->apic_id = info ? info->lapic_id : 0xFFFFFFFFU;
  c->tid = t ? (int32_t)t->id : -1;
  c->pid = -1;
}

bool ke_bugcheck_active(void)
{
  return __atomic_load_n(&bc_owner, __ATOMIC_ACQUIRE) != BC_NO_OWNER;
}

void ke_bugcheck_park_cpu(const struct pm_regs_x86_64 *regs)
{
  uint32_t id = gdt_current_cpu_id();
  struct pm_cpu *c = cpu_slot(id);
  if (!c || id == __atomic_load_n(&bc_owner, __ATOMIC_ACQUIRE))
    return;
  fill_identity(c, id);
  c->regs = *regs;
  c->flags = PM_REGS_VALID | PM_REGS_FROM_TRAP | ((regs->cs & 3) == 3 ? PM_REGS_USER_MODE : 0);
  __atomic_store_n(&c->state, PM_CPU_PARKED, __ATOMIC_RELEASE);
}

static __attribute__((noreturn)) void bc_restart(void)
{
  if (pm_region_enter(BUGCHECK_REBOOT_SECONDS))
    arch_cpu_stop();
  serial_write_string("bugcheck: dump kernel unavailable, no crash dump saved\n");
  if (BUGCHECK_REBOOT_SECONDS == 0)
    arch_cpu_stop();
  spin_seconds(BUGCHECK_REBOOT_SECONDS);
  acpi_reboot();
  arch_cpu_stop();
}

static __attribute__((noreturn)) void bc_nested(const struct bugcheck_site *site, uint32_t code)
{
  pm->nested++;
  if (bc_depth++ > 1)
    bc_restart();
  char line[160];
  kformat(line, sizeof(line), "\n*** NESTED BUGCHECK 0x%08x at %s:%d %s() ***\n",
          (unsigned int)code, site->file, site->line, site->func);
  serial_write_string(line);
  bc_restart();
}

static void bc_claim(const struct bugcheck_site *site, uint32_t code)
{
  arch_irq_disable();
  uint32_t self = gdt_current_cpu_id();
  uint32_t expected = BC_NO_OWNER;
  if (__atomic_compare_exchange_n(&bc_owner, &expected, self, false,
                                  __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
    return;
  if (expected == self)
    bc_nested(site, code);
  arch_cpu_stop();
}

static void bc_begin(const struct bugcheck_site *site, uint32_t code, uint32_t kind,
                     const struct pm_regs_x86_64 *regs, uint32_t flags)
{
  bc_claim(site, code);
  bc_depth = 1;
  uint32_t self = gdt_current_cpu_id();

  uint32_t capacity = 0;
  struct pm_info *area = pm_region_info(&capacity);
  pm = area && capacity >= sizeof(pm_storage) ? area : (struct pm_info *)pm_storage;
  memset(pm, 0, sizeof(pm_storage));
  pm->magic = PM_INFO_MAGIC;
  pm->abi_version = PM_ABI_VERSION;
  pm->size = (uint32_t)sizeof(pm_storage);
  pm->arch = PM_ARCH_X86_64;
  pm->kind = kind;
  pm->code = code;
  pm->cpu = self;
  uint64_t tsc = arch_read_timestamp(), hz = tsc_hz();
  pm->time_ns = tsc / hz * 1000000000ULL + tsc % hz * 1000000000ULL / hz;
  pm->line = (uint32_t)site->line;
  copy_str(pm->build_uuid, sizeof(pm->build_uuid), kernel_build_uuid);
  copy_str(pm->build_time, sizeof(pm->build_time), kernel_build_time);
  copy_str(pm->kernel_version, sizeof(pm->kernel_version), kernel_version);
  copy_str(pm->file, sizeof(pm->file), site->file);
  copy_str(pm->func, sizeof(pm->func), site->func);
  pm->cpu_count = cpu_registered_count();
  if (pm->cpu_count > CPU_MAX_COUNT)
    pm->cpu_count = CPU_MAX_COUNT;
  pm->cpu_stride = (uint32_t)sizeof(struct pm_cpu);

  struct pm_cpu *me = cpu_slot(self);
  if (me)
  {
    fill_identity(me, self);
    me->regs = *regs;
    me->flags = flags;
    me->state = PM_CPU_PANICKED;
  }

  smp_stop_others();
  for (uint32_t id = 0; id < pm->cpu_count; id++)
  {
    struct pm_cpu *c = cpu_slot(id);
    if (id == self || !cpu_is_online(id))
      continue;
    if (__atomic_load_n(&c->state, __ATOMIC_ACQUIRE) != PM_CPU_PARKED)
    {
      c->logical_id = id;
      c->state = PM_CPU_NO_RESPONSE;
    }
  }

  klog_panic_mode();
  klog_set_screen_enabled(false);
}

static void hex_upper(char *s)
{
  for (; *s; s++)
  {
    if (s[0] != '0' || s[1] != 'x')
      continue;
    s += 2;
    while ((*s >= '0' && *s <= '9') || (*s >= 'a' && *s <= 'f') || (*s >= 'A' && *s <= 'F'))
    {
      if (*s >= 'a' && *s <= 'f')
        *s = (char)(*s - 'a' + 'A');
      s++;
    }
    s--;
  }
}

static void out(const char *fmt, ...)
{
  char line[192];
  va_list ap;
  va_start(ap, fmt);
  kvformat(line, sizeof(line), fmt, ap);
  va_end(ap);
  hex_upper(line);
  klog(KLOG_ERROR, line);
  pscr_line(line);
}

#define SEP "  =================================================="
#define U64(v) ((unsigned long long)(v))

static void flags_text(uint64_t rflags, char *buf, uint32_t cap)
{
  static const struct
  {
    uint8_t bit;
    const char *name;
  } names[] = {{0, "CF"}, {2, "PF"}, {4, "AF"}, {6, "ZF"}, {7, "SF"}, {8, "TF"},
               {9, "IF"}, {10, "DF"}, {11, "OF"}, {14, "NT"}, {16, "RF"},
               {17, "VM"}, {18, "AC"}, {21, "ID"}};
  uint32_t n = 0;
  for (uint32_t i = 0; i < sizeof(names) / sizeof(names[0]) && n + 4 < cap; i++)
    if (rflags & (1ULL << names[i].bit))
    {
      buf[n++] = names[i].name[0];
      buf[n++] = names[i].name[1];
      buf[n++] = ' ';
    }
  buf[n] = '\0';
}

static void report_header(void)
{
  out("  :(   PureC OS BUGCHECK");
  out(SEP);
  out("  STOP 0x%08x  %s", (unsigned int)pm->code, bugcheck_code_name(pm->code));
  out("  Subsystem: %s", bugcheck_subsystem_name(pm->code));
  if (pm->message[0])
    out("  Message: %s", pm->message);
  out("  Params: 0x%llx 0x%llx 0x%llx 0x%llx", U64(pm->param[0]), U64(pm->param[1]),
      U64(pm->param[2]), U64(pm->param[3]));
  out("  At: %s:%u %s()  CPU%u", pm->file, (unsigned int)pm->line, pm->func,
      (unsigned int)pm->cpu);
  out("  Build: %s %s %s", pm->kernel_version, pm->build_uuid, pm->build_time);
  out("  Boot stage: %02u %s", (unsigned int)boot_diag_current_stage(),
      boot_diag_current_detail());
  out(SEP);
}

static void report_regs(const struct pm_regs_x86_64 *r)
{
  out("REGS:");
  out("  RAX=0x%016llx  RBX=0x%016llx", U64(r->rax), U64(r->rbx));
  out("  RCX=0x%016llx  RDX=0x%016llx", U64(r->rcx), U64(r->rdx));
  out("  RSI=0x%016llx  RDI=0x%016llx", U64(r->rsi), U64(r->rdi));
  out("  RBP=0x%016llx  R08=0x%016llx", U64(r->rbp), U64(r->r8));
  out("  R09=0x%016llx  R10=0x%016llx", U64(r->r9), U64(r->r10));
  out("  R11=0x%016llx  R12=0x%016llx", U64(r->r11), U64(r->r12));
  out("  R13=0x%016llx  R14=0x%016llx", U64(r->r13), U64(r->r14));
  out("  R15=0x%016llx", U64(r->r15));
  out("  RSP=0x%016llx  SS=0x%llx", U64(r->rsp), U64(r->ss));
  out("  RIP=0x%016llx  CS=0x%llx", U64(r->rip), U64(r->cs));
  char flags[64];
  flags_text(r->rflags, flags, sizeof(flags));
  out("  RFLAGS=0x%016llx [%s] IOPL=%u", U64(r->rflags), flags,
      (unsigned int)((r->rflags >> 12) & 3));
  out("  DS=0x%llx ES=0x%llx FS=0x%llx GS=0x%llx", U64(r->ds), U64(r->es), U64(r->fs),
      U64(r->gs));
  out("  FS.base=0x%016llx GS.base=0x%016llx", U64(r->fs_base), U64(r->gs_base));
  out("  KernelGS.base=0x%016llx", U64(r->kernel_gs_base));
  out("  CR0=0x%016llx CR2=0x%016llx", U64(r->cr0), U64(r->cr2));
  out("  CR3=0x%016llx CR4=0x%016llx", U64(r->cr3), U64(r->cr4));
  out("  CR8=0x%llx EFER=0x%llx DR6=0x%llx DR7=0x%llx", U64(r->cr8), U64(r->efer),
      U64(r->dr6), U64(r->dr7));
}

static void report_fault(const struct pm_regs_x86_64 *r)
{
  uint64_t vector = r->vector, err = r->error_code;
  out("TRAP: #%u %s  ERR=0x%016llx", (unsigned int)vector, exception_name(vector), U64(err));
  if (vector == 14)
  {
    out("  #PF: %s %s %s%s%s", (err & 1) ? "protection" : "not-present",
        (err & 16) ? "ifetch" : (err & 2) ? "write" : "read",
        (err & 4) ? "user" : "super", (err & 8) ? " reserved-bit" : "",
        (err & 32) ? " pkey" : "");
    return;
  }
  if (vector == 8)
    out("  CR2=0x%016llx (last page fault address)", U64(r->cr2));
  if (vector == 8 || (vector >= 10 && vector <= 13) || vector == 17 || vector == 21)
    out("  EXT=%u IDT=%u TI=%u idx=0x%llx", (unsigned int)(err & 1),
        (unsigned int)((err >> 1) & 1), (unsigned int)((err >> 2) & 1),
        U64((err >> 3) & 0x1FFF));
}

static void report_cpu(const struct pm_cpu *c)
{
  uint32_t a = 0, b = 0, cx = 0, d = 0;
  arch_cpuid(0, 0, &a, &b, &cx, &d);
  char vendor[13];
  for (int i = 0; i < 4; i++)
  {
    vendor[i] = (char)(b >> (8 * i));
    vendor[4 + i] = (char)(d >> (8 * i));
    vendor[8 + i] = (char)(cx >> (8 * i));
  }
  vendor[12] = '\0';
  out("CPU%u: %s APIC=%u TID=%d", (unsigned int)c->logical_id, vendor,
      (unsigned int)c->apic_id, (int)c->tid);
  out("BRAND: %s", system_info_cpu_name());
}

static bool kernel_addr(uint64_t a)
{
  return a >= 0xffff800000000000ULL;
}

static void symbol_text(uint64_t addr, char *buf, uint32_t cap)
{
  const char *name = 0;
  uint64_t off = 0;
  if (addr >= 0xffffffff80000000ULL && ksym_resolve(addr, &name, &off))
    kformat(buf, cap, "%s+0x%llx", name, U64(off));
  else
    copy_str(buf, cap, "??");
}

static void report_trace(uint64_t rip, uint64_t rbp)
{
  out("");
  out("KERNEL STACK TRACE:");
  int printed = 0;
  char sym[96];
  if (rip >= 0xffffffff80000000ULL)
  {
    symbol_text(rip, sym, sizeof(sym));
    out("  [RIP] 0x%016llx  %s", U64(rip), sym);
  }
  for (int depth = 0; depth < 20 && kernel_addr(rbp); depth++)
  {
    volatile uint64_t *frame = (volatile uint64_t *)(uintptr_t)rbp;
    uint64_t next = frame[0];
    uint64_t ret = frame[1];
    if (ret >= 0xffffffff80000000ULL)
    {
      symbol_text(ret, sym, sizeof(sym));
      out("  [%d] 0x%016llx  %s", printed++, U64(ret), sym);
    }
    if (next == 0 || next <= rbp || !kernel_addr(next))
      break;
    rbp = next;
  }
  if (!printed)
    out("  (no kernel frames)");
}

static void translate(const char *label, uint64_t cr3, uint64_t va)
{
  uint64_t pa = vmm_translate(cr3, va);
  if (pa)
    out("%s 0x%016llx -> 0x%016llx", label, U64(va), U64(pa));
  else
    out("%s 0x%016llx -> unmapped or unavailable", label, U64(va));
}

static void report_memory(const struct pm_regs_x86_64 *r, bool trap)
{
  out("");
  out("KERNEL MEMORY: free pages=%llu", U64(pmm_free_bytes() / 4096));
  translate("RIP", r->cr3, r->rip);
  if (trap && (r->vector == 14 || r->vector == 8))
    translate("CR2", r->cr3, r->cr2);
  if (!kernel_addr(r->rsp))
  {
    out("STACK @0x%016llx: not in the kernel half", U64(r->rsp));
    return;
  }
  out("STACK @0x%016llx:", U64(r->rsp));
  volatile uint64_t *sp = (volatile uint64_t *)(uintptr_t)r->rsp;
  for (int i = 0; i < 8; i++)
    out("  0x%016llx: 0x%016llx", U64(r->rsp + (uint64_t)i * 8), U64(sp[i]));
}

static void report_other_cpus(void)
{
  if (pm->cpu_count < 2)
    return;
  out("");
  out("OTHER CPUS:");
  char sym[96];
  for (uint32_t id = 0; id < pm->cpu_count; id++)
  {
    const struct pm_cpu *c = &pm->cpus[id];
    if (id == pm->cpu || c->state == PM_CPU_ABSENT)
      continue;
    if (c->state == PM_CPU_NO_RESPONSE)
    {
      out("  CPU%u: no response to NMI", (unsigned int)id);
      continue;
    }
    symbol_text(c->regs.rip, sym, sizeof(sym));
    out("  CPU%u: %s TID=%d RIP=0x%016llx %s", (unsigned int)id,
        (c->flags & PM_REGS_USER_MODE) ? "user" : "kernel", (int)c->tid,
        U64(c->regs.rip), sym);
  }
}

static __attribute__((noreturn)) void bc_run(void)
{
  struct pm_cpu *me = cpu_slot(pm->cpu);
  const struct pm_regs_x86_64 *r = &me->regs;
  bool trap = pm->kind == PM_KIND_TRAP;

  video_panic();
  gop_kernel_reclaim();
  gop_cancel_compose();
  int64_t theme_kind = trap ? (int64_t)(r->vector < 32 ? r->vector : 255)
                            : pm->kind == PM_KIND_MANUAL ? PANIC_KIND_MANUAL
                                                         : PANIC_KIND_SOFTWARE;
  pscr_begin(panic_theme_for(theme_kind));

  report_header();
  report_regs(r);
  if (trap)
    report_fault(r);
  report_cpu(me);
  bool user = (me->flags & PM_REGS_USER_MODE) != 0;
  if (user)
    out("User RIP above; kernel trace starts in the bugcheck handler.");
  report_trace(user ? 0 : r->rip, user ? arch_get_fp() : r->rbp);
  report_memory(r, trap);
  report_other_cpus();
  panic_qr_show(pm->message[0] ? pm->message : bugcheck_code_name(pm->code), pm->file,
                (int)pm->line, pm->func, r->rip, r->rbp);
  out("");
  if (BUGCHECK_REBOOT_SECONDS)
    out("Restarting in %u seconds.", (unsigned int)BUGCHECK_REBOOT_SECONDS);
  else
    out("System halted. Please reboot.");
  gop_present_forced();
  bc_restart();
}

void ke_bugcheck_ex(const struct bugcheck_site *site, uint32_t code, uint64_t p1,
                    uint64_t p2, uint64_t p3, uint64_t p4, const char *fmt, ...)
{
  struct pm_regs_x86_64 regs;
  memset(&regs, 0, sizeof(regs));
  ARCH_CAPTURE_PANIC_REGS(regs);
  arch_pm_capture_system(&regs);
  uint64_t *fp = (uint64_t *)__builtin_frame_address(0);
  regs.rbp = fp[0];
  regs.rip = fp[1];
  regs.rsp = (uint64_t)(uintptr_t)(fp + 2);
  regs.rflags = read_rflags();
  regs.vector = PM_NO_VECTOR;
  regs.error_code = PM_NO_VECTOR;

  uint32_t kind = code == BUGCHECK_KERNEL_MANUALLY_INITIATED ? PM_KIND_MANUAL : PM_KIND_BUGCHECK;
  bc_begin(site, code, kind, &regs, PM_REGS_VALID);
  pm->param[0] = p1;
  pm->param[1] = p2;
  pm->param[2] = p3;
  pm->param[3] = p4;
  if (fmt)
  {
    va_list ap;
    va_start(ap, fmt);
    kvformat(pm->message, sizeof(pm->message), fmt, ap);
    va_end(ap);
  }
  bc_run();
}

void ke_bugcheck_trap(const struct bugcheck_site *site, const struct pm_regs_x86_64 *regs)
{
  uint32_t flags = PM_REGS_VALID | PM_REGS_FROM_TRAP | ((regs->cs & 3) == 3 ? PM_REGS_USER_MODE : 0);
  bc_begin(site, BUGCHECK_ARCH_UNHANDLED_TRAP, PM_KIND_TRAP, regs, flags);
  pm->param[0] = regs->vector;
  pm->param[1] = regs->error_code;
  pm->param[2] = regs->rip;
  pm->param[3] = regs->cr2;
  kformat(pm->message, sizeof(pm->message), "#%u %s", (unsigned int)regs->vector,
          exception_name(regs->vector));
  bc_run();
}
