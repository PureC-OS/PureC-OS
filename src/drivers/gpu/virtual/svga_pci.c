// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 *
 * VMware SVGA: найти карту, достучаться до её портов и договориться о версии.
 */
#include "svga_internal.h"
#include "svga_reg.h"
#include <mm/kmalloc.h>

#define PCI_REG_BAR0 0x10
#define PCI_BAR_COUNT 6
#define PCI_BAR_IS_PORT 1u
#define PORT_BAR_MIN 0x20u
#define PORT_BAR_MAX 0x1000u
#define PORT_SEARCH_START 0x5000u
#define PORT_SPACE_END 0x10000u

uint32_t svga_reg_read(uint32_t index) {
  if (!svga_card.io.base)
    return 0;
  io_write32(&svga_card.io, SVGA_PORT_INDEX, index);
  return io_read32(&svga_card.io, SVGA_PORT_VALUE);
}

void svga_reg_write(uint32_t index, uint32_t value) {
  if (!svga_card.io.base)
    return;
  io_write32(&svga_card.io, SVGA_PORT_INDEX, index);
  io_write32(&svga_card.io, SVGA_PORT_VALUE, value);
}

struct pci_dev *svga_pci_find(void) {
  for (struct pci_dev *pdev = pci_first_dev(); pdev; pdev = pdev->next)
    if (pdev->info.vendor_id == SVGA_PCI_VENDOR &&
        pdev->info.device_id == SVGA_PCI_DEVICE)
      return pdev;
  return 0;
}

/* Пишем версию, которую умеем. Карта согласна, если вернула её же. */
static uint32_t negotiate_id(struct pci_dev *pdev) {
  for (uint32_t id = SVGA_ID_2; id >= SVGA_ID_0; id--) {
    svga_reg_write(SVGA_REG_ID, id);
    uint32_t answer = svga_reg_read(SVGA_REG_ID);
    if (answer == id)
      return id;
    dev_warn(&pdev->dev, "ID try 0x%x got 0x%x (io=0x%x)", id, answer,
             (unsigned)svga_card.io.base);
  }
  return SVGA_ID_INVALID;
}

struct port_range {
  uint64_t base;
  uint64_t size;
};

/* Порты, занятые всеми картами на шине. Массив отдаёт вызывающему, тот и
 * освобождает. */
static struct port_range *collect_port_ranges(uint32_t *count) {
  uint32_t capacity = 0;
  for (struct pci_dev *pdev = pci_first_dev(); pdev; pdev = pdev->next)
    capacity += PCI_BAR_COUNT;
  struct port_range *ranges = kzalloc(capacity * sizeof(*ranges));
  *count = 0;
  if (!ranges)
    return 0;
  for (struct pci_dev *pdev = pci_first_dev(); pdev; pdev = pdev->next) {
    const struct pci_device_info *info = &pdev->info;
    for (uint8_t bar = 0; bar < PCI_BAR_COUNT; bar++) {
      uint32_t raw = pci_read_config32(info->bus, info->slot, info->function,
                                       (uint8_t)(PCI_REG_BAR0 + bar * 4));
      uint64_t base = raw & ~0x3ULL;
      if (!(raw & PCI_BAR_IS_PORT) || !base)
        continue;
      uint64_t size = pci_bar_size(info->bus, info->slot, info->function, bar);
      if (!size || size > PORT_BAR_MAX)
        size = PORT_BAR_MIN;
      ranges[(*count)++] = (struct port_range){base, size};
    }
  }
  return ranges;
}

static uint32_t find_free_ports(uint64_t size) {
  uint32_t count;
  struct port_range *ranges = collect_port_ranges(&count);
  if (!ranges)
    return 0;
  uint32_t found = 0;
  for (uint64_t base = PORT_SEARCH_START;
       !found && base + size <= PORT_SPACE_END; base += size) {
    bool clash = false;
    for (uint32_t i = 0; i < count && !clash; i++)
      clash = base < ranges[i].base + ranges[i].size &&
              ranges[i].base < base + size;
    if (!clash)
      found = (uint32_t)base;
  }
  kfree(ranges);
  return found;
}

static void move_ports(struct pci_dev *pdev, uint32_t bar_value) {
  const struct pci_device_info *info = &pdev->info;
  (void)pci_update_command(info, 0, PCI_COMMAND_IO_SPACE);
  pci_write_config32(info->bus, info->slot, info->function, PCI_REG_BAR0,
                     bar_value);
  (void)pci_update_command(info, PCI_COMMAND_IO_SPACE, 0);
}

/* Бывает, что прошивка посадила карту на порты, где отвечает кто-то другой.
 * Тогда пересаживаем её на свободные и пробуем ещё раз. Не вышло, возвращаем
 * как было. */
static uint32_t negotiate_elsewhere(struct svga_card *card) {
  struct pci_dev *pdev = card->pdev;
  const struct pci_device_info *info = &pdev->info;
  uint32_t old_bar = pci_read_config32(info->bus, info->slot, info->function,
                                       PCI_REG_BAR0);
  uintptr_t old_base = card->io.base;
  uint64_t size = card->io.size < PORT_BAR_MIN ? PORT_BAR_MIN : card->io.size;
  uint32_t base = find_free_ports(size);
  if (!base)
    return SVGA_ID_INVALID;
  dev_warn(&pdev->dev, "retry at relocated IO 0x%x (size 0x%x)", base,
           (unsigned)size);
  move_ports(pdev, base | PCI_BAR_IS_PORT);
  card->io.base = base;
  uint32_t id = negotiate_id(pdev);
  if (id == SVGA_ID_INVALID) {
    move_ports(pdev, old_bar);
    card->io.base = old_base;
  } else {
    dev_info(&pdev->dev, "relocated IO works, id=0x%x", id);
  }
  return id;
}

/* 0, если карта ответила. Иначе коротко, на чём обосрались. */
const char *svga_pci_attach(struct svga_card *card, struct pci_dev *pdev) {
  const struct pci_device_info *info = &pdev->info;
  card->pdev = pdev;
  if (!pci_map_bar(pdev, 0, &card->io) || !card->io.port)
    return "no-io";
  if (!pci_update_command(info,
                          PCI_COMMAND_IO_SPACE | PCI_COMMAND_MEMORY |
                              PCI_COMMAND_BUS_MASTER,
                          0))
    return "no-pci-enable";
  card->id = negotiate_id(pdev);
  if (card->id == SVGA_ID_INVALID)
    card->id = negotiate_elsewhere(card);
  if (card->id == SVGA_ID_INVALID)
    return "id-negotiate";
  card->fb_phys =
      pci_read_bar(info->bus, info->slot, info->function, 1) & ~0xFULL;
  card->fifo_phys =
      pci_read_bar(info->bus, info->slot, info->function, 2) & ~0xFULL;
  if (!card->fb_phys || !card->fifo_phys)
    return "no-bar12";
  return 0;
}
