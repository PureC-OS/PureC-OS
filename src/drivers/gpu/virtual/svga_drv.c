// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 *
 * VMware SVGA II, видеокарта VirtualBox и VMware: запуск и описание для video.c.
 * Не завелась карта, не беда: останемся на кадровом буфере от загрузчика.
 */
#include "svga3d.h"
#include "svga_internal.h"
#include "svga_reg.h"
#include <arch/x86_64/mmio.h>
#include <drivers/display.h>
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

void *svga_fb_virt(void) { return (void *)svga_card.fb; }

/* front3d это память, которую показывает 3D. Её нет, показываем кадровый
 * буфер самой карты. */
static void describe(struct display_surface *out, void *front3d) {
  out->address = front3d ? front3d : svga_fb_virt();
  out->width = svga_card.width;
  out->height = svga_card.height;
  out->pitch_pixels = front3d ? svga_card.width : svga_card.pitch_pixels;
  out->bpp = 32;
  out->label = front3d ? "VMware SVGA 3D (screen target)"
                       : "VMware SVGA II (FIFO UPDATE)";
}

static bool probe(void) { return svga_pci_find() != 0; }

static bool start(bool allow_3d, struct display_surface *out) {
  if (!mmio_is_ready() || !svga_init())
    return false;
  void *front = 0;
  if (allow_3d && svga3d_start())
    front = svga3d_screen_setup(svga_card.width, svga_card.height);
  log_card();
  describe(out, front);
  return true;
}

static bool set_mode(uint32_t width, uint32_t height,
                     struct display_surface *out) {
  /* Проверить до того, как сносить 3D: раньше просьба с дурацким размером
   * роняла его насовсем. */
  if (!svga_mode_clamp(&width, &height))
    return false;
  bool was3d = svga3d_active();
  svga3d_screen_teardown();
  bool changed = svga_set_mode(width, height);
  /* Не вышло, в svga_card прежний размер, и 3D поднимется на нём же. */
  describe(out, was3d ? svga3d_screen_setup(svga_card.width, svga_card.height)
                      : 0);
  return changed;
}

static void log_status(void) {
  klogf(KLOG_INFO, "video late: %s %s", status, svga3d_status());
}

static const struct display_driver svga = {
    .name = "vmware-svga",
    .probe = probe,
    .start = start,
    .mode_fits = svga_mode_fits,
    .set_mode = set_mode,
    .update = svga_update,
    .panic = svga3d_panic,
    .log_status = log_status,
};
builtin_display_driver(svga);
