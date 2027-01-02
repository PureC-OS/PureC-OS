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

struct proc_net_entry {
  struct proc_net_entry *next;
  const char *name;
  void (*show)(struct seq_out *out);
  int32_t (*write)(const char *data, uint32_t length);
};

void proc_net_register(struct proc_net_entry *entry);
struct proc_net_entry *proc_net_first(void);
struct proc_net_entry *proc_net_find(const char *name);
