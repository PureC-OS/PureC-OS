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

#define PM_REGION_MAGIC 0x4E4F494745524D50ULL
#define PM_DUMP_MAGIC 0x31504D5544435050ULL

#define PM_OFF_HEADER 0x0ULL
#define PM_OFF_IMAGE 0x1000ULL
#define PM_IMAGE_MAX 0x40000ULL
#define PM_OFF_STACK 0x41000ULL
#define PM_STACK_SIZE 0xF000ULL
#define PM_OFF_TABLES 0x50000ULL
#define PM_TABLES_MAX 0xB0000ULL
#define PM_OFF_INFO 0x100000ULL
#define PM_INFO_MAX 0x100000ULL
#define PM_OFF_DUMP 0x200000ULL

#define PM_FLAG_HALT_AFTER_DUMP 0x1U

struct pm_region_header
{
  uint64_t magic;
  uint32_t abi_version;
  uint32_t header_size;
  uint64_t region_phys;
  uint64_t region_size;
  uint64_t hhdm_offset;
  uint64_t identity_limit;
  uint64_t mini_cr3;
  uint64_t mini_image_size;
  uint32_t mini_image_crc;
  uint32_t flags;
  uint64_t tsc_hz;
  uint32_t reboot_seconds;
  uint32_t reset_space;
  uint64_t reset_addr;
  uint32_t reset_value;
  uint32_t reset_width;
  uint64_t klog_ring_va;
  uint64_t klog_ring_size;
  uint64_t klog_ring_pos;
  uint64_t kernel_cr3;
  uint64_t dump_sequence;
};

enum pm_record_type
{
  PM_REC_INFO = 1,
  PM_REC_STACK = 2,
  PM_REC_MEMORY = 3,
  PM_REC_KLOG = 4,
};

struct pm_dump_header
{
  uint64_t magic;
  uint32_t abi_version;
  uint32_t header_size;
  uint64_t total_size;
  uint32_t record_count;
  uint32_t crc32;
  uint64_t sequence;
};

struct pm_record
{
  uint32_t type;
  uint32_t cpu;
  uint64_t size;
  uint64_t addr;
};

#define PM_RECORD_ALIGN 16ULL

static inline uint64_t pm_record_align(uint64_t offset)
{
  return (offset + PM_RECORD_ALIGN - 1) & ~(PM_RECORD_ALIGN - 1);
}

static inline const struct pm_record *pm_dump_record(const struct pm_dump_header *dh, uint64_t *offset)
{
  uint64_t at = pm_record_align(*offset ? *offset : sizeof(*dh));
  if (at + sizeof(struct pm_record) > dh->total_size)
    return 0;
  const struct pm_record *r = (const struct pm_record *)((const uint8_t *)dh + at);
  if (r->size > dh->total_size - at - sizeof(*r))
    return 0;
  *offset = at + sizeof(*r) + r->size;
  return r;
}

static inline uint32_t pm_crc32(uint32_t crc, const void *data, uint64_t len)
{
  const uint8_t *p = (const uint8_t *)data;
  crc = ~crc;
  while (len--)
  {
    crc ^= *p++;
    for (int k = 0; k < 8; k++)
      crc = (crc >> 1) ^ (0xEDB88320U & (0U - (crc & 1U)));
  }
  return ~crc;
}
