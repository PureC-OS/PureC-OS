// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 *
 * Драйвер PCI-устройства.
 * Драйвер пишет таблицу "вот мои железки" и probe(). Искать карту по шине,
 * включать её и маппить регистры самому не надо, этим занимается шина.
 *
 *   static const struct pci_device_id my_ids[] = {{PCI_DEVICE(0x8086, 0x100E)}, {0}};
 *   static struct pci_driver my_driver = {
 *       .name = "my", .ids = my_ids, .probe = my_probe};
 *   pci_driver_register(my_driver);
 *
 * probe() возвращает 0 или -KERR_*. При ошибке всё взятое через dev_alloc и
 * dma_alloc шина освободит сама.
 */
#pragma once
#include <drivers/device.h>
#include <drivers/io.h>
#include <drivers/pci/pci.h>
#include <kernel/init.h>
#include <stdbool.h>
#include <stdint.h>

/* Таблица кончается записью с vendor == 0. */
struct pci_device_id {
  uint16_t vendor;
  uint16_t device;
  const void *data; /* что угодно для probe: вариант чипа, флаги */
};

#define PCI_DEVICE(vendor_id, device_id)                                       \
  .vendor = (vendor_id), .device = (device_id)

struct pci_driver;

struct pci_dev {
  struct device dev;
  struct pci_device_info info;
  const struct pci_driver *driver; /* кто забрал, 0 если никто */
  struct pci_dev *next;
};

struct pci_driver {
  const char *name;
  const struct pci_device_id *ids;
  int (*probe)(struct pci_dev *pdev, const struct pci_device_id *id);
  struct pci_driver *next;
};

/* Добавить драйвер и сразу раздать ему подходящие свободные карты. */
void pci_add_driver(struct pci_driver *driver);

/* Все карты на шине. Шина сканируется один раз, при первом обращении. */
struct pci_dev *pci_first_dev(void);

/* Включить регистры за BAR и отдать их в io. Память это или порты, шина
 * разберётся сама. */
bool pci_map_bar(struct pci_dev *pdev, uint8_t bar, struct io_region *io);

/* Разрешить карте самой ходить в память. Без этого DMA не работает. */
bool pci_enable_dma(struct pci_dev *pdev);

#define pci_driver_register(driver)                                            \
  static void driver##_register(void) { pci_add_driver(&driver); }             \
  driver_initcall(driver##_register)
