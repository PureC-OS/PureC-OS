// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 *
 * Как драйвер попадает в ядро.
 * Раньше каждый драйвер звали руками из init.c и net_service.c: выкинул файл
 * из сборки, и ядро нахуй не линкуется. Теперь драйвер сам кладёт указатель
 * на свою функцию в секцию .initcall.driver, а ядро просто проходит по ней.
 * Нет файла, нет указателя, никто не плачет.
 */
#pragma once

typedef void (*initcall_t)(void);

#define driver_initcall(function)                                              \
  static const initcall_t initcall_##function                                  \
      __attribute__((used, section(".initcall.driver"))) = function

/* Запустить всё, что легло в секцию. Порядок как в src/drivers/Kbuild. */
void drivers_init(void);
