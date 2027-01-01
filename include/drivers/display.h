// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 *
 * Драйвер видеокарты: то, чем карта отличается от других.
 * Кто рисует, какие окна, чей сейчас экран, драйверу похуй, этим занимается
 * video.c. Раньше video.c и DRM звали svga_* по имени, и вторую карту туда
 * было не воткнуть.
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>

/* Куда писать пиксели, чтобы их увидел человек. */
struct display_surface {
  void *address;
  uint32_t width;
  uint32_t height;
  uint32_t pitch_pixels;
  uint8_t bpp;
  const char *label;
};

struct display_driver {
  const char *name;
  /* Есть ли карта. Железо тут не трогать, только посмотреть на шину. */
  bool (*probe)(void);
  bool (*start)(bool allow_3d, struct display_surface *out);

  /* Не умеет менять режим, оставь оба NULL. */
  bool (*mode_fits)(uint32_t width, uint32_t height);
  /* В out то, что на экране после вызова, даже если режим не дался: память
   * экрана могла переехать и при откате. Экран не трогали вообще, out не
   * заполнять. */
  bool (*set_mode)(uint32_t width, uint32_t height, struct display_surface *out);

  /* Пиксели в этом прямоугольнике поменялись, покажи. */
  void (*update)(uint32_t x, uint32_t y, uint32_t w, uint32_t h);
  /* Ядро сдохло, остальные CPU стоят где попало, может и с нашим замком в
   * руках. Без замков и без памяти вернуть самый тупой вывод. */
  void (*panic)(void);
  void (*log_status)(void);
};

/* Видео заводится задолго до drivers_init(), поэтому секция у него своя.
 * Порядок проб как в src/drivers/Kbuild. */
#define builtin_display_driver(driver)                                         \
  static const struct display_driver *const display_entry_##driver             \
      __attribute__((used, section(".drivers.display"))) = &driver

/* Драйвер сам, без просьбы, перенёс экран в другую память. Размер прежний. */
void display_front_moved(void *address, uint32_t pitch_pixels);
