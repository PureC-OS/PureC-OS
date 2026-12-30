// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 *
 * mmap, mprotect, madvise.
 */
#pragma once
#include <stdint.h>

#define KMAP_PROT_READ 1
#define KMAP_PROT_WRITE 2
#define KMAP_PROT_EXEC 4
#define KMAP_FIXED 1
#define KMAP_SHARED 2

#define KMADV_DONTNEED 4

#define KMAP_REMAP_MAYMOVE 1

struct kernel_mmap_args {
  uint64_t address;
  uint64_t length;
  uint64_t prot;
  uint64_t flags;
  int64_t fd;
  uint64_t offset;
};
