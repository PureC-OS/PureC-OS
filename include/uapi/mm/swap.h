// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 */
#pragma once
#include <stdint.h>

#define KSWAP_FLAG_PREFER 0x8000
#define KSWAP_FLAG_PRIO_MASK 0x7FFF

#define KSWAP_MAGIC "SWAPSPACE2"
#define KSWAP_MAGIC_BYTES 10
#define KSWAP_MAGIC_OFFSET 4086
#define KSWAP_VERSION 1
#define KSWAP_PAGE_BYTES 4096

struct kswap_header {
  uint8_t boot[1024];
  uint32_t version;
  uint32_t last_page;
  uint32_t bad_count;
  uint8_t uuid[16];
  char label[16];
  uint32_t padding[117];
  uint32_t bad_pages[];
};
