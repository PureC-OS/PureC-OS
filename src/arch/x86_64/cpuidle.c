#include <arch/arch.h>
#include <arch/x86_64/cpuidle.h>
#include <arch/x86_64/boot/boot_options.h>
#include <kernel/smp/cpu.h>
#include <kernel/diagnostics/klog.h>

#define CPUID1_ECX_MONITOR (1U << 3)
#define CPUID1_ECX_HYPERVISOR (1U << 31)
#define CPUID5_ECX_EMX (1U << 0)
#define CPUID5_ECX_IBE (1U << 1)
#define CPUID6_EAX_ARAT (1U << 2)
#define CPUID80000007_EDX_INVTSC (1U << 8)
#define MWAIT_ECX_BREAK_ON_IRQ 1U

struct monitor_line {
  volatile uint64_t word;
} __attribute__((aligned(64)));

static struct monitor_line monitor_lines[CPU_MAX_COUNT];
static bool use_mwait;
static bool deep_allowed;
static bool timer_survives_deep;
static uint32_t hint_shallow;
static uint32_t hint_deep;

static bool is_intel(void) {
  uint32_t a, b, c, d;
  arch_cpuid(0, 0, &a, &b, &c, &d);
  return b == 0x756E6547 && d == 0x49656E69 && c == 0x6C65746E;
}

void cpuidle_init_bsp(void) {
  uint32_t a, b, c, d, max_leaf, max_ext;
  if (boot_idle_halt()) {
    klog(KLOG_INFO, "cpuidle: idle=halt, using HLT");
    return;
  }
  arch_cpuid(0, 0, &max_leaf, &b, &c, &d);
  arch_cpuid(1, 0, &a, &b, &c, &d);
  if (!(c & CPUID1_ECX_MONITOR) || max_leaf < 5) {
    klog(KLOG_INFO, "cpuidle: no MONITOR/MWAIT, using HLT");
    return;
  }
  bool hypervisor = (c & CPUID1_ECX_HYPERVISOR) != 0;
  arch_cpuid(5, 0, &a, &b, &c, &d);
  if (!(c & CPUID5_ECX_EMX) || !(c & CPUID5_ECX_IBE)) {
    klog(KLOG_INFO, "cpuidle: MWAIT without interrupt break, using HLT");
    return;
  }
  uint32_t substates = d;
  use_mwait = true;
  hint_shallow = 0;
  hint_deep = 0;
  uint32_t deepest = 1;
  for (uint32_t state = 2; state < 8; state++) {
    uint32_t count = (substates >> (state * 4)) & 0xF;
    if (count) {
      deepest = state;
      hint_deep = ((state - 1) << 4) | (count - 1);
    }
  }
  arch_cpuid(0x80000000u, 0, &max_ext, &b, &c, &d);
  bool invariant_tsc = false;
  if (max_ext >= 0x80000007u) {
    arch_cpuid(0x80000007u, 0, &a, &b, &c, &d);
    invariant_tsc = (d & CPUID80000007_EDX_INVTSC) != 0;
  }
  if (max_leaf >= 6) {
    arch_cpuid(6, 0, &a, &b, &c, &d);
    timer_survives_deep = (a & CPUID6_EAX_ARAT) != 0;
  }
  deep_allowed = deepest > 1 && invariant_tsc && is_intel();
  if (!deep_allowed)
    hint_deep = hint_shallow;
  klogf(KLOG_OK,
        "cpuidle: MWAIT substates=0x%x deepest=C%u hint=0x%x deep=%s "
        "invtsc=%s arat=%s%s",
        substates, deepest, hint_deep, deep_allowed ? "on" : "off",
        invariant_tsc ? "yes" : "no", timer_survives_deep ? "yes" : "no",
        hypervisor ? " (VM)" : "");
}

void arch_cpu_idle_state(uint32_t cpu, bool tick_stopped) {
  if (!use_mwait) {
    arch_cpu_idle();
    return;
  }
  uint32_t hint = tick_stopped ? hint_deep : hint_shallow;
  volatile uint64_t *line = &monitor_lines[cpu % CPU_MAX_COUNT].word;
  __asm__ volatile("monitor" ::"a"(line), "c"(0), "d"(0) : "memory");
  __asm__ volatile("sti; mwait" ::"a"(hint), "c"(MWAIT_ECX_BREAK_ON_IRQ)
                   : "memory");
}
