// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 *
 * VMware SVGA II, видеокарта VirtualBox и VMware: запуск и связь с video.c.
 * Не завелась карта, не беда: останемся на кадровом буфере от загрузчика.
 */
#include "svga.h"
#include "svga3d.h"
#include "svga_internal.h"
#include "svga_reg.h"
#include <arch/x86_64/mmio.h>
#include <kernel/klog.h>
#include <lib/format.h>
#include <lib/string.h>

#define BOOT_WIDTH 1920u
#define BOOT_HEIGHT 1080u

struct svga_card svga_card;

static char status[96] = "svga: not started";

void svga_status_ok(void) {
  kformat(status, sizeof(status), "svga: ok %ux%u caps=0x%x", svga_card.width,
          svga_card.height, svga_card.caps);
}

static bool fail(const char *reason) {
  kformat(status, sizeof(status), "svga: %s", reason);
  klogf(KLOG_WARN, "svga: %s, GOP fallback", reason);
  return false;
}

static bool map_memory(struct svga_card *card,
                       const struct svga_geometry *geometry) {
  uint64_t need =
      (uint64_t)geometry->height * geometry->bytes_per_line + geometry->fb_offset;
  if (need > card->fb_size)
    need = card->fb_size;
  volatile void *fb = mmio_map(card->fb_phys, need);
  volatile void *fifo = mmio_map(card->fifo_phys, card->fifo.size);
  if (!fb || !fifo)
    return false;
  card->fb = (volatile uint32_t *)((uintptr_t)fb + geometry->fb_offset);
  card->fifo.words = fifo;
  return true;
}

static bool svga_init(void) {
  struct svga_card *card = &svga_card;
  memset(card, 0, sizeof(*card));
  struct pci_dev *pdev = svga_pci_find();
  if (!pdev)
    return fail("no-dev");
  const char *error = svga_pci_attach(card, pdev);
  if (error)
    return fail(error);

  struct svga_geometry now;
  svga_mode_program(BOOT_WIDTH, BOOT_HEIGHT, &now);
  klogf(KLOG_INFO, "svga: want %ux%u card %ux%ux%u bpl=%u fboff=0x%x",
        BOOT_WIDTH, BOOT_HEIGHT, now.width, now.height, now.bpp,
        now.bytes_per_line, now.fb_offset);
  if (!svga_geometry_ok(&now) || now.bytes_per_line != now.width * 4u)
    return fail("bad-geometry");
  card->width = now.width;
  card->height = now.height;
  card->pitch_pixels = now.bytes_per_line / 4;
  /* У самой первой версии карты регистра с возможностями нет. */
  card->caps = card->id > SVGA_ID_0 ? svga_reg_read(SVGA_REG_CAPS) : 0;
  card->fb_size = svga_reg_read(SVGA_REG_FB_SIZE);
  card->fifo.size = svga_reg_read(SVGA_REG_MEM_SIZE);
  if (!card->fb_size || !card->fifo.size)
    return fail("no-sizes");
  if (!map_memory(card, &now))
    return fail("no-map");
  if (!svga_fifo_reset(&card->fifo))
    return fail("no-fifo");
  card->ready = true;
  svga_status_ok();
  return true;
}

static void log_card(void) {
  const struct svga_card *card = &svga_card;
  klogf(KLOG_OK,
        "svga: %ux%u io=0x%x fb=0x%llx (%lluK) fifo=0x%llx (%lluK) caps=0x%x "
        "id=0x%x",
        card->width, card->height, (unsigned)card->io.base,
        (unsigned long long)card->fb_phys,
        (unsigned long long)(card->fb_size / 1024),
        (unsigned long long)card->fifo_phys,
        (unsigned long long)(card->fifo.size / 1024), card->caps, card->id);
}

bool svga_is_available(void) { return svga_card.ready; }
void *svga_fb_virt(void) { return (void *)svga_card.fb; }
uint32_t svga_pitch_pixels(void) { return svga_card.pitch_pixels; }

static bool video_probe(void) { return svga_pci_find() != 0; }

static bool video_start(int pref, struct video_surface *out) {
  if (!mmio_is_ready() || !svga_init())
    return false;
  void *front = 0;
  if (pref != VIDEO_PREF_2D && svga3d_start())
    front = svga3d_screen_setup(svga_card.width, svga_card.height);
  log_card();
  out->address = front ? front : svga_fb_virt();
  out->width = svga_card.width;
  out->height = svga_card.height;
  out->pitch_pixels = front ? svga_card.width : svga_card.pitch_pixels;
  out->bpp = 32;
  out->label = front ? "VMware SVGA 3D (screen target)"
                     : "VMware SVGA II (FIFO UPDATE)";
  return true;
}

static void video_log(void) {
  klogf(KLOG_INFO, "video late: %s %s", status, svga3d_status());
}

const struct video_driver svga_video_driver = {
    .name = "vmware-svga",
    .probe = video_probe,
    .start = video_start,
    .update = svga_update,
    .log_status = video_log,
};
