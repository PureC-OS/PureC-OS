// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 *
 * Внутренности драйвера VMware SVGA. Кроме файлов этой папки никому не нужно,
 * наружу торчит только svga.h.
 */
#pragma once
#include <drivers/io.h>
#include <drivers/pci.h>
#include <stdbool.h>
#include <stdint.h>

struct svga_fifo {
  volatile uint32_t *words;
  uint64_t size;
};

struct svga_card {
  struct pci_dev *pdev;
  struct io_region io;
  struct svga_fifo fifo;
  uint64_t fb_phys;
  uint64_t fifo_phys;
  uint64_t fb_size;
  volatile uint32_t *fb;
  uint32_t width;
  uint32_t height;
  uint32_t pitch_pixels;
  uint32_t caps;
  uint32_t id;
  bool ready;
};

extern struct svga_card svga_card;

/* Что карта реально включила. Просить можно одно, а получить другое. */
struct svga_geometry {
  uint32_t width;
  uint32_t height;
  uint32_t bpp;
  uint32_t bytes_per_line;
  uint32_t fb_offset;
};

/* svga_pci.c */
struct pci_dev *svga_pci_find(void);
const char *svga_pci_attach(struct svga_card *card, struct pci_dev *pdev);
uint32_t svga_reg_read(uint32_t index);
void svga_reg_write(uint32_t index, uint32_t value);

/* svga_fifo.c */
bool svga_fifo_reset(struct svga_fifo *fifo);
bool svga_fifo_submit(struct svga_fifo *fifo, uint32_t command,
                      const uint32_t *args, uint32_t count);
bool svga_wait_idle(void);

/* svga_mode.c */
void svga_mode_program(uint32_t width, uint32_t height,
                       struct svga_geometry *out);
bool svga_geometry_ok(const struct svga_geometry *geometry);
bool svga_legacy_restore(uint32_t width, uint32_t height);

/* svga_2d.c */
void svga_update(uint32_t x, uint32_t y, uint32_t w, uint32_t h);

/* svga_drv.c */
void svga_status_ok(void);
