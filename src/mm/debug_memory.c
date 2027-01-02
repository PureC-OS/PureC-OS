// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 */
#include <mm/kmalloc.h>
#include <mm/pmm.h>
#include <mm/slab.h>
#include <mm/vmm.h>
#include <kernel/diagnostics/ksym.h>
#include <kernel/klog.h>
#include <lib/string.h>
#include <mm/debug_memory.h>
#include <mm/debug_page.h>
#include <mm/debug_stack.h>
#include <mm/page.h>
#include <uapi/fs/fs_types.h>

#define KERNEL_HALF 0xFFFF800000000000ULL
#define RUN_ORDERS 24U

static void show_types(struct seq_out *out) {
  uint64_t counts[PAGE_TYPES] = {0};
  uint64_t shared = 0;
  for (uint64_t frame = 0; frame < page_map_count; frame++) {
    uint32_t type = page_map[frame].type;
    if (type < PAGE_TYPES)
      counts[type]++;
    shared += page_map[frame].references != 0;
  }
  seq_printf(out, "Pages by use:\n");
  for (uint32_t type = 0; type < PAGE_TYPES; type++)
    if (counts[type])
      seq_printf(out, "  %-12s %10llu pages %10llu KiB\n", page_type_name(type),
                 (unsigned long long)counts[type],
                 (unsigned long long)counts[type] * PMM_PAGE_SIZE / 1024);
  seq_printf(out, "  %-12s %10llu pages\n", "shared", (unsigned long long)shared);
}

static void show_runs(struct seq_out *out) {
  uint64_t runs[RUN_ORDERS];
  pmm_free_runs(runs, RUN_ORDERS);
  seq_printf(out, "\nFree runs, at least N pages long:\n");
  for (uint32_t order = 0; order < RUN_ORDERS; order++)
    if (runs[order])
      seq_printf(out, "  %8llu: %llu\n", 1ULL << order,
                 (unsigned long long)runs[order]);
}

static void show(struct seq_out *out) {
  uint64_t low, min, high;
  pmm_watermarks(&min, &low, &high);
  seq_printf(out, "managed:        %llu KiB\n",
             (unsigned long long)pmm_total_bytes() / 1024);
  seq_printf(out, "free:           %llu KiB\n",
             (unsigned long long)pmm_free_bytes() / 1024);
  seq_printf(out, "watermarks:     min %llu, low %llu, high %llu pages\n",
             (unsigned long long)min, (unsigned long long)low,
             (unsigned long long)high);
  seq_printf(out, "heap:           %llu KiB\n",
             (unsigned long long)kmem_pages_used() * PMM_PAGE_SIZE / 1024);
  seq_printf(out, "page map:       %llu frames, %llu bytes each\n",
             (unsigned long long)page_map_count,
             (unsigned long long)sizeof(struct page));
#ifdef CONFIG_DEBUG_STACK
  seq_printf(out, "call stacks:    %llu in %llu KiB\n",
             (unsigned long long)debug_stack_records(),
             (unsigned long long)debug_stack_bytes() / 1024);
#endif
  seq_printf(out, "errors found:   %llu\n",
             (unsigned long long)debug_memory_errors());
#ifdef CONFIG_DEBUG_MEMORY_POKE
  seq_printf(out, "commands:       check, show ADDR, alloc SIZE, page, "
                  "free ADDR, write ADDR BYTE [COUNT]\n\n");
#else
  seq_printf(out, "commands:       check, show ADDR\n\n");
#endif
  show_types(out);
  show_runs(out);
}

static void check(void) {
  struct pmm_audit audit;
  pmm_audit(&audit);
  uint64_t errors = 0;
  if (audit.free_counted != audit.free_recorded) {
    klogf(KLOG_ERROR, "debug_memory: %llu pages are free, the counter says %llu",
          (unsigned long long)audit.free_counted,
          (unsigned long long)audit.free_recorded);
    debug_memory_error("free page counter is wrong", 0);
    errors++;
  }
  if (audit.mismatched) {
    klogf(KLOG_ERROR,
          "debug_memory: bitmap and page map disagree on %llu pages, first 0x%llx",
          (unsigned long long)audit.mismatched,
          (unsigned long long)audit.first_mismatch * PMM_PAGE_SIZE);
    debug_memory_error("bitmap and page map disagree",
                       audit.first_mismatch * PMM_PAGE_SIZE);
    errors++;
  }
  errors += debug_page_check();
  errors += kmem_check();
  klogf(errors ? KLOG_ERROR : KLOG_OK, "debug_memory: check done, %llu errors",
        (unsigned long long)errors);
}

static uint64_t physical_of(uint64_t address) {
  if (address < KERNEL_HALF)
    return address;
  uint64_t physical = pmm_virtual_to_physical(address);
  if (physical && page_of_frame(physical / PMM_PAGE_SIZE))
    return physical;
  return vmm_translate(vmm_kernel_address_space(), address);
}

static void describe(uint64_t address) {
  const char *name;
  uint64_t offset;
  if (ksym_resolve(address, &name, &offset)) {
    klogf(KLOG_INFO, "debug_memory: 0x%llx is %s+0x%llx",
          (unsigned long long)address, name, (unsigned long long)offset);
    return;
  }
  uint64_t physical = physical_of(address);
  uint64_t frame = physical / PMM_PAGE_SIZE;
  struct page *page = physical ? page_of_frame(frame) : 0;
  if (!page) {
    klogf(KLOG_INFO, "debug_memory: 0x%llx is not RAM known to the kernel",
          (unsigned long long)address);
    return;
  }
  klogf(KLOG_INFO, "debug_memory: 0x%llx, physical 0x%llx, %s page, %u extra references",
        (unsigned long long)address, (unsigned long long)physical,
        page_type_name(page->type), page->references);
  const void *pointer = pmm_physical_to_virtual(physical);
  if (!kmem_describe(pointer) && !kmalloc_describe(pointer))
    debug_page_describe(frame);
}

static bool parse_number(const char *text, uint64_t *value) {
  uint32_t base = 10;
  if (text[0] == '0' && (text[1] == 'x' || text[1] == 'X')) {
    base = 16;
    text += 2;
  }
  if (!*text)
    return false;
  *value = 0;
  for (; *text; text++) {
    uint32_t digit = *text >= '0' && *text <= '9'   ? (uint32_t)(*text - '0')
                     : *text >= 'a' && *text <= 'f' ? (uint32_t)(*text - 'a' + 10)
                     : *text >= 'A' && *text <= 'F' ? (uint32_t)(*text - 'A' + 10)
                                                    : 16;
    if (digit >= base || *value > (UINT64_MAX - digit) / base)
      return false;
    *value = *value * base + digit;
  }
  return true;
}

static bool number(const char **cursor, const char *end, uint64_t *value) {
  char word[32];
  return debug_memory_word(cursor, end, word, sizeof(word)) &&
         parse_number(word, value);
}

#ifdef CONFIG_DEBUG_MEMORY_POKE
static bool poke(const char *word, const char *cursor, const char *end) {
  uint64_t address, value, count = 1;
  if (strcmp(word, "page") == 0) {
    uint64_t physical = pmm_allocate_page();
    klogf(KLOG_INFO, "debug_memory: page 0x%llx", (unsigned long long)physical);
    return true;
  }
  if (!number(&cursor, end, &address))
    return false;
  if (strcmp(word, "alloc") == 0) {
    void *pointer = kmalloc(address);
    klogf(KLOG_INFO, "debug_memory: %llu bytes at 0x%llx",
          (unsigned long long)address, (unsigned long long)(uintptr_t)pointer);
    return true;
  }
  if (strcmp(word, "free") == 0) {
    if (address >= KERNEL_HALF)
      kfree((void *)(uintptr_t)address);
    else
      pmm_free_page(address);
    return true;
  }
  if (strcmp(word, "write") != 0 || !number(&cursor, end, &value) || value > 255)
    return false;
  (void)number(&cursor, end, &count);
  uint64_t physical =
      address < KERNEL_HALF ? address : pmm_virtual_to_physical(address);
  if (!physical || !count || count > PMM_PAGE_SIZE ||
      !page_of_frame((physical + count - 1) / PMM_PAGE_SIZE))
    return false;
  memset(pmm_physical_to_virtual(physical), (int)value, count);
  klogf(KLOG_WARN, "debug_memory: wrote %llu bytes of 0x%02llx at 0x%llx",
        (unsigned long long)count, (unsigned long long)value,
        (unsigned long long)address);
  return true;
}
#else
static bool poke(const char *word, const char *cursor, const char *end) {
  (void)word;
  (void)cursor;
  (void)end;
  return false;
}
#endif

static int32_t command(const char *data, uint32_t length) {
  const char *cursor = data;
  const char *end = data + length;
  char word[16];
  uint64_t address;
  if (!debug_memory_word(&cursor, end, word, sizeof(word)))
    return (int32_t)length;
  if (strcmp(word, "check") == 0)
    check();
  else if (strcmp(word, "show") == 0 && number(&cursor, end, &address))
    describe(address);
  else if (!poke(word, cursor, end))
    return FS_ERROR_INVALID;
  return (int32_t)length;
}

static struct proc_dir_entry entry = {
    .name = "debug_memory", .show = show, .write = command, .root_only = true};

void debug_memory_init(void) { proc_dir_add(&proc_mm_dir, &entry); }
