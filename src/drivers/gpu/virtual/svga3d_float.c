// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 *
 * VMware SVGA 3D: float без float.
 * Ядро собрано с -mgeneral-regs-only, дробных чисел у нас нет, а карта ждёт
 * координаты в них. Поэтому биты IEEE 754 собираем руками из целых.
 */
#include "svga3d_internal.h"

uint32_t svga3d_f32_ratio(int64_t num, int64_t den) {
  if (!num || den <= 0)
    return 0;
  uint32_t sign = 0;
  if (num < 0) {
    sign = 0x80000000u;
    num = -num;
  }
  int nb = 64 - __builtin_clzll((uint64_t)num);
  int db = 64 - __builtin_clzll((uint64_t)den);
  int shift = 26 - (nb - db);
  uint64_t q = shift >= 0 ? ((uint64_t)num << shift) / (uint64_t)den
              : ((uint64_t)num / (uint64_t)den) >> -shift;
  int exp = -shift;
  while (q >= (1ULL << 25)) {
    q >>= 1;
    exp++;
  }
  q = (q + 1) >> 1;
  exp++;
  if (q >= (1ULL << 24)) {
    q >>= 1;
    exp++;
  }
  if (q < (1ULL << 23))
    return 0;
  return sign | ((uint32_t)(exp + 150) << 23) | ((uint32_t)q & 0x7FFFFFu);
}
