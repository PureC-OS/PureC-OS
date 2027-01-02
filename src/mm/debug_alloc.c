// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 */
#include <mm/slab.h>
#include <kernel/klog.h>
#include <lib/string.h>
#include <mm/debug_alloc.h>
#include <mm/debug_memory.h>
#include <mm/debug_stack.h>
#include <uapi/fs/fs_types.h>

#define ZONE_BYTES 16ULL
#define ZONE_BYTE 0xBB
#define FREED_BYTE 0x6B
#define FRESH_BYTE 0x5A
#define STATE_FREE 0x46524545U
#define STATE_USED 0x55534544U
#define LINK_BYTES 16ULL

static bool enabled;
static uint64_t allocations;
static uint64_t frees;
static uint64_t found[ALLOC_WRITE_AFTER_FREE + 1];
static uint64_t bad_pointers;

static const char *const fault_names[] = {
    [ALLOC_OK] = "fine",
    [ALLOC_DOUBLE_FREE] = "double free",
    [ALLOC_TRACK_DAMAGED] = "object history overwritten",
    [ALLOC_WRITE_BEFORE] = "write before the object",
    [ALLOC_WRITE_PAST] = "write past the object",
    [ALLOC_WRITE_AFTER_FREE] = "write after free"};

static uint64_t align_up(uint64_t value, uint64_t align) {
  return (value + align - 1) & ~(align - 1);
}

bool debug_alloc_enabled(void) { return enabled; }

uint64_t debug_alloc_layout(struct alloc_layout *layout, uint64_t size,
                            uint64_t align) {
  if (!enabled) {
    size = align_up(size, align);
    layout->left = 0;
    layout->size = (uint32_t)size;
    layout->track = 0;
    layout->link = 0;
    return size;
  }
  layout->left = (uint32_t)align_up(ZONE_BYTES, align);
  layout->size = (uint32_t)size;
  layout->track = (uint32_t)align_up(layout->left + size + ZONE_BYTES, 8);
  layout->link = layout->track + (uint32_t)sizeof(struct alloc_track);
  return align_up(layout->link + LINK_BYTES, align);
}

struct stack_record *debug_alloc_stack(void) {
  return enabled ? debug_stack_save() : 0;
}

static struct alloc_track *track_of(const struct alloc_layout *layout,
                                    const void *base) {
  return (struct alloc_track *)((uintptr_t)base + layout->track);
}

static bool scan(const uint8_t *object, int64_t begin, int64_t end,
                 uint8_t expected, enum alloc_fault_kind kind,
                 struct alloc_fault *fault) {
  uint64_t bytes = 0;
  for (int64_t offset = begin; offset < end; offset++) {
    if (object[offset] == expected)
      continue;
    if (!bytes++) {
      fault->offset = offset;
      fault->found = object[offset];
    }
  }
  if (!bytes)
    return true;
  fault->kind = kind;
  fault->bytes = bytes;
  return false;
}

static void fill(const struct alloc_layout *layout, void *base,
                 uint64_t requested, uint8_t body) {
  uint8_t *object = (uint8_t *)base + layout->left;
  memset(base, ZONE_BYTE, layout->left);
  memset(object, body, requested);
  memset(object + requested, ZONE_BYTE,
         layout->track - layout->left - requested);
}

static void fill_freed(const struct alloc_layout *layout, void *base) {
  fill(layout, base, layout->size, FREED_BYTE);
}

void debug_alloc_prepare(const struct alloc_layout *layout, void *base) {
  if (!enabled)
    return;
  struct alloc_track *track = track_of(layout, base);
  memset(track, 0, sizeof(*track));
  track->state = STATE_FREE;
  fill_freed(layout, base);
}

bool debug_alloc_verify(const struct alloc_layout *layout, void *base,
                        struct alloc_fault *fault) {
  memset(fault, 0, sizeof(*fault));
  if (!enabled)
    return true;
  const struct alloc_track *track = track_of(layout, base);
  const uint8_t *object = (const uint8_t *)base + layout->left;
  fault->track = *track;
  bool used = track->state == STATE_USED;
  if ((!used && track->state != STATE_FREE) || track->requested > layout->size) {
    memset(&fault->track, 0, sizeof(fault->track));
    fault->kind = ALLOC_TRACK_DAMAGED;
    fault->offset = (int64_t)layout->track - layout->left;
    return false;
  }
  int64_t size = used ? track->requested : layout->size;
  int64_t end = (int64_t)layout->track - layout->left;
  return scan(object, -(int64_t)layout->left, 0, ZONE_BYTE, ALLOC_WRITE_BEFORE,
              fault) &&
         (used || scan(object, 0, size, FREED_BYTE, ALLOC_WRITE_AFTER_FREE,
                       fault)) &&
         scan(object, size, end, ZONE_BYTE, ALLOC_WRITE_PAST, fault);
}

static void count_take(struct alloc_track *track, uint64_t size,
                       struct stack_record *stack) {
  track->allocated = stack;
  track->freed = 0;
  track->allocated_ms = debug_memory_now_ms();
  track->allocated_pid = debug_memory_pid();
  track->freed_ms = 0;
  track->freed_pid = 0;
  track->requested = (uint32_t)size;
  track->state = STATE_USED;
  __atomic_fetch_add(&allocations, 1, __ATOMIC_RELAXED);
  if (!stack)
    return;
  __atomic_fetch_add(&stack->objects_live, 1, __ATOMIC_RELAXED);
  __atomic_fetch_add(&stack->bytes_live, size, __ATOMIC_RELAXED);
  __atomic_fetch_add(&stack->allocations, 1, __ATOMIC_RELAXED);
}

static void count_drop(const struct alloc_track *track, uint64_t size) {
  if (!track->allocated)
    return;
  __atomic_fetch_sub(&track->allocated->objects_live, 1, __ATOMIC_RELAXED);
  __atomic_fetch_sub(&track->allocated->bytes_live, size, __ATOMIC_RELAXED);
}

static void count_give(struct alloc_track *track, uint64_t size,
                       struct stack_record *stack) {
  count_drop(track, size);
  track->freed = stack;
  track->freed_ms = debug_memory_now_ms();
  track->freed_pid = debug_memory_pid();
  track->state = STATE_FREE;
  __atomic_fetch_add(&frees, 1, __ATOMIC_RELAXED);
}

bool debug_alloc_take(const struct alloc_layout *layout, void *base,
                      uint64_t requested, struct stack_record *stack,
                      struct alloc_fault *fault) {
  if (!enabled)
    return true;
  bool clean = debug_alloc_verify(layout, base, fault);
  count_take(track_of(layout, base), requested, stack);
  fill(layout, base, requested, FRESH_BYTE);
  return clean;
}

bool debug_alloc_give(const struct alloc_layout *layout, void *base,
                      struct stack_record *stack, struct alloc_fault *fault) {
  if (!enabled)
    return true;
  struct alloc_track *track = track_of(layout, base);
  bool clean = debug_alloc_verify(layout, base, fault);
  if (track->state == STATE_FREE) {
    fault->kind = ALLOC_DOUBLE_FREE;
    return false;
  }
  if (fault->kind == ALLOC_TRACK_DAMAGED)
    memset(track, 0, sizeof(*track));
  count_give(track, track->requested, stack);
  fill_freed(layout, base);
  return clean;
}

void debug_alloc_forget(const struct alloc_layout *layout, void *base) {
  if (!enabled)
    return;
  struct alloc_track *track = track_of(layout, base);
  if (track->state == STATE_USED)
    count_drop(track, track->requested);
}

void debug_alloc_repair(const struct alloc_layout *layout, void *base) {
  if (!enabled)
    return;
  const struct alloc_track *track = track_of(layout, base);
  uint8_t *object = (uint8_t *)base + layout->left;
  if (track->state == STATE_FREE) {
    fill_freed(layout, base);
  } else if (track->state == STATE_USED && track->requested <= layout->size) {
    memset(base, ZONE_BYTE, layout->left);
    memset(object + track->requested, ZONE_BYTE,
           layout->track - layout->left - track->requested);
  }
}

uint64_t debug_alloc_requested(const struct alloc_layout *layout,
                               const void *base) {
  return enabled ? track_of(layout, base)->requested : layout->size;
}

uint64_t debug_alloc_large_tail(void) { return enabled ? ZONE_BYTES : 0; }

void debug_alloc_large_take(struct alloc_track *track, void *data,
                            uint64_t size, uint64_t room) {
  if (!enabled)
    return;
  memset(track, 0, sizeof(*track));
  count_take(track, size, debug_stack_save());
  memset(data, FRESH_BYTE, size);
  memset((uint8_t *)data + size, ZONE_BYTE, room - size);
}

void debug_alloc_large_give(struct alloc_track *track, void *data,
                            uint64_t size, uint64_t room) {
  if (!enabled)
    return;
  struct alloc_fault fault = {.kind = ALLOC_OK, .track = *track};
  if (!scan(data, (int64_t)size, (int64_t)room, ZONE_BYTE, ALLOC_WRITE_PAST,
            &fault))
    debug_alloc_report("large block", data, size, &fault);
  count_give(track, size, debug_stack_save());
}

void debug_alloc_describe(const struct alloc_track *track) {
  klogf(KLOG_INFO, "  %s, requested %u bytes, allocated at %u ms by pid %u",
        track->state == STATE_USED ? "in use" : "free", track->requested,
        track->allocated_ms, track->allocated_pid);
  debug_stack_log("allocated by", track->allocated);
  if (track->state == STATE_USED)
    return;
  klogf(KLOG_INFO, "  freed at %u ms by pid %u", track->freed_ms,
        track->freed_pid);
  debug_stack_log("freed by", track->freed);
}

void debug_alloc_report(const char *cache, const void *object, uint64_t size,
                        const struct alloc_fault *fault) {
  __atomic_fetch_add(&found[fault->kind], 1, __ATOMIC_RELAXED);
  klogf(KLOG_ERROR, "debug_alloc: %s, %s object 0x%llx, size %llu",
        fault_names[fault->kind], cache,
        (unsigned long long)(uintptr_t)object, (unsigned long long)size);
  if (fault->bytes)
    klogf(KLOG_ERROR, "  %llu bytes changed, first at offset %lld is 0x%02x",
          (unsigned long long)fault->bytes, (long long)fault->offset,
          fault->found);
  if (fault->kind == ALLOC_DOUBLE_FREE)
    debug_stack_log("freed again by", debug_stack_save());
  if (fault->track.state)
    debug_alloc_describe(&fault->track);
  debug_memory_error(fault_names[fault->kind], (uint64_t)(uintptr_t)object);
}

void debug_alloc_bad_pointer(const char *what, const char *cache,
                             const void *pointer) {
  __atomic_fetch_add(&bad_pointers, 1, __ATOMIC_RELAXED);
  klogf(KLOG_ERROR, "debug_alloc: %s, %s 0x%llx", what, cache ? cache : "",
        (unsigned long long)(uintptr_t)pointer);
  debug_stack_log("called from", debug_stack_save());
  debug_memory_error(what, (uint64_t)(uintptr_t)pointer);
}

static uint64_t bytes_weight(const struct stack_record *record) {
  return __atomic_load_n(&record->bytes_live, __ATOMIC_RELAXED);
}

static void bytes_head(struct seq_out *out, const struct stack_record *record) {
  seq_printf(out, "%llu bytes in %llu objects, %llu allocations\n",
             (unsigned long long)bytes_weight(record),
             (unsigned long long)record->objects_live,
             (unsigned long long)record->allocations);
}

static void show(struct seq_out *out) {
  seq_printf(out, "state:          %s\n",
             enabled ? "on" : "off, boot with debug_alloc=on");
  seq_printf(out, "allocated:      %llu objects\n", (unsigned long long)allocations);
  seq_printf(out, "freed:          %llu objects\n", (unsigned long long)frees);
  for (uint32_t kind = ALLOC_OK + 1; kind <= ALLOC_WRITE_AFTER_FREE; kind++)
    seq_printf(out, "%s: %llu\n", fault_names[kind],
               (unsigned long long)found[kind]);
  seq_printf(out, "bad pointers: %llu\n", (unsigned long long)bad_pointers);
  seq_printf(out, "commands:       check\n\n");
  seq_printf(out, "Live memory by call stack:\n");
  debug_stack_show_top(out, bytes_weight, bytes_head);
}

static int32_t command(const char *data, uint32_t length) {
  const char *cursor = data;
  char word[16];
  if (!debug_memory_word(&cursor, data + length, word, sizeof(word)))
    return (int32_t)length;
  if (strcmp(word, "check") != 0)
    return FS_ERROR_INVALID;
  uint64_t errors = kmem_check();
  klogf(errors ? KLOG_ERROR : KLOG_OK, "debug_alloc: check done, %llu errors",
        (unsigned long long)errors);
  return (int32_t)length;
}

static struct proc_dir_entry entry = {
    .name = "debug_alloc", .show = show, .write = command, .root_only = true};

void debug_alloc_init(void) {
  proc_dir_add(&proc_mm_dir, &entry);
#ifdef CONFIG_DEBUG_ALLOC_DEFAULT_ON
  bool on = true;
#else
  bool on = false;
#endif
  enabled = debug_memory_option("debug_alloc", on);
}
