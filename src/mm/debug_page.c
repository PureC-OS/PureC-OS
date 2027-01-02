// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 */
#include <mm/pmm.h>
#include <kernel/klog.h>
#include <lib/string.h>
#include <mm/debug_memory.h>
#include <mm/debug_page.h>
#include <mm/debug_stack.h>
#include <mm/page.h>
#include <uapi/fs/fs_types.h>

#define PAGE_POISON 0xAAAAAAAAAAAAAAAAULL
#define PAGE_WORDS (PMM_PAGE_SIZE / sizeof(uint64_t))

struct page_track {
  struct stack_record *allocated;
  struct stack_record *freed;
  uint32_t allocated_ms;
  uint32_t freed_ms;
  uint32_t allocated_pid;
  uint32_t freed_pid;
  bool live;
  bool poisoned;
};

struct page_damage {
  uint64_t offset;
  uint64_t words;
  uint64_t found;
  struct page_track track;
};

static struct page_track *tracks;
static uint64_t track_pages;
static bool enabled;
static uint64_t allocations;
static uint64_t frees;
static uint64_t damaged;
static uint64_t bad_frees;

bool debug_page_tracking(void) {
  return __atomic_load_n(&tracks, __ATOMIC_ACQUIRE) != 0;
}

static bool active(void) {
  return debug_page_tracking() && __atomic_load_n(&enabled, __ATOMIC_ACQUIRE);
}

static uint64_t *page_words(uint64_t frame) {
  return pmm_physical_to_virtual(frame * PMM_PAGE_SIZE);
}

static bool page_intact(uint64_t frame, struct page_damage *damage) {
  const uint64_t *words = page_words(frame);
  damage->words = 0;
  for (uint64_t index = 0; index < PAGE_WORDS; index++) {
    if (words[index] == PAGE_POISON)
      continue;
    if (!damage->words++) {
      damage->offset = index * sizeof(uint64_t);
      damage->found = words[index];
    }
  }
  damage->track = tracks[frame];
  return !damage->words;
}

static void page_poison(uint64_t frame) {
  uint64_t *words = page_words(frame);
  for (uint64_t index = 0; index < PAGE_WORDS; index++)
    words[index] = PAGE_POISON;
}

static void history(const struct page_track *track) {
  klogf(KLOG_INFO, "  allocated at %u ms by pid %u, freed at %u ms by pid %u",
        track->allocated_ms, track->allocated_pid, track->freed_ms,
        track->freed_pid);
  debug_stack_log("allocated by", track->allocated);
  debug_stack_log("freed by", track->freed);
}

static void report_damage(uint64_t frame, const struct page_damage *damage) {
  uint64_t address = frame * PMM_PAGE_SIZE + damage->offset;
  __atomic_fetch_add(&damaged, 1, __ATOMIC_RELAXED);
  klogf(KLOG_ERROR,
        "debug_page: write after free, physical 0x%llx, page offset 0x%llx, "
        "%llu words changed, first is 0x%llx",
        (unsigned long long)address, (unsigned long long)damage->offset,
        (unsigned long long)damage->words, (unsigned long long)damage->found);
  history(&damage->track);
  debug_memory_error("write to a freed page", address);
}

void debug_page_allocated(uint64_t frame, uint64_t count) {
  if (!debug_page_tracking())
    return;
  bool on = active();
  struct stack_record *stack = on ? debug_stack_save() : 0;
  uint32_t now = on ? debug_memory_now_ms() : 0;
  uint32_t pid = on ? debug_memory_pid() : 0;
  for (uint64_t index = frame; index < frame + count; index++) {
    struct page_track *track = &tracks[index];
    struct page_damage damage;
    if (on && track->poisoned && !page_intact(index, &damage))
      report_damage(index, &damage);
    track->poisoned = false;
    track->live = on;
    track->allocated = stack;
    track->freed = 0;
    track->allocated_ms = now;
    track->allocated_pid = pid;
  }
  if (!on)
    return;
  __atomic_fetch_add(&allocations, count, __ATOMIC_RELAXED);
  if (stack) {
    __atomic_fetch_add(&stack->pages_live, count, __ATOMIC_RELAXED);
    __atomic_fetch_add(&stack->allocations, 1, __ATOMIC_RELAXED);
  }
}

void debug_page_freed(uint64_t frame) {
  struct page_track *track = &tracks[frame];
  if (track->live && track->allocated)
    __atomic_fetch_sub(&track->allocated->pages_live, 1, __ATOMIC_RELAXED);
  track->live = false;
  track->poisoned = false;
  if (!active())
    return;
  track->freed = debug_stack_save();
  track->freed_ms = debug_memory_now_ms();
  track->freed_pid = debug_memory_pid();
  page_poison(frame);
  track->poisoned = true;
  __atomic_fetch_add(&frees, 1, __ATOMIC_RELAXED);
}

void debug_page_bad_free(uint64_t physical_address, enum page_fault_kind kind) {
  __atomic_fetch_add(&bad_frees, 1, __ATOMIC_RELAXED);
  struct stack_record *stack = debug_stack_save();
  if (!stack || !__atomic_fetch_add(&stack->reports, 1, __ATOMIC_RELAXED)) {
    klogf(KLOG_ERROR, "debug_page: bad free of 0x%llx",
          (unsigned long long)physical_address);
    debug_stack_log("freed from", stack);
    uint64_t frame = physical_address / PMM_PAGE_SIZE;
    if (kind == PAGE_BAD_DOUBLE_FREE && debug_page_tracking() &&
        page_of_frame(frame)) {
      struct page_track track = tracks[frame];
      history(&track);
    }
  }
  debug_memory_error("bad page free", physical_address);
}

static bool inspect(uint64_t frame, void *context) {
  if (!tracks[frame].poisoned || page_intact(frame, context))
    return true;
  page_poison(frame);
  return false;
}

uint64_t debug_page_check(void) {
  if (!debug_page_tracking())
    return 0;
  uint64_t errors = 0;
  for (uint64_t frame = 1; frame < page_map_count; frame++) {
    struct page_damage damage;
    if (pmm_inspect_free(frame, inspect, &damage))
      continue;
    report_damage(frame, &damage);
    errors++;
  }
  return errors;
}

void debug_page_describe(uint64_t frame) {
  if (!debug_page_tracking() || !page_of_frame(frame))
    return;
  struct page_track track = tracks[frame];
  if (track.allocated || track.freed)
    history(&track);
  else
    klog(KLOG_INFO, "  no history: the page was last touched while debug_page was off");
}

static bool turn(bool on) {
  if (on && !debug_page_tracking()) {
    uint64_t bytes = page_map_count * sizeof(struct page_track);
    uint64_t pages = (bytes + PMM_PAGE_SIZE - 1) / PMM_PAGE_SIZE;
    uint64_t physical = pmm_allocate_debug(pages);
    if (!physical) {
      klogf(KLOG_ERROR, "debug_page: no %llu contiguous KiB for the page history",
            (unsigned long long)bytes / 1024);
      return false;
    }
    struct page_track *expected = 0;
    struct page_track *fresh = pmm_physical_to_virtual(physical);
    if (__atomic_compare_exchange_n(&tracks, &expected, fresh, false,
                                    __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
      track_pages = pages;
    else
      pmm_free_contiguous(physical, pages);
  }
  __atomic_store_n(&enabled, on, __ATOMIC_RELEASE);
  klogf(KLOG_INFO, "debug_page: %s", on ? "on" : "off");
  return true;
}

static uint64_t pages_weight(const struct stack_record *record) {
  return __atomic_load_n(&record->pages_live, __ATOMIC_RELAXED);
}

static void pages_head(struct seq_out *out, const struct stack_record *record) {
  seq_printf(out, "%llu pages\n", (unsigned long long)pages_weight(record));
}

static void show(struct seq_out *out) {
  seq_printf(out, "state:          %s\n", active() ? "on" : "off");
  seq_printf(out, "history:        %llu KiB\n",
             (unsigned long long)track_pages * PMM_PAGE_SIZE / 1024);
  seq_printf(out, "allocated:      %llu pages\n", (unsigned long long)allocations);
  seq_printf(out, "freed:          %llu pages\n", (unsigned long long)frees);
  seq_printf(out, "write after free: %llu\n", (unsigned long long)damaged);
  seq_printf(out, "bad frees:      %llu\n", (unsigned long long)bad_frees);
  seq_printf(out, "commands:       on, off, check\n\n");
  seq_printf(out, "Live pages by call stack:\n");
  debug_stack_show_top(out, pages_weight, pages_head);
}

static int32_t command(const char *data, uint32_t length) {
  const char *cursor = data;
  char word[16];
  if (!debug_memory_word(&cursor, data + length, word, sizeof(word)))
    return (int32_t)length;
  if (strcmp(word, "on") == 0 || strcmp(word, "off") == 0)
    return turn(strcmp(word, "on") == 0) ? (int32_t)length : FS_ERROR_NO_SPACE;
  if (strcmp(word, "check") != 0)
    return FS_ERROR_INVALID;
  uint64_t errors = debug_page_check();
  klogf(errors ? KLOG_ERROR : KLOG_OK, "debug_page: check done, %llu damaged pages",
        (unsigned long long)errors);
  return (int32_t)length;
}

static struct proc_dir_entry entry = {
    .name = "debug_page", .show = show, .write = command, .root_only = true};

void debug_page_init(void) {
  proc_dir_add(&proc_mm_dir, &entry);
#ifdef CONFIG_DEBUG_PAGE_DEFAULT_ON
  bool on = true;
#else
  bool on = false;
#endif
  if (debug_memory_option("debug_page", on))
    (void)turn(true);
}
