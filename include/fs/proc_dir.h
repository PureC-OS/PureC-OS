// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>

struct seq_out {
  void (*write)(void *context, const char *text, uint32_t length);
  void *context;
};

void seq_printf(struct seq_out *out, const char *format, ...)
    __attribute__((format(printf, 2, 3)));

struct proc_dir_entry {
  struct proc_dir_entry *next;
  const char *name;
  void (*show)(struct seq_out *out);
  int32_t (*write)(const char *data, uint32_t length);
  bool root_only;
};

struct proc_dir {
  struct proc_dir *next;
  const char *name;
  struct proc_dir_entry *head;
  struct proc_dir_entry *tail;
  bool linked;
};

void proc_dir_add(struct proc_dir *dir, struct proc_dir_entry *entry);
struct proc_dir *proc_dir_first(void);
struct proc_dir *proc_dir_next(const struct proc_dir *dir);
struct proc_dir *proc_dir_find(const char *name, uint32_t length);
struct proc_dir_entry *proc_dir_entry_first(const struct proc_dir *dir);
struct proc_dir_entry *proc_dir_entry_next(const struct proc_dir_entry *entry);
struct proc_dir_entry *proc_dir_entry_find(const struct proc_dir *dir,
                                           const char *name);
