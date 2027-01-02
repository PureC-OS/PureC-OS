// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 */
#pragma once
#include <fs/proc_dir.h>
#include <stdint.h>

struct stack_record {
  struct stack_record *chain;
  struct stack_record *next;
  uint64_t pages_live;
  uint64_t objects_live;
  uint64_t bytes_live;
  uint64_t allocations;
  uint32_t reports;
  uint32_t hash;
  uint32_t depth;
  uint64_t frames[];
};

struct stack_record *debug_stack_save(void);
struct stack_record *debug_stack_first(void);
struct stack_record *debug_stack_next(const struct stack_record *record);
uint64_t debug_stack_bytes(void);
uint64_t debug_stack_records(void);
void debug_stack_log(const char *title, const struct stack_record *record);
void debug_stack_show(struct seq_out *out, const struct stack_record *record);
void debug_stack_show_top(struct seq_out *out,
                          uint64_t (*weight)(const struct stack_record *record),
                          void (*head)(struct seq_out *out,
                                       const struct stack_record *record));
