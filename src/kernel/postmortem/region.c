#include <arch/arch.h>
#include <acpi/acpi.h>
#include "region.h"
#include "bugcheck_codes.h"
#include "../../arch/x86_64/boot/limine.h"
#include "../../drivers/interrupts/timer.h"
#include "../../lib/string.h"
#include "../../mm/pmm.h"
#include "../../mm/vmm.h"
#include "../diagnostics/klog.h"

#ifndef PM_REGION_BASE
#define PM_REGION_BASE 0x4000000ULL
#endif
#ifndef PM_REGION_SIZE
#define PM_REGION_SIZE 0x2000000ULL
#endif

#define GIB (1ULL << 30)
#define PM_RESET_NONE 0xFFFFFFFFU

extern const uint8_t pm_mini_image_start[];
extern const uint8_t pm_mini_image_end[];
extern void pm_trampoline(uint64_t region_phys, uint64_t cr3, uint64_t stack_top,
                          uint64_t entry_phys);

static bool reserved;
static bool ready;
static uint64_t hhdm;
static uint64_t max_phys;
static uint8_t *region;
static const struct pm_dump_header *last_dump;

static struct pm_region_header *header(void)
{
  return (struct pm_region_header *)region;
}

void pm_region_reserve(const struct limine_memmap_response *memmap, uint64_t hhdm_offset)
{
  hhdm = hhdm_offset;
  if (!memmap || !hhdm_offset)
    return;
  bool covered = false;
  uint64_t base = PM_REGION_BASE, end = PM_REGION_BASE + PM_REGION_SIZE;
  for (uint64_t i = 0; i < memmap->entry_count; i++)
  {
    const struct limine_memmap_entry *e = memmap->entries[i];
    if (!e)
      continue;
    uint64_t e_end = e->base + e->length;
    if (e_end > max_phys)
      max_phys = e_end;
    if (e->type == LIMINE_MEMMAP_USABLE && e->base <= base && end <= e_end)
      covered = true;
  }
  if (!covered)
  {
    klogf(KLOG_WARN, "postmortem: region 0x%llx-0x%llx is not usable RAM, crash dumps disabled",
          (unsigned long long)base, (unsigned long long)end);
    return;
  }
  pmm_exclude_range(base, PM_REGION_SIZE);
  reserved = true;
}

static bool build_tables(struct pm_region_header *h)
{
  if (hhdm & ((1ULL << 39) - 1))
  {
    klogf(KLOG_WARN, "postmortem: HHDM 0x%llx is not 512 GiB aligned, crash dumps disabled",
          (unsigned long long)hhdm);
    return false;
  }
  uint64_t limit = max_phys < 4 * GIB ? 4 * GIB : max_phys;
  limit = (limit + GIB - 1) & ~(GIB - 1);
  uint64_t pd_count = limit / GIB;
  uint64_t pd_max = PM_TABLES_MAX / 4096 - 5;
  if (pd_count > pd_max)
  {
    pd_count = pd_max;
    limit = pd_count * GIB;
    klogf(KLOG_WARN, "postmortem: only the first %llu GiB are reachable from the dump kernel",
          (unsigned long long)pd_count);
  }
  uint64_t tables_phys = PM_REGION_BASE + PM_OFF_TABLES;
  uint64_t *pml4 = (uint64_t *)(region + PM_OFF_TABLES);
  uint64_t *pdpt = pml4 + 512;
  uint64_t *pds = pdpt + 512;
  memset(pml4, 0, (2 + pd_count) * 4096);
  pml4[0] = (tables_phys + 4096) | 3;
  pml4[(hhdm >> 39) & 511] = (tables_phys + 4096) | 3;
  for (uint64_t g = 0; g < pd_count; g++)
  {
    pdpt[g] = (tables_phys + (2 + g) * 4096) | 3;
    for (uint64_t i = 0; i < 512; i++)
    {
      uint64_t pa = g * GIB + i * (2ULL << 20);
      uint64_t flags = 0x83;
      if (pa >= 3 * GIB && pa < 4 * GIB)
        flags |= 0x18;
      pds[g * 512 + i] = pa | flags;
    }
  }
  uint64_t tva = (uint64_t)(uintptr_t)pm_trampoline;
  uint64_t tpa = vmm_translate(arch_read_cr3(), tva);
  if (!tpa || (tva & 0xFFF))
  {
    klog(KLOG_WARN, "postmortem: trampoline page is not mapped, crash dumps disabled");
    return false;
  }
  uint64_t *tr_pdpt = pds + pd_count * 512;
  uint64_t *tr_pd = tr_pdpt + 512;
  uint64_t *tr_pt = tr_pd + 512;
  uint64_t tr_phys = tables_phys + (2 + pd_count) * 4096;
  if (((tva >> 39) & 511) == 0 || ((tva >> 39) & 511) == ((hhdm >> 39) & 511))
  {
    klog(KLOG_WARN, "postmortem: trampoline collides with the identity map, crash dumps disabled");
    return false;
  }
  memset(tr_pdpt, 0, 3 * 4096);
  pml4[(tva >> 39) & 511] = tr_phys | 3;
  tr_pdpt[(tva >> 30) & 511] = (tr_phys + 4096) | 3;
  tr_pd[(tva >> 21) & 511] = (tr_phys + 2 * 4096) | 3;
  tr_pt[(tva >> 12) & 511] = (tpa & ~0xFFFULL) | 1;
  h->identity_limit = limit;
  h->mini_cr3 = tables_phys;
  return true;
}

static void check_last_dump(void)
{
  const struct pm_dump_header *dh = (const struct pm_dump_header *)(region + PM_OFF_DUMP);
  const struct pm_region_header *h = (const struct pm_region_header *)region;
  klogf(KLOG_INFO, "postmortem: previous region magic=0x%llx seq=%llu, dump magic=0x%llx size=%llu records=%u",
        (unsigned long long)h->magic, (unsigned long long)h->dump_sequence,
        (unsigned long long)dh->magic, (unsigned long long)dh->total_size,
        (unsigned int)dh->record_count);
  if (dh->magic != PM_DUMP_MAGIC || dh->abi_version != PM_ABI_VERSION ||
      dh->header_size != sizeof(*dh) || dh->total_size < sizeof(*dh) ||
      dh->total_size > PM_REGION_SIZE - PM_OFF_DUMP)
    return;
  uint64_t payload = dh->total_size - sizeof(*dh);
  if (pm_crc32(0, dh + 1, payload) != dh->crc32)
  {
    klog(KLOG_WARN, "postmortem: crash dump from previous boot is damaged (CRC mismatch)");
    return;
  }
  last_dump = dh;
  uint64_t offset = 0;
  const struct pm_record *r = pm_dump_record(dh, &offset);
  if (r && r->type == PM_REC_INFO && r->size >= sizeof(struct pm_info))
  {
    const struct pm_info *pm = (const struct pm_info *)(r + 1);
    klogf(KLOG_WARN, "postmortem: crash dump #%llu from previous boot: STOP 0x%08x %s (%s), %llu bytes",
          (unsigned long long)dh->sequence, (unsigned int)pm->code, bugcheck_code_name(pm->code),
          pm->message, (unsigned long long)dh->total_size);
  }
  else
    klogf(KLOG_WARN, "postmortem: crash dump #%llu from previous boot, %llu bytes",
          (unsigned long long)dh->sequence, (unsigned long long)dh->total_size);
}

void pm_region_init(void)
{
  if (!reserved)
    return;
  region = (uint8_t *)(uintptr_t)(hhdm + PM_REGION_BASE);
  struct pm_region_header *h = header();
  uint64_t sequence = h->magic == PM_REGION_MAGIC ? h->dump_sequence : 0;
  check_last_dump();

  uint64_t image_size = (uint64_t)(pm_mini_image_end - pm_mini_image_start);
  if (!image_size || image_size > PM_IMAGE_MAX)
  {
    klogf(KLOG_ERROR, "postmortem: dump kernel image has bad size %llu", (unsigned long long)image_size);
    return;
  }
  memset(h, 0, sizeof(*h));
  if (!build_tables(h))
    return;
  memset(region + PM_OFF_IMAGE, 0, PM_IMAGE_MAX);
  memcpy(region + PM_OFF_IMAGE, pm_mini_image_start, image_size);

  h->abi_version = PM_ABI_VERSION;
  h->header_size = sizeof(*h);
  h->region_phys = PM_REGION_BASE;
  h->region_size = PM_REGION_SIZE;
  h->hhdm_offset = hhdm;
  h->mini_image_size = image_size;
  h->mini_image_crc = pm_crc32(0, region + PM_OFF_IMAGE, image_size);
  h->reset_space = PM_RESET_NONE;
  h->dump_sequence = sequence;
  h->magic = PM_REGION_MAGIC;
  ready = true;
  klogf(KLOG_OK, "postmortem: dump kernel %llu bytes at 0x%llx, region %llu MiB, reach %llu GiB",
        (unsigned long long)image_size, (unsigned long long)(PM_REGION_BASE + PM_OFF_IMAGE),
        (unsigned long long)(PM_REGION_SIZE >> 20), (unsigned long long)(h->identity_limit / GIB));
}

bool pm_region_ready(void)
{
  return ready;
}

struct pm_info *pm_region_info(uint32_t *capacity)
{
  if (!ready)
    return 0;
  *capacity = (uint32_t)PM_INFO_MAX;
  return (struct pm_info *)(region + PM_OFF_INFO);
}

bool pm_region_enter(uint32_t reboot_seconds)
{
  if (!ready)
    return false;
  struct pm_region_header *h = header();
  if (h->magic != PM_REGION_MAGIC ||
      pm_crc32(0, region + PM_OFF_IMAGE, h->mini_image_size) != h->mini_image_crc)
    return false;
  klog_ring_info(&h->klog_ring_va, &h->klog_ring_size, &h->klog_ring_pos);
  h->kernel_cr3 = arch_read_cr3();
  h->tsc_hz = timer_tsc_hz();
  if (!h->tsc_hz)
    h->tsc_hz = arch_cpuid_tsc_hz();
  h->reboot_seconds = reboot_seconds;
  h->flags = reboot_seconds ? 0 : PM_FLAG_HALT_AFTER_DUMP;
  if (!acpi_reset_register(&h->reset_space, &h->reset_addr, &h->reset_value, &h->reset_width))
    h->reset_space = PM_RESET_NONE;

  pm_trampoline(PM_REGION_BASE, h->mini_cr3, PM_REGION_BASE + PM_OFF_STACK + PM_STACK_SIZE,
                     PM_REGION_BASE + PM_OFF_IMAGE);
  return false;
}

const struct pm_dump_header *pm_region_last_dump(void)
{
  return last_dump;
}

void pm_region_clear_dump(void)
{
  if (!region)
    return;
  ((struct pm_dump_header *)(region + PM_OFF_DUMP))->magic = 0;
  last_dump = 0;
}
