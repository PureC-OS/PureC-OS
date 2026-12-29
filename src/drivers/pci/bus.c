// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 *
 * Шина PCI: один раз находит все карты и раздаёт их драйверам.
 * Раньше каждый драйвер сам обходил всю шину, а это 8192 похода в порты на
 * рыло. Теперь обход один, остальные ходят по списку.
 */
#include <drivers/pci.h>
#include <arch/x86_64/mmio.h>
#include <kernel/sync/mutex.h>
#include <lib/format.h>
#include <mm/kmalloc.h>

#define PCI_MAX_BUS 256
#define PCI_MAX_SLOT 32
#define PCI_MAX_FUNCTION 8
#define PCI_NO_DEVICE 0xFFFF
#define PCI_REG_COMMAND 0x04
#define PCI_REG_CLASS 0x08
#define PCI_REG_HEADER 0x0C
#define PCI_REG_BAR0 0x10
#define PCI_HEADER_MULTIFUNCTION (0x80U << 16)
#define PCI_BAR_IS_PORT 1U

static mutex_t bus_lock;
static bool scanned;
static struct pci_dev *devices;
static struct pci_dev **devices_tail = &devices;
static struct pci_driver *drivers;

static bool add_function(uint8_t bus, uint8_t slot, uint8_t function) {
  uint32_t identity = pci_read_config32(bus, slot, function, 0);
  if ((uint16_t)identity == PCI_NO_DEVICE)
    return false;
  struct pci_dev *pdev = kzalloc(sizeof(*pdev));
  if (!pdev) {
    klogf(KLOG_ERROR, "pci: no memory for %02x:%02x.%u", bus, slot, function);
    return true;
  }
  char name[DEVICE_NAME_SIZE];
  kformat(name, sizeof(name), "pci %02x:%02x.%u", bus, slot, function);
  device_init(&pdev->dev, name);
  uint32_t class = pci_read_config32(bus, slot, function, PCI_REG_CLASS);
  pdev->info = (struct pci_device_info){
      .vendor_id = (uint16_t)identity,
      .device_id = (uint16_t)(identity >> 16),
      .bus = bus,
      .slot = slot,
      .function = function,
      .class_code = (uint8_t)(class >> 24),
      .subclass = (uint8_t)(class >> 16),
      .programming_interface = (uint8_t)(class >> 8),
      .revision = (uint8_t)class};
  *devices_tail = pdev;
  devices_tail = &pdev->next;
  return true;
}

struct pci_dev *pci_first_dev(void) {
  if (__atomic_load_n(&scanned, __ATOMIC_ACQUIRE))
    return devices;
  MUTEX_SCOPE(&bus_lock);
  if (scanned)
    return devices;
  for (uint32_t bus = 0; bus < PCI_MAX_BUS; bus++)
    for (uint32_t slot = 0; slot < PCI_MAX_SLOT; slot++) {
      if (!add_function((uint8_t)bus, (uint8_t)slot, 0))
        continue;
      uint32_t header =
          pci_read_config32((uint8_t)bus, (uint8_t)slot, 0, PCI_REG_HEADER);
      if (!(header & PCI_HEADER_MULTIFUNCTION))
        continue;
      for (uint32_t function = 1; function < PCI_MAX_FUNCTION; function++)
        (void)add_function((uint8_t)bus, (uint8_t)slot, (uint8_t)function);
    }
  __atomic_store_n(&scanned, true, __ATOMIC_RELEASE);
  return devices;
}

/* Старый интерфейс для тех, кто ещё не переехал на pci_driver. Работает по
 * тому же списку. */
void pci_enumerate(pci_device_visitor visitor, void *context) {
  if (!visitor)
    return;
  for (struct pci_dev *pdev = pci_first_dev(); pdev; pdev = pdev->next)
    visitor(&pdev->info, context);
}

static const struct pci_device_id *match(const struct pci_driver *driver,
                                         const struct pci_dev *pdev) {
  for (const struct pci_device_id *id = driver->ids; id->vendor; id++)
    if (id->vendor == pdev->info.vendor_id &&
        id->device == pdev->info.device_id)
      return id;
  return 0;
}

void pci_add_driver(struct pci_driver *driver) {
  struct pci_dev *pdev = pci_first_dev();
  MUTEX_SCOPE(&bus_lock);
  driver->next = drivers;
  drivers = driver;
  for (; pdev; pdev = pdev->next) {
    const struct pci_device_id *id = pdev->driver ? 0 : match(driver, pdev);
    if (!id)
      continue;
    char old_name[DEVICE_NAME_SIZE];
    kformat(old_name, sizeof(old_name), "%s", pdev->dev.name);
    kformat(pdev->dev.name, sizeof(pdev->dev.name), "%s %02x:%02x.%u",
            driver->name, pdev->info.bus, pdev->info.slot,
            pdev->info.function);
    int error = driver->probe(pdev, id);
    if (!error) {
      pdev->driver = driver;
      continue;
    }
    dev_err(&pdev->dev, "probe failed, error %d", error);
    dev_release_all(&pdev->dev);
    device_init(&pdev->dev, old_name);
  }
}

bool pci_map_bar(struct pci_dev *pdev, uint8_t bar, struct io_region *io) {
  const struct pci_device_info *info = &pdev->info;
  if (bar >= 6)
    return false;
  uint8_t offset = (uint8_t)(PCI_REG_BAR0 + bar * 4);
  uint32_t raw = pci_read_config32(info->bus, info->slot, info->function, offset);
  if (!raw || raw == 0xFFFFFFFFU) {
    dev_err(&pdev->dev, "BAR%u is empty", bar);
    return false;
  }
  bool port = raw & PCI_BAR_IS_PORT;
  uint16_t decode = PCI_COMMAND_IO_SPACE | PCI_COMMAND_MEMORY;
  /* Размер узнаём записью мусора в BAR. Пока он там лежит, карта не должна
   * отзываться, а то ответит на чужой адрес. */
  uint16_t before = (uint16_t)pci_read_config32(info->bus, info->slot,
                                                info->function, PCI_REG_COMMAND);
  (void)pci_update_command(info, 0, decode);
  uint64_t size = pci_bar_size(info->bus, info->slot, info->function, bar);
  uint16_t enable = port ? PCI_COMMAND_IO_SPACE : PCI_COMMAND_MEMORY;
  if (!pci_update_command(info, (uint16_t)((before & decode) | enable), 0)) {
    dev_err(&pdev->dev, "cannot enable BAR%u", bar);
    return false;
  }
  uint64_t address = pci_read_bar(info->bus, info->slot, info->function, bar);
  if (!address || !size) {
    dev_err(&pdev->dev, "BAR%u has no address or size", bar);
    return false;
  }
  uintptr_t base = (uintptr_t)address;
  if (!port)
    base = (uintptr_t)mmio_map(address, size);
  if (!base) {
    dev_err(&pdev->dev, "cannot map BAR%u", bar);
    return false;
  }
  *io = (struct io_region){.base = base, .size = size, .port = port};
  return true;
}

bool pci_enable_dma(struct pci_dev *pdev) {
  if (pci_update_command(&pdev->info, PCI_COMMAND_BUS_MASTER, 0))
    return true;
  dev_err(&pdev->dev, "cannot enable bus mastering");
  return false;
}
