// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 */
#include <mm/pmm.h>
#include <arch/arch.h>
#include <kernel/diagnostics/ksym.h>
#include <kernel/klog.h>
#include <kernel/process/scheduler.h>
#include <kernel/sync/spinlock.h>
#include <lib/string.h>
#include <mm/debug_stack.h>
#include <mm/page.h>

#define STACK_HASH_BITS 12U
#define STACK_HASH_SIZE (1U << STACK_HASH_BITS)
#define STACK_CHUNK_PAGES 4ULL
#define KERNEL_HALF 0xFFFF800000000000ULL

static struct stack_record *buckets[STACK_HASH_SIZE];
static struct stack_record *records;
static spinlock_t lock = SPINLOCK_INIT;
static uint8_t *chunk;
static uint64_t chunk_left;
static uint64_t bytes_total;
static uint64_t records_total;

static bool frame_readable(uint64_t address, uint64_t start) {
  if ((address & 7) || address < start ||
      address - start >= SCHEDULER_STACK_SIZE - 16)
    return false;
  uint64_t physical = pmm_virtual_to_physical(address + 8);
  return !physical || page_of_frame(physical / PMM_PAGE_SIZE) != 0;
}

static uint32_t walk(uint64_t *frames) {
  uint64_t start = arch_get_fp();
  uint64_t frame = start;
  uint32_t depth = 0;
  while (depth < CONFIG_DEBUG_STACK_DEPTH && frame_readable(frame, start)) {
    const uint64_t *pair = (const uint64_t *)(uintptr_t)frame;
    uint64_t next = pair[0];
    if (pair[1] < KERNEL_HALF)
      break;
    frames[depth++] = pair[1];
    if (next <= frame)
      break;
    frame = next;
  }
  return depth;
}

static uint32_t hash_frames(const uint64_t *frames, uint32_t depth) {
  uint64_t hash = depth;
  for (uint32_t index = 0; index < depth; index++)
    hash = (hash ^ frames[index]) * 0x9E3779B97F4A7C15ULL;
  return (uint32_t)(hash >> 32);
}

static struct stack_record *find(const uint64_t *frames, uint32_t depth,
                                 uint32_t hash) {
  struct stack_record *record =
      __atomic_load_n(&buckets[hash >> (32 - STACK_HASH_BITS)], __ATOMIC_ACQUIRE);
  for (; record; record = record->chain)
    if (record->hash == hash && record->depth == depth &&
        memcmp(record->frames, frames, depth * sizeof(*frames)) == 0)
      return record;
  return 0;
}

static struct stack_record *record_new_locked(uint32_t depth) {
  uint64_t size = sizeof(struct stack_record) + depth * sizeof(uint64_t);
  if (chunk_left < size) {
    uint64_t physical = pmm_allocate_debug(STACK_CHUNK_PAGES);
    if (!physical)
      return 0;
    chunk = pmm_physical_to_virtual(physical);
    chunk_left = STACK_CHUNK_PAGES * PMM_PAGE_SIZE;
    __atomic_fetch_add(&bytes_total, chunk_left, __ATOMIC_RELAXED);
  }
  struct stack_record *record = (struct stack_record *)chunk;
  chunk += size;
  chunk_left -= size;
  return record;
}

__attribute__((noinline)) struct stack_record *debug_stack_save(void) {
  uint64_t frames[CONFIG_DEBUG_STACK_DEPTH];
  uint32_t depth = walk(frames);
  uint32_t hash = hash_frames(frames, depth);
  struct stack_record *record = find(frames, depth, hash);
  if (record)
    return record;
  uint64_t flags = spin_lock_irqsave(&lock);
  record = find(frames, depth, hash);
  bool fresh = !record;
  if (fresh)
    record = record_new_locked(depth);
  if (fresh && record) {
    struct stack_record **bucket = &buckets[hash >> (32 - STACK_HASH_BITS)];
    record->hash = hash;
    record->depth = depth;
    memcpy(record->frames, frames, depth * sizeof(*frames));
    record->chain = *bucket;
    record->next = records;
    __atomic_store_n(bucket, record, __ATOMIC_RELEASE);
    __atomic_store_n(&records, record, __ATOMIC_RELEASE);
    __atomic_fetch_add(&records_total, 1, __ATOMIC_RELAXED);
  }
  spin_unlock_irqrestore(&lock, flags);
  return record;
}

struct stack_record *debug_stack_first(void) {
  return __atomic_load_n(&records, __ATOMIC_ACQUIRE);
}

struct stack_record *debug_stack_next(const struct stack_record *record) {
  return record->next;
}

uint64_t debug_stack_bytes(void) {
  return __atomic_load_n(&bytes_total, __ATOMIC_RELAXED);
}

uint64_t debug_stack_records(void) {
  return __atomic_load_n(&records_total, __ATOMIC_RELAXED);
}

static const char *symbol(uint64_t address, uint64_t *offset) {
  const char *name = 0;
  *offset = 0;
  return ksym_resolve(address, &name, offset) ? name : "module";
}

void debug_stack_log(const char *title, const struct stack_record *record) {
  if (!record) {
    klogf(KLOG_INFO, "  %s: unknown", title);
    return;
  }
  klogf(KLOG_INFO, "  %s:", title);
  for (uint32_t index = 0; index < record->depth; index++) {
    uint64_t offset;
    const char *name = symbol(record->frames[index], &offset);
    klogf(KLOG_INFO, "    0x%llx %s+0x%llx",
          (unsigned long long)record->frames[index], name,
          (unsigned long long)offset);
  }
}

void debug_stack_show(struct seq_out *out, const struct stack_record *record) {
  for (uint32_t index = 0; index < record->depth; index++) {
    uint64_t offset;
    const char *name = symbol(record->frames[index], &offset);
    seq_printf(out, "    0x%llx %s+0x%llx\n",
               (unsigned long long)record->frames[index], name,
               (unsigned long long)offset);
  }
}

static bool heavier(uint64_t weight, const struct stack_record *record,
                    uint64_t than, const struct stack_record *other) {
  return weight > than || (weight == than && record > other);
}

void debug_stack_show_top(struct seq_out *out,
                          uint64_t (*weight)(const struct stack_record *record),
                          void (*head)(struct seq_out *out,
                                       const struct stack_record *record)) {
  const struct stack_record *last = 0;
  uint64_t limit = UINT64_MAX;
  for (uint32_t shown = 0; shown < CONFIG_DEBUG_STACK_TOP; shown++) {
    const struct stack_record *best = 0;
    uint64_t best_weight = 0;
    for (const struct stack_record *record = debug_stack_first(); record;
         record = record->next) {
      uint64_t value = weight(record);
      if (!value || (last && !heavier(limit, last, value, record)))
        continue;
      if (!best || heavier(value, record, best_weight, best)) {
        best = record;
        best_weight = value;
      }
    }
    if (!best)
      return;
    head(out, best);
    debug_stack_show(out, best);
    last = best;
    limit = best_weight;
  }
}
