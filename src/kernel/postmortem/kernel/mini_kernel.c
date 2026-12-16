#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "../pm_abi.h"

#define PAGE 4096ULL
#define PHYS_MASK 0x000FFFFFFFFFF000ULL
#define STACK_WINDOW (64ULL * 1024ULL)
#define CODE_WINDOW 2048ULL
#define KLOG_TAIL (1024ULL * 1024ULL)
#define PM_RESET_NONE 0xFFFFFFFFU

void kebugcheck_main(uint64_t region_phys);

static struct pm_region_header *hdr;
static uint8_t *dump_cur;
static uint8_t *dump_end;
static uint32_t rec_count;

void *memcpy(void *dst, const void *src, size_t n)
{
  uint8_t *d = (uint8_t *)dst;
  const uint8_t *s = (const uint8_t *)src;
  while (n--)
    *d++ = *s++;
  return dst;
}

void *memset(void *dst, int c, size_t n)
{
  uint8_t *d = (uint8_t *)dst;
  while (n--)
    *d++ = (uint8_t)c;
  return dst;
}

static inline void outb(uint16_t port, uint8_t v)
{
  __asm__ volatile("outb %0, %1" ::"a"(v), "Nd"(port));
}

static inline void outw(uint16_t port, uint16_t v)
{
  __asm__ volatile("outw %0, %1" ::"a"(v), "Nd"(port));
}

static inline void outl(uint16_t port, uint32_t v)
{
  __asm__ volatile("outl %0, %1" ::"a"(v), "Nd"(port));
}

static inline uint8_t inb(uint16_t port)
{
  uint8_t v;
  __asm__ volatile("inb %1, %0" : "=a"(v) : "Nd"(port));
  return v;
}

static inline uint64_t rdtsc(void)
{
  uint32_t lo, hi;
  __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi));
  return ((uint64_t)hi << 32) | lo;
}

static void serial_putc(char c)
{
  for (uint32_t i = 0; i < 100000 && !(inb(0x3FD) & 0x20); i++)
    __asm__ volatile("pause");
  outb(0x3F8, (uint8_t)c);
}

static void serial_puts(const char *s)
{
  for (; *s; s++)
  {
    if (*s == '\n')
      serial_putc('\r');
    serial_putc(*s);
  }
}

static void serial_hex(uint64_t v)
{
  static const char digits[] = "0123456789ABCDEF";
  serial_puts("0x");
  for (int shift = 60; shift >= 0; shift -= 4)
    serial_putc(digits[(v >> shift) & 0xF]);
}

static uint64_t tsc_hz(void)
{
  return hdr && hdr->tsc_hz ? hdr->tsc_hz : 2000000000ULL;
}

static void delay_ms(uint64_t ms)
{
  uint64_t deadline = rdtsc() + tsc_hz() / 1000ULL * ms;
  while ((int64_t)(rdtsc() - deadline) < 0)
    __asm__ volatile("pause");
}

static bool phys_ok(uint64_t pa, uint64_t len)
{
  return pa + len >= pa && pa + len <= hdr->identity_limit;
}

static bool virt_to_phys(uint64_t cr3, uint64_t va, uint64_t *pa)
{
  static const uint8_t shifts[4] = {39, 30, 21, 12};
  if (va >= hdr->hhdm_offset && va - hdr->hhdm_offset < hdr->identity_limit)
  {
    *pa = va - hdr->hhdm_offset;
    return true;
  }
  uint64_t table = cr3 & PHYS_MASK;
  for (int level = 0; level < 4; level++)
  {
    if (!phys_ok(table, PAGE))
      return false;
    uint64_t e = ((volatile uint64_t *)(uintptr_t)table)[(va >> shifts[level]) & 511];
    if (!(e & 1))
      return false;
    if ((level == 1 || level == 2) && (e & 0x80))
    {
      uint64_t size = 1ULL << shifts[level];
      *pa = (e & PHYS_MASK & ~(size - 1)) + (va & (size - 1));
      return true;
    }
    table = e & PHYS_MASK;
  }
  *pa = table + (va & (PAGE - 1));
  return true;
}

static uint64_t read_virt(uint64_t cr3, uint64_t va, uint8_t *dst, uint64_t len)
{
  uint64_t done = 0;
  while (done < len)
  {
    uint64_t cur = va + done;
    uint64_t chunk = PAGE - (cur & (PAGE - 1));
    if (chunk > len - done)
      chunk = len - done;
    uint64_t pa;
    if (!virt_to_phys(cr3, cur, &pa) || !phys_ok(pa, chunk))
      break;
    memcpy(dst + done, (const void *)(uintptr_t)pa, chunk);
    done += chunk;
  }
  return done;
}

static uint64_t room(void)
{
  return dump_cur < dump_end ? (uint64_t)(dump_end - dump_cur) : 0;
}

static struct pm_record *rec_begin(uint32_t type, uint32_t cpu, uint64_t addr)
{
  dump_cur = (uint8_t *)(uintptr_t)pm_record_align((uint64_t)(uintptr_t)dump_cur);
  if (room() < sizeof(struct pm_record))
    return 0;
  struct pm_record *r = (struct pm_record *)dump_cur;
  r->type = type;
  r->cpu = cpu;
  r->size = 0;
  r->addr = addr;
  dump_cur += sizeof(*r);
  return r;
}

static void rec_end(struct pm_record *r)
{
  r->size = (uint64_t)(dump_cur - (uint8_t *)(r + 1));
  rec_count++;
}

static void save_virt(uint32_t type, uint32_t cpu, uint64_t cr3, uint64_t va, uint64_t len)
{
  struct pm_record *r = rec_begin(type, cpu, va);
  if (!r)
    return;
  if (len > room())
    len = room();
  dump_cur += read_virt(cr3, va, dump_cur, len);
  rec_end(r);
}

static const struct pm_cpu *info_cpu(const struct pm_info *pm, uint32_t i)
{
  return (const struct pm_cpu *)((const uint8_t *)pm->cpus + (uint64_t)i * pm->cpu_stride);
}

static void save_info(const struct pm_info *pm)
{
  struct pm_record *r = rec_begin(PM_REC_INFO, pm->cpu, 0);
  if (!r || room() < pm->size)
    return;
  memcpy(dump_cur, pm, pm->size);
  dump_cur += pm->size;
  rec_end(r);
}

static void save_cpus(const struct pm_info *pm)
{
  for (uint32_t i = 0; i < pm->cpu_count; i++)
  {
    const struct pm_cpu *c = info_cpu(pm, i);
    if (c->state != PM_CPU_PANICKED && c->state != PM_CPU_PARKED)
      continue;
    if (!(c->flags & PM_REGS_VALID) || (c->flags & PM_REGS_USER_MODE))
      continue;
    save_virt(PM_REC_STACK, c->logical_id, c->regs.cr3, c->regs.rsp, STACK_WINDOW);
  }
  if (pm->cpu >= pm->cpu_count)
    return;
  const struct pm_cpu *me = info_cpu(pm, pm->cpu);
  if (me->regs.rip >= CODE_WINDOW / 2)
    save_virt(PM_REC_MEMORY, pm->cpu, me->regs.cr3, me->regs.rip - CODE_WINDOW / 2, CODE_WINDOW);
  if (me->regs.vector == 14 || me->regs.vector == 8)
    save_virt(PM_REC_MEMORY, pm->cpu, me->regs.cr3, me->regs.cr2 & ~(PAGE - 1), PAGE);
}

static void save_klog(void)
{
  uint64_t size = hdr->klog_ring_size, pos = hdr->klog_ring_pos;
  if (!size || !hdr->klog_ring_va)
    return;
  uint64_t tail = KLOG_TAIL;
  if (tail > size)
    tail = size;
  if (tail > pos)
    tail = pos;
  struct pm_record *r = rec_begin(PM_REC_KLOG, 0, pos - tail);
  if (!r)
    return;
  for (uint64_t off = pos - tail; off < pos && room();)
  {
    uint64_t idx = off % size;
    uint64_t chunk = size - idx;
    if (chunk > pos - off)
      chunk = pos - off;
    if (chunk > room())
      chunk = room();
    uint64_t got = read_virt(hdr->kernel_cr3, hdr->klog_ring_va + idx, dump_cur, chunk);
    dump_cur += got;
    off += chunk;
    if (got != chunk)
      break;
  }
  rec_end(r);
}

static __attribute__((noreturn)) void machine_reset(void)
{
  serial_puts("kebugcheck: resetting\n");
  if (hdr->reset_space == 1)
  {
    uint16_t port = (uint16_t)hdr->reset_addr;
    if (hdr->reset_width <= 8)
      outb(port, (uint8_t)hdr->reset_value);
    else if (hdr->reset_width <= 16)
      outw(port, (uint16_t)hdr->reset_value);
    else
      outl(port, hdr->reset_value);
    delay_ms(500);
  }
  else if (hdr->reset_space == 0 && hdr->reset_addr && phys_ok(hdr->reset_addr, 4))
  {
    volatile uint8_t *reg = (volatile uint8_t *)(uintptr_t)hdr->reset_addr;
    *reg = (uint8_t)hdr->reset_value;
    delay_ms(500);
  }
  for (int i = 0; i < 10; i++)
  {
    if (!(inb(0x64) & 0x02))
    {
      outb(0x64, 0xFE);
      delay_ms(100);
    }
  }
  outb(0xCF9, 0x02);
  delay_ms(100);
  outb(0xCF9, 0x06);
  delay_ms(100);
  serial_puts("kebugcheck: reset failed, triple fault\n");
  __asm__ volatile("int3");
  for (;;)
    __asm__ volatile("cli; hlt");
}

void kebugcheck_main(uint64_t region_phys)
{
  hdr = (struct pm_region_header *)(uintptr_t)region_phys;
  serial_puts("\nkebugcheck: mini kernel up, region ");
  serial_hex(region_phys);
  serial_puts("\n");
  if (hdr->magic != PM_REGION_MAGIC || hdr->abi_version != PM_ABI_VERSION)
  {
    serial_puts("kebugcheck: bad region header, no dump\n");
    machine_reset();
  }

  struct pm_dump_header *dh = (struct pm_dump_header *)(uintptr_t)(region_phys + PM_OFF_DUMP);
  dh->magic = 0;
  __asm__ volatile("" ::: "memory");
  dump_cur = (uint8_t *)(dh + 1);
  dump_end = (uint8_t *)(uintptr_t)(region_phys + hdr->region_size);
  rec_count = 0;

  const struct pm_info *pm = (const struct pm_info *)(uintptr_t)(region_phys + PM_OFF_INFO);
  if (pm->magic == PM_INFO_MAGIC && pm->abi_version == PM_ABI_VERSION &&
      pm->size >= sizeof(*pm) && pm->size <= PM_INFO_MAX &&
      pm->cpu_stride == sizeof(struct pm_cpu))
  {
    save_info(pm);
    save_cpus(pm);
  }
  else
    serial_puts("kebugcheck: bugcheck info missing\n");
  save_klog();

  uint64_t payload = (uint64_t)(dump_cur - (uint8_t *)(dh + 1));
  dh->abi_version = PM_ABI_VERSION;
  dh->header_size = sizeof(*dh);
  dh->total_size = sizeof(*dh) + payload;
  dh->record_count = rec_count;
  dh->crc32 = pm_crc32(0, dh + 1, payload);
  dh->sequence = ++hdr->dump_sequence;
  __asm__ volatile("" ::: "memory");
  dh->magic = PM_DUMP_MAGIC;
  __asm__ volatile("wbinvd" ::: "memory");

  serial_puts("kebugcheck: dump saved, bytes=");
  serial_hex(dh->total_size);
  serial_puts(" records=");
  serial_hex(rec_count);
  serial_puts("\n");

  if (hdr->flags & PM_FLAG_HALT_AFTER_DUMP)
  {
    serial_puts("kebugcheck: halted\n");
    for (;;)
      __asm__ volatile("cli; hlt");
  }
  delay_ms((uint64_t)hdr->reboot_seconds * 1000ULL);
  machine_reset();
}
