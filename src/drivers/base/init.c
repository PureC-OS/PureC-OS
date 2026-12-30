// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 *
 * Проход по секции .initcall.driver, границы ставит скрипт линкера.
 */
#include <kernel/init.h>

extern const initcall_t __initcall_driver_start[];
extern const initcall_t __initcall_driver_end[];

void drivers_init(void) {
  for (const initcall_t *call = __initcall_driver_start;
       call < __initcall_driver_end; call++)
    (*call)();
}
