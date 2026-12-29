// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 *
 * stat, права и владельцы файлов.
 */
#pragma once
#include <stdint.h>

struct file_stat_info {
  uint64_t size;
  uint32_t is_directory;
  uint32_t reserved;
};

struct file_stat_ex {
  uint64_t size;
  uint32_t mode;
  uint32_t uid;
  uint32_t gid;
  uint32_t is_directory;
  uint32_t atime;
  uint32_t mtime;
  uint32_t ctime;
  uint32_t flags;
};

#define FILE_STAT_FLAG_SYMLINK 1U

struct file_perm_info {
  uint32_t mode;
  uint32_t uid;
  uint32_t gid;
  uint32_t reserved;
};
