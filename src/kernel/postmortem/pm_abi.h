#pragma once
#include <stdint.h>

#define PM_INFO_MAGIC 0x314F464E49504350ULL
#define PM_ABI_VERSION 1U

#define PM_ARCH_X86_64 1U

enum pm_kind
{
  PM_KIND_BUGCHECK = 1,
  PM_KIND_TRAP = 2,
  PM_KIND_NESTED = 3,
  PM_KIND_MANUAL = 4,
};

enum pm_cpu_state
{
  PM_CPU_ABSENT = 0,
  PM_CPU_PANICKED = 1,
  PM_CPU_PARKED = 2,
  PM_CPU_NO_RESPONSE = 3,
};

#define PM_REGS_VALID 0x1U
#define PM_REGS_FROM_TRAP 0x2U
#define PM_REGS_USER_MODE 0x4U

#define PM_NO_VECTOR 0xFFFFFFFFFFFFFFFFULL

struct pm_regs_x86_64
{
  uint64_t rax, rbx, rcx, rdx, rsi, rdi, rbp, rsp;
  uint64_t r8, r9, r10, r11, r12, r13, r14, r15;
  uint64_t rip, rflags;
  uint64_t cs, ss, ds, es, fs, gs;
  uint64_t fs_base, gs_base, kernel_gs_base;
  uint64_t cr0, cr2, cr3, cr4, cr8, efer;
  uint64_t dr6, dr7;
  uint64_t vector, error_code;
};

struct pm_cpu
{
  uint32_t logical_id;
  uint32_t apic_id;
  uint32_t state;
  uint32_t flags;
  int32_t pid;
  int32_t tid;
  struct pm_regs_x86_64 regs;
};

struct pm_info
{
  uint64_t magic;
  uint32_t abi_version;
  uint32_t size;
  uint32_t arch;
  uint32_t kind;
  uint32_t code;
  uint32_t cpu;
  uint64_t param[4];
  uint64_t time_ns;
  uint32_t nested;
  uint32_t line;
  char build_uuid[40];
  char build_time[32];
  char kernel_version[16];
  char file[96];
  char func[64];
  char message[256];
  uint32_t cpu_count;
  uint32_t cpu_stride;
  struct pm_cpu cpus[];
};

#define PM_CODE(subsystem, reason) (((uint32_t)(subsystem) << 16) | (uint32_t)(reason))
#define PM_CODE_SUBSYSTEM(code) ((uint32_t)(code) >> 16)
#define PM_CODE_REASON(code) ((uint32_t)(code) & 0xFFFFU)
