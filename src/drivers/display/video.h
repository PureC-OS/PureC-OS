// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 *
 * Экран для остального ядра. Какая там видеокарта, отсюда не видно.
 * Сам драйвер карты описан в <drivers/display.h>.
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>

/* video= from the kernel cmdline (boot_video_pref_get). */
#define VIDEO_PREF_AUTO 0
#define VIDEO_PREF_GOP 1
#define VIDEO_PREF_GPU 2
#define VIDEO_PREF_2D 3

void video_init(void);
bool video_has_driver(void);
void video_update(uint32_t x, uint32_t y, uint32_t w, uint32_t h);
bool video_mode_fits(uint32_t width, uint32_t height);
/* 0 или -KERR_*. Фактический размер потом спросить у gop. */
int32_t video_set_mode(uint32_t width, uint32_t height);
/* Первым делом при панике, до того как рисовать. */
void video_panic(void);
void video_log_status(void);
