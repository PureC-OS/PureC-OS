// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 */
#include <fs/proc_dir.h>
#include <kernel/sync/spinlock.h>
#include <lib/format.h>
#include <lib/string.h>
#include <stdarg.h>

static spinlock_t lock = SPINLOCK_INIT;
static struct proc_dir *dirs;

void seq_printf(struct seq_out *out, const char *format, ...) {
  char line[256];
  va_list args;
  va_start(args, format);
  int32_t written = kvformat(line, sizeof(line), format, args);
  va_end(args);
  if (written <= 0)
    return;
  uint32_t length = (uint32_t)written < sizeof(line) ? (uint32_t)written
                                                     : (uint32_t)sizeof(line) - 1;
  out->write(out->context, line, length);
}

void proc_dir_add(struct proc_dir *dir, struct proc_dir_entry *entry) {
  entry->next = 0;
  uint64_t flags = spin_lock_irqsave(&lock);
  if (dir->tail)
    __atomic_store_n(&dir->tail->next, entry, __ATOMIC_RELEASE);
  else
    __atomic_store_n(&dir->head, entry, __ATOMIC_RELEASE);
  dir->tail = entry;
  if (!dir->linked) {
    dir->linked = true;
    dir->next = dirs;
    __atomic_store_n(&dirs, dir, __ATOMIC_RELEASE);
  }
  spin_unlock_irqrestore(&lock, flags);
}

struct proc_dir *proc_dir_first(void) {
  return __atomic_load_n(&dirs, __ATOMIC_ACQUIRE);
}

struct proc_dir *proc_dir_next(const struct proc_dir *dir) { return dir->next; }

struct proc_dir *proc_dir_find(const char *name, uint32_t length) {
  for (struct proc_dir *dir = proc_dir_first(); dir; dir = dir->next)
    if (strlen(dir->name) == length && strncmp(dir->name, name, length) == 0)
      return dir;
  return 0;
}

struct proc_dir_entry *proc_dir_entry_first(const struct proc_dir *dir) {
  return __atomic_load_n(&dir->head, __ATOMIC_ACQUIRE);
}

struct proc_dir_entry *proc_dir_entry_next(const struct proc_dir_entry *entry) {
  return __atomic_load_n(&entry->next, __ATOMIC_ACQUIRE);
}

struct proc_dir_entry *proc_dir_entry_find(const struct proc_dir *dir,
                                           const char *name) {
  for (struct proc_dir_entry *entry = proc_dir_entry_first(dir); entry;
       entry = proc_dir_entry_next(entry))
    if (strcmp(entry->name, name) == 0)
      return entry;
  return 0;
}
