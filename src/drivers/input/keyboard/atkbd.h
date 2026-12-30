// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 *
 * Клавиатура PS/2. Выключили CONFIG_KEYBOARD_ATKBD, остались заглушки.
 */
#pragma once

#ifdef CONFIG_KEYBOARD_ATKBD
void atkbd_init(void);
void atkbd_poll(void);
#else
static inline void atkbd_init(void) {}
static inline void atkbd_poll(void) {}
#endif
