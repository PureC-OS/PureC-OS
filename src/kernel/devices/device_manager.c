#include "device_manager.h"
#include <uapi/fs/stat.h>
#include "../../acpi/include/acpi/acpi.h"
#include <arch/x86_64/boot/install_source.h>
#include "../../drivers/pci/pci.h"
#include "../../fs/initramfs/initramfs.h"
#include "../../fs/vfs/vfs.h"
#include "../../lib/kconfig.h"
#include "../../lib/string.h"
#include "../../mm/kmalloc.h"
#include "../../mm/pmm.h"
#include "../diagnostics/klog.h"
#include "../module/kmod_so.h"
#include "device_ids.h"
#include <stdbool.h>
#include <stdint.h>

#define DEVMAN_SO_CHUNK 1048576U

extern const char kernel_version[];

static struct device_info g_devices[DEVICE_MANAGER_MAX_DEVICES];
static uint32_t g_device_count = 0;
static uint32_t g_pci_count = 0;
static uint32_t g_acpi_count = 0;
static bool g_enumerated = false;
static struct device_driver *g_drivers = NULL;
static bool g_builtin_registered = false;

static void device_zero(struct device_info *dev)
{
  memset(dev, 0, sizeof(*dev));
  dev->id = 0xFFFFFFFF;
  dev->type = DEVICE_TYPE_UNKNOWN;
}

static void device_set_name(struct device_info *dev, const char *name)
{
  memset(dev->name, 0, sizeof(dev->name));
  if (name)
  {
    size_t i = 0;
    while (name[i] && i < DEVICE_NAME_MAX_LEN - 1)
    {
      dev->name[i] = name[i];
      i++;
    }
  }
}

static struct device_info *device_add(enum device_type type)
{
  if (g_device_count >= DEVICE_MANAGER_MAX_DEVICES)
    return NULL;
  struct device_info *dev = &g_devices[g_device_count];
  device_zero(dev);
  dev->id = g_device_count;
  dev->type = type;
  dev->enabled = true;
  dev->driver_bound = false;
  g_device_count++;
  return dev;
}

static void pci_inspect_device(const struct pci_device_info *pci, void *ctx)
{
  (void)ctx;
  if (g_device_count >= DEVICE_MANAGER_MAX_DEVICES)
    return;
  struct device_info *dev = device_add(DEVICE_TYPE_PCI);
  if (!dev)
    return;
  dev->pci.vendor_id = pci->vendor_id;
  dev->pci.device_id = pci->device_id;
  dev->pci.bus = pci->bus;
  dev->pci.slot = pci->slot;
  dev->pci.function = pci->function;
  dev->pci.class_code = pci->class_code;
  dev->pci.subclass = pci->subclass;
  dev->pci.programming_interface = pci->programming_interface;
  dev->pci.revision = pci->revision;
  dev->pci.interrupt_pin = 0;
  dev->pci.interrupt_line = 0;
  dev->pci.base_addresses[0] =
      pci_read_bar(pci->bus, pci->slot, pci->function, 0);
  dev->pci.base_addresses[1] =
      pci_read_bar(pci->bus, pci->slot, pci->function, 1);
  dev->pci.base_addresses[2] =
      pci_read_bar(pci->bus, pci->slot, pci->function, 2);
  dev->pci.base_addresses[3] =
      pci_read_bar(pci->bus, pci->slot, pci->function, 3);
  dev->pci.base_addresses[4] =
      pci_read_bar(pci->bus, pci->slot, pci->function, 4);
  dev->pci.base_addresses[5] =
      pci_read_bar(pci->bus, pci->slot, pci->function, 5);
  dev->irq_count = 0;
  dev->mmio_base = dev->pci.base_addresses[0];
  dev->mmio_size = 0;
  switch (pci->class_code)
  {
  case 0x01:
    dev->device_class = CLASS_MASS_STORAGE;
    break;
  case 0x02:
    dev->device_class = CLASS_NETWORK;
    break;
  case 0x03:
    dev->device_class = CLASS_DISPLAY;
    break;
  case 0x04:
    dev->device_class = CLASS_AUDIO;
    break;
  case 0x06:
    dev->device_class = CLASS_BRIDGE;
    break;
  case 0x0C:
    dev->device_class = CLASS_USB;
    break;
  default:
    break;
  }
  g_pci_count++;
  device_set_name(dev, "pci-device");
}

static void acpi_copy(char *dst, uint32_t cap, const char *src)
{
  uint32_t i = 0;
  if (!dst || !cap)
    return;
  if (src)
    while (src[i] && i + 1 < cap)
    {
      dst[i] = src[i];
      i++;
    }
  dst[i] = '\0';
}

static enum device_class acpi_class(const struct acpi_namespace_device *src)
{
  if (src->has_i2c && strcmp(src->hid, "PNP0C50") == 0)
    return CLASS_INPUT;
  if (src->type == ACPI_NAMESPACE_THERMAL_ZONE ||
      strcmp(src->hid, "PNP0C0B") == 0)
    return CLASS_SENSOR;
  if (strcmp(src->hid, "PNP0C0A") == 0 || strcmp(src->hid, "ACPI0003") == 0)
    return CLASS_POWER;
  if (strcmp(src->hid, "PNP0A03") == 0 || strcmp(src->hid, "PNP0A08") == 0)
    return CLASS_BRIDGE;
  if (strcmp(src->hid, "PNP0501") == 0)
    return CLASS_SERIAL;
  return CLASS_NONE;
}

static bool acpi_namespace_add(const struct acpi_namespace_device *src,
                               void *ctx)
{
  (void)ctx;
  bool is_i2c_hid = src->has_i2c && strcmp(src->hid, "PNP0C50") == 0;
  struct device_info *dev =
      device_add(is_i2c_hid ? DEVICE_TYPE_I2C : DEVICE_TYPE_ACPI);
  if (!dev)
    return false;
  dev->device_class = acpi_class(src);
  dev->enabled = src->enabled;
  dev->acpi.address = src->address;
  dev->acpi.irq = 0;
  dev->acpi.has_ec = strcmp(src->hid, "PNP0C09") == 0;
  acpi_copy(dev->acpi.hid, sizeof(dev->acpi.hid), src->hid);
  acpi_copy(dev->acpi.uid, sizeof(dev->acpi.uid), src->uid);
  if (src->has_i2c)
  {
    dev->i2c.address = src->i2c_address;
    dev->i2c.speed_hz = src->i2c_speed_hz;
    acpi_copy(dev->i2c.controller, sizeof(dev->i2c.controller),
              src->i2c_controller);
    dev->irq_count = src->irq ? 1 : 0;
    if (dev->irq_count)
      dev->irq_lines[0] = src->irq;
  }
  if (is_i2c_hid)
    device_set_name(dev, "i2c-hid-touchpad");
  else if (src->hid[0])
    device_set_name(dev, src->hid);
  else if (src->name[0])
    device_set_name(dev, src->name);
  else
    device_set_name(dev, "acpi-device");
  g_acpi_count++;
  return true;
}

static void acpi_visitor_noop(const char *sig, void *table, uint32_t len,
                              void *ctx)
{
  (void)sig;
  (void)table;
  (void)len;
  (void)ctx;
}
static void acpi_visitor_pci_bridge(const char *sig, void *table, uint32_t len,
                                    void *ctx)
{
  (void)sig;
  (void)table;
  (void)len;
  (void)ctx;
}
static void acpi_visitor_sensor(const char *sig, void *table, uint32_t len,
                                void *ctx)
{
  (void)sig;
  (void)table;
  (void)len;
  (void)ctx;
}
static void acpi_visitor_network(const char *sig, void *table, uint32_t len,
                                 void *ctx)
{
  (void)sig;
  (void)table;
  (void)len;
  (void)ctx;
}

static void acpi_visitor_storage(const char *sig, void *table, uint32_t len,
                                 void *ctx)
{
  (void)sig;
  (void)table;
  (void)len;
  (void)ctx;
}
static void acpi_visitor_usb(const char *sig, void *table, uint32_t len,
                             void *ctx)
{
  (void)sig;
  (void)table;
  (void)len;
  (void)ctx;
}
static void acpi_visitor_display(const char *sig, void *table, uint32_t len,
                                 void *ctx)
{
  (void)sig;
  (void)table;
  (void)len;
  (void)ctx;
}
static void acpi_visitor_audio(const char *sig, void *table, uint32_t len,
                               void *ctx)
{
  (void)sig;
  (void)table;
  (void)len;
  (void)ctx;
}

static void acpi_isa_enumerate(void)
{
  if (!acpi_is_ready())
    return;
  struct acpi_madt_info madt_info;
  if (!acpi_get_madt(&madt_info))
    return;
  if (madt_info.ioapic_count == 0)
    return;
  for (uint32_t i = 0; i < 16 && g_device_count < DEVICE_MANAGER_MAX_DEVICES;
       i++)
  {
    struct device_info *dev = device_add(DEVICE_TYPE_IRQ);
    if (!dev)
      break;
    dev->acpi.address = madt_info.ioapic_first_addr + i * 0x10;
    dev->irq_count = 0;
    device_set_name(dev, "ioapic");
  }
}

static void acpi_madt_devices(void)
{
  if (!acpi_is_ready())
    return;
  struct acpi_madt_info madt_info;
  if (!acpi_get_madt(&madt_info))
    return;
  if (madt_info.lapic_base == 0)
    return;
  for (uint32_t i = 0;
       i < madt_info.total_cpus && g_device_count < DEVICE_MANAGER_MAX_DEVICES;
       i++)
  {
    struct device_info *dev = device_add(DEVICE_TYPE_IRQ);
    if (!dev)
      break;
    dev->acpi.address = madt_info.lapic_base;
    dev->irq_count = 1;
    dev->irq_lines[0] = (i == 0) ? 0 : (int)i;
    device_set_name(dev, "lapic");
  }
}

static void acpi_ec_devices(void)
{
  if (!acpi_is_ready() || !acpi_has_ec())
    return;
  struct device_info *dev = device_add(DEVICE_TYPE_ACPI);
  if (!dev)
    return;
  const char *hid = "PNP0C09";
  size_t i = 0;
  while (hid[i] && i < ACPI_HID_MAX_LEN - 1)
  {
    dev->acpi.hid[i] = hid[i];
    i++;
  }
  dev->acpi.hid[i] = '\0';
  dev->irq_count = 1;
  device_set_name(dev, "EC");
  g_acpi_count++;
}

static void acpi_battery_device(void)
{
  if (!acpi_is_ready() || !acpi_has_battery())
    return;
  struct device_info *dev = device_add(DEVICE_TYPE_ACPI);
  if (!dev)
    return;
  const char *name = acpi_battery_name();
  if (name && name[0])
  {
    size_t i = 0;
    while (name[i] && i < ACPI_HID_MAX_LEN - 1)
    {
      dev->acpi.hid[i] = name[i];
      i++;
    }
    dev->acpi.hid[i] = '\0';
  }
  else
  {
    strncpy(dev->acpi.hid, "BAT0", ACPI_HID_MAX_LEN);
  }
  dev->irq_count = 0;
  device_set_name(dev, "battery");
  g_acpi_count++;
}

static void acpi_gpe_devices(void)
{
  if (!acpi_is_ready())
    return;
  for (uint8_t i = 0; i < 2 && g_device_count < DEVICE_MANAGER_MAX_DEVICES;
       i++)
  {
    struct device_info *dev = device_add(DEVICE_TYPE_IRQ);
    if (!dev)
      break;
    dev->acpi.address = (i == 0) ? 0x600 : 0x608;
    dev->irq_count = 1;
    dev->irq_lines[0] = 0;
    device_set_name(dev, "gpe");
  }
}

static void acpi_uart_devices(void)
{
  if (!acpi_is_ready())
    return;
  const char *signatures[] = {"HWS3", "HWS4", "HWS5"};
  for (size_t s = 0; s < 3 && g_device_count < DEVICE_MANAGER_MAX_DEVICES;
       s++)
  {
    void *tbl = acpi_find_table(signatures[s]);
    if (tbl)
    {
      struct device_info *dev = device_add(DEVICE_TYPE_UART);
      if (!dev)
        break;
      size_t i = 0;
      while (signatures[s][i] && i < ACPI_HID_MAX_LEN - 1)
      {
        dev->acpi.hid[i] = signatures[s][i];
        i++;
      }
      dev->acpi.hid[i] = '\0';
      device_set_name(dev, "uart-acpi");
    }
  }
}

static void acpi_pci_bridge_devices(void)
{
  if (!acpi_is_ready())
    return;
  acpi_for_each_table("PNP0A03", acpi_visitor_pci_bridge, NULL);
  acpi_for_each_table("PNP0A05", acpi_visitor_pci_bridge, NULL);
}

static void acpi_power_devices(void)
{
  if (!acpi_is_ready())
    return;
  struct device_info *dev = device_add(DEVICE_TYPE_ACPI);
  if (!dev)
    return;
  strncpy(dev->acpi.hid, "PNP0C0A", ACPI_HID_MAX_LEN);
  device_set_name(dev, "power-supply");
  g_acpi_count++;
}

static void acpi_sensor_devices(void)
{
  if (!acpi_is_ready())
    return;
  acpi_for_each_table("THDM", acpi_visitor_sensor, NULL);
  acpi_for_each_table("THDT", acpi_visitor_sensor, NULL);
}

static void acpi_network_devices(void)
{
  if (!acpi_is_ready())
    return;
  acpi_for_each_table("IBM", acpi_visitor_network, NULL);
}

static void acpi_storage_devices(void)
{
  if (!acpi_is_ready())
    return;
  acpi_for_each_table("ATA6", acpi_visitor_storage, NULL);
  acpi_for_each_table("ATAP", acpi_visitor_storage, NULL);
}

static void acpi_usb_devices(void)
{
  if (!acpi_is_ready())
    return;
  acpi_for_each_table("USB", acpi_visitor_usb, NULL);
  acpi_for_each_table("EHCI", acpi_visitor_usb, NULL);
  acpi_for_each_table("XHCI", acpi_visitor_usb, NULL);
}

static void acpi_display_devices(void)
{
  if (!acpi_is_ready())
    return;
  acpi_for_each_table("PCIC", acpi_visitor_display, NULL);
  acpi_for_each_table("GFX0", acpi_visitor_display, NULL);
}

static void acpi_audio_devices(void)
{
  if (!acpi_is_ready())
    return;
  acpi_for_each_table("HDAS", acpi_visitor_audio, NULL);
  acpi_for_each_table("AZAL", acpi_visitor_audio, NULL);
}

static void devman_enumerate_devices(void)
{
  klog(KLOG_INFO, "devman: enumerating PCI devices...");
  pci_enumerate(pci_inspect_device, NULL);
  klogf(KLOG_OK, "devman: found %u PCI devices", g_pci_count);

  if (acpi_is_ready())
  {
    klog(KLOG_INFO, "devman: enumerating ACPI devices...");
    if (!acpi_for_each_namespace_device(acpi_namespace_add, NULL))
      klog(KLOG_WARN, "devman: ACPI AML namespace unavailable");
    klogf(KLOG_OK, "devman: found %u ACPI devices", g_acpi_count);
  }

  klogf(KLOG_OK, "devman: total devices=%u (pci=%u acpi=%u)", g_device_count,
        g_pci_count, g_acpi_count);
  g_enumerated = true;
}

void devman_init(void)
{
  memset(g_devices, 0, sizeof(g_devices));
  g_device_count = 0;
  g_pci_count = 0;
  g_acpi_count = 0;
  g_enumerated = false;
  g_drivers = NULL;
  g_builtin_registered = false;
  for (uint32_t i = 0; i < DEVICE_MANAGER_MAX_DEVICES; i++)
    device_zero(&g_devices[i]);
  klog(KLOG_INFO, "devman: initialized");
}

void devman_enumerate(void)
{
  if (!g_enumerated)
  {
    devman_enumerate_devices();
  }
}

uint32_t devman_get_device_count(void)
{
  if (!g_enumerated)
    devman_enumerate();
  return g_device_count;
}

const struct device_info *devman_get_device(uint32_t index)
{
  if (!g_enumerated)
    devman_enumerate();
  if (index >= g_device_count)
    return NULL;
  return &g_devices[index];
}

bool devman_for_each(device_visitor_t visitor, void *ctx)
{
  if (!g_enumerated)
    devman_enumerate();
  if (!visitor)
    return false;
  bool found = false;
  for (uint32_t i = 0; i < g_device_count; i++)
  {
    if (visitor(&g_devices[i], ctx))
      found = true;
  }
  return found;
}

const struct device_info *devman_find_pci(uint16_t vendor_id,
                                          uint16_t device_id)
{
  if (!g_enumerated)
    devman_enumerate();
  for (uint32_t i = 0; i < g_device_count; i++)
  {
    if (g_devices[i].type == DEVICE_TYPE_PCI &&
        g_devices[i].pci.vendor_id == vendor_id &&
        g_devices[i].pci.device_id == device_id)
      return &g_devices[i];
  }
  return NULL;
}

const struct device_info *devman_find_by_class(enum device_class cls,
                                               uint8_t subclass)
{
  if (!g_enumerated)
    devman_enumerate();
  for (uint32_t i = 0; i < g_device_count; i++)
  {
    if (g_devices[i].device_class == cls &&
        g_devices[i].pci.subclass == subclass)
      return &g_devices[i];
  }
  return NULL;
}

const struct device_info *devman_find_by_acpi_hid(const char *hid)
{
  if (!g_enumerated || !hid)
    return NULL;
  for (uint32_t i = 0; i < g_device_count; i++)
  {
    if (g_devices[i].type == DEVICE_TYPE_ACPI &&
        strcmp(g_devices[i].acpi.hid, hid) == 0)
      return &g_devices[i];
  }
  return NULL;
}

int devman_register_driver(struct device_driver *driver)
{
  if (!driver)
    return -1;
  driver->next = g_drivers;
  g_drivers = driver;
  klogf(KLOG_OK, "devman: registered driver '%s'", driver->name);
  return 0;
}

static bool driver_match_device(struct device_driver *driver,
                                const struct device_info *dev)
{
  if (!driver || !dev)
    return false;
  if (driver->type != DEVICE_TYPE_UNKNOWN && driver->type != dev->type)
    return false;
  if (driver->device_class != CLASS_NONE &&
      driver->device_class != dev->device_class)
    return false;
  if (driver->match)
    return driver->match(dev, NULL);
  return driver->type == dev->type && driver->type != DEVICE_TYPE_UNKNOWN;
}

void devman_driver_probe_all(void)
{
  if (!g_enumerated)
    devman_enumerate();
  struct device_driver *drv = g_drivers;
  while (drv)
  {
    int probed = 0;
    for (uint32_t i = 0; i < g_device_count; i++)
    {
      if (g_devices[i].driver_bound)
        continue;
      if (driver_match_device(drv, &g_devices[i]))
      {
        if (drv->probe)
        {
          int rc = drv->probe(&g_devices[i]);
          if (rc == 0)
          {
            g_devices[i].driver_bound = true;
            probed++;
            klogf(KLOG_DEBUG, "devman: driver '%s' bound to device %u",
                  drv->name, g_devices[i].id);
          }
        }
      }
    }
    if (probed > 0)
      klogf(KLOG_INFO, "devman: driver '%s' probed %d device(s)", drv->name,
            probed);
    drv = drv->next;
  }
}

static bool match_pci_table(const struct device_info *dev,
                            const struct devman_pci_id *ids, uint32_t count)
{
  if (!dev || dev->type != DEVICE_TYPE_PCI)
    return false;
  return devman_pci_match_any(dev->pci.vendor_id, dev->pci.device_id,
                              dev->pci.class_code, dev->pci.subclass,
                              dev->pci.programming_interface, ids, count);
}

static bool match_e1000(const struct device_info *dev, void *ctx)
{
  (void)ctx;
  return match_pci_table(dev, DEVMAN_ID_E1000_82540EM,
                         sizeof(DEVMAN_ID_E1000_82540EM) /
                             sizeof(DEVMAN_ID_E1000_82540EM[0]));
}

static bool match_e1000_gc(const struct device_info *dev, void *ctx)
{
  (void)ctx;
  return match_pci_table(dev, DEVMAN_ID_E1000_82543GC,
                         sizeof(DEVMAN_ID_E1000_82543GC) /
                             sizeof(DEVMAN_ID_E1000_82543GC[0]));
}

static bool match_pcnet(const struct device_info *dev, void *ctx)
{
  (void)ctx;
  return match_pci_table(dev, DEVMAN_ID_PCNET,
                         sizeof(DEVMAN_ID_PCNET) / sizeof(DEVMAN_ID_PCNET[0]));
}

static bool match_ar9285(const struct device_info *dev, void *ctx)
{
  (void)ctx;
  return match_pci_table(dev, DEVMAN_ID_AR9285,
                         sizeof(DEVMAN_ID_AR9285) /
                             sizeof(DEVMAN_ID_AR9285[0]));
}

static bool match_ahci(const struct device_info *dev, void *ctx)
{
  (void)ctx;
  return match_pci_table(dev, DEVMAN_ID_AHCI,
                         sizeof(DEVMAN_ID_AHCI) / sizeof(DEVMAN_ID_AHCI[0]));
}

static bool match_nvme(const struct device_info *dev, void *ctx)
{
  (void)ctx;
  return match_pci_table(dev, DEVMAN_ID_NVME,
                         sizeof(DEVMAN_ID_NVME) / sizeof(DEVMAN_ID_NVME[0]));
}

static bool match_xhci(const struct device_info *dev, void *ctx)
{
  (void)ctx;
  return match_pci_table(dev, DEVMAN_ID_XHCI,
                         sizeof(DEVMAN_ID_XHCI) / sizeof(DEVMAN_ID_XHCI[0]));
}

static bool match_ehci(const struct device_info *dev, void *ctx)
{
  (void)ctx;
  return match_pci_table(dev, DEVMAN_ID_EHCI,
                         sizeof(DEVMAN_ID_EHCI) / sizeof(DEVMAN_ID_EHCI[0]));
}

static bool match_hda(const struct device_info *dev, void *ctx)
{
  (void)ctx;
  return match_pci_table(dev, DEVMAN_ID_HDA,
                         sizeof(DEVMAN_ID_HDA) / sizeof(DEVMAN_ID_HDA[0]));
}

static bool match_svga(const struct device_info *dev, void *ctx)
{
  (void)ctx;
  return match_pci_table(dev, DEVMAN_ID_VMWARE_SVGA,
                         sizeof(DEVMAN_ID_VMWARE_SVGA) / sizeof(DEVMAN_ID_VMWARE_SVGA[0]));
}

static int devman_claim_probe(const struct device_info *dev)
{
  (void)dev;
  return 0;
}

static struct device_driver g_drv_e1000 = {
    "e1000-82540em",
    DEVICE_TYPE_PCI,
    CLASS_NETWORK,
    match_e1000,
    devman_claim_probe,
    NULL,
    DEVMAN_ID_E1000_82540EM,
    sizeof(DEVMAN_ID_E1000_82540EM) / sizeof(DEVMAN_ID_E1000_82540EM[0]),
    NULL,
    NULL,
};

static struct device_driver g_drv_e1000_gc = {
    "e1000-82543gc",
    DEVICE_TYPE_PCI,
    CLASS_NETWORK,
    match_e1000_gc,
    devman_claim_probe,
    NULL,
    DEVMAN_ID_E1000_82543GC,
    sizeof(DEVMAN_ID_E1000_82543GC) / sizeof(DEVMAN_ID_E1000_82543GC[0]),
    NULL,
    NULL,
};

static struct device_driver g_drv_pcnet = {
    "pcnet-am79c970a",
    DEVICE_TYPE_PCI,
    CLASS_NETWORK,
    match_pcnet,
    devman_claim_probe,
    NULL,
    DEVMAN_ID_PCNET,
    sizeof(DEVMAN_ID_PCNET) / sizeof(DEVMAN_ID_PCNET[0]),
    NULL,
    NULL,
};

static struct device_driver g_drv_ar9285 = {
    "ar9285",
    DEVICE_TYPE_PCI,
    CLASS_NETWORK,
    match_ar9285,
    devman_claim_probe,
    NULL,
    DEVMAN_ID_AR9285,
    sizeof(DEVMAN_ID_AR9285) / sizeof(DEVMAN_ID_AR9285[0]),
    NULL,
    NULL,
};

static struct device_driver g_drv_ahci = {
    "ahci",
    DEVICE_TYPE_PCI,
    CLASS_MASS_STORAGE,
    match_ahci,
    devman_claim_probe,
    NULL,
    DEVMAN_ID_AHCI,
    sizeof(DEVMAN_ID_AHCI) / sizeof(DEVMAN_ID_AHCI[0]),
    NULL,
    NULL,
};

static struct device_driver g_drv_nvme = {
    "nvme",
    DEVICE_TYPE_PCI,
    CLASS_MASS_STORAGE,
    match_nvme,
    devman_claim_probe,
    NULL,
    DEVMAN_ID_NVME,
    sizeof(DEVMAN_ID_NVME) / sizeof(DEVMAN_ID_NVME[0]),
    NULL,
    NULL,
};

static struct device_driver g_drv_xhci = {
    "xhci",
    DEVICE_TYPE_PCI,
    CLASS_USB,
    match_xhci,
    devman_claim_probe,
    NULL,
    DEVMAN_ID_XHCI,
    sizeof(DEVMAN_ID_XHCI) / sizeof(DEVMAN_ID_XHCI[0]),
    NULL,
    NULL,
};

static struct device_driver g_drv_ehci = {
    "ehci",
    DEVICE_TYPE_PCI,
    CLASS_USB,
    match_ehci,
    devman_claim_probe,
    NULL,
    DEVMAN_ID_EHCI,
    sizeof(DEVMAN_ID_EHCI) / sizeof(DEVMAN_ID_EHCI[0]),
    NULL,
    NULL,
};

static struct device_driver g_drv_hda = {
    "hda-audio",
    DEVICE_TYPE_PCI,
    CLASS_AUDIO,
    match_hda,
    devman_claim_probe,
    NULL,
    DEVMAN_ID_HDA,
    sizeof(DEVMAN_ID_HDA) / sizeof(DEVMAN_ID_HDA[0]),
    NULL,
    NULL,
};

static struct device_driver g_drv_svga = {
    "vmware-svga",
    DEVICE_TYPE_PCI,
    CLASS_DISPLAY,
    match_svga,
    devman_claim_probe,
    NULL,
    DEVMAN_ID_VMWARE_SVGA,
    sizeof(DEVMAN_ID_VMWARE_SVGA) / sizeof(DEVMAN_ID_VMWARE_SVGA[0]),
    NULL,
    NULL,
};

void devman_register_builtin_drivers(void)
{
  if (g_builtin_registered)
    return;
  g_builtin_registered = true;
  if (IS_ENABLED(CONFIG_E1000))
    devman_register_driver(&g_drv_e1000);
  if (IS_ENABLED(CONFIG_E1000_82543GC))
    devman_register_driver(&g_drv_e1000_gc);
  if (IS_ENABLED(CONFIG_PCNET))
    devman_register_driver(&g_drv_pcnet);
  if (IS_ENABLED(CONFIG_ATH9K))
    devman_register_driver(&g_drv_ar9285);
  if (IS_ENABLED(CONFIG_SATA_AHCI))
    devman_register_driver(&g_drv_ahci);
  devman_register_driver(&g_drv_nvme);
  if (IS_ENABLED(CONFIG_USB_XHCI))
    devman_register_driver(&g_drv_xhci);
  if (IS_ENABLED(CONFIG_USB_EHCI))
    devman_register_driver(&g_drv_ehci);
  if (IS_ENABLED(CONFIG_SND_HDA))
    devman_register_driver(&g_drv_hda);
  if (IS_ENABLED(CONFIG_VMSVGA))
    devman_register_driver(&g_drv_svga);
  klog(KLOG_INFO, "devman: builtin drivers registered");
}

uint32_t devman_bound_count(void)
{
  uint32_t bound = 0;
  for (uint32_t i = 0; i < g_device_count; i++)
    if (g_devices[i].driver_bound)
      bound++;
  return bound;
}

uint32_t devman_unbound_count(void)
{
  uint32_t bound = devman_bound_count();
  return g_device_count >= bound ? g_device_count - bound : 0;
}

static bool devman_load_so(struct device_driver *drv, const char *path)
{
  const void *data = 0;
  uint64_t size = 0;
  uint64_t phys = 0;
  uint64_t pages = 0;
  bool owned = false;
  const void *ram = 0;
  uint32_t ram_size = 0;
  if (initramfs_find(path, &ram, &ram_size))
  {
    data = ram;
    size = ram_size;
  }
  else
  {
    int32_t fd = vfs_open(path);
    if (fd < 0)
      return false;
    struct file_stat_info st = {0};
    uint64_t blob = 0;
    if (vfs_stat(path, &st) >= 0)
      blob = st.size;
    if (!blob)
    {
      vfs_close(fd);
      return false;
    }
    pages = (blob + PMM_PAGE_SIZE - 1) / PMM_PAGE_SIZE;
    phys = pmm_allocate_contiguous(pages);
    if (!phys)
    {
      vfs_close(fd);
      return false;
    }
    uint8_t *buf = (uint8_t *)pmm_physical_to_virtual(phys);
    uint64_t done = 0;
    bool bad = false;
    while (done < blob)
    {
      uint64_t left = blob - done;
      uint32_t want =
          left > DEVMAN_SO_CHUNK ? DEVMAN_SO_CHUNK : (uint32_t)left;
      int32_t got = vfs_read(fd, buf + done, want);
      if (got <= 0)
      {
        bad = true;
        break;
      }
      done += (uint64_t)got;
    }
    vfs_close(fd);
    if (bad || done != blob)
    {
      pmm_free_contiguous(phys, pages);
      return false;
    }
    data = buf;
    size = done;
    owned = true;
  }
  bool ok = false;
  if (kmod_syms_ready())
  {
    ok = kmod_load_so(drv->name, data, size) != 0;
    if (!ok)
      klogf(KLOG_WARN, "devman: .so probe failed for '%s'", path);
  }
  else
  {
    klogf(KLOG_DEBUG, "devman: ksyms not ready, skip '%s'", path);
  }
  if (owned)
    pmm_free_contiguous(phys, pages);
  return ok;
}

static char *devman_so_path(const char *elf, const char *directory,
                            const char *subdirectory)
{
  size_t len = strlen(elf);
  if (len < 5 || strcmp(elf + len - 4, ".elf") != 0)
    return 0;
  const char *base = elf;
  for (const char *c = elf; *c; c++)
    if (*c == '/')
      base = c + 1;
  size_t dir_len = strlen(directory);
  size_t sub_len = subdirectory ? strlen(subdirectory) + 1 : 0;
  size_t base_len = strlen(base) - 4;
  char *out = kmalloc(dir_len + 1 + sub_len + base_len + 4);
  if (!out)
    return 0;
  size_t at = 0;
  memcpy(out, directory, dir_len);
  at = dir_len;
  out[at++] = '/';
  if (subdirectory)
  {
    memcpy(out + at, subdirectory, sub_len - 1);
    at += sub_len - 1;
    out[at++] = '/';
  }
  memcpy(out + at, base, base_len);
  memcpy(out + at + base_len, ".so", 4);
  return out;
}

static bool devman_probe_so(struct device_driver *drv)
{
  if (!drv->module_path)
    return false;
  const char *versions[] = {kernel_version, 0};
  for (uint32_t d = 0; d < sizeof(versions) / sizeof(versions[0]); d++)
  {
    char *path = devman_so_path(drv->module_path, "/lib/modules", versions[d]);
    if (!path)
      return false;
    bool loaded = devman_load_so(drv, path);
    kfree(path);
    if (loaded)
      return true;
  }
  return false;
}

bool devman_load_module(const char *name, const char *elf_path)
{
  struct device_driver driver;
  memset(&driver, 0, sizeof(driver));
  driver.name = name;
  driver.module_path = elf_path;
  return devman_probe_so(&driver);
}

void devman_autoload(void)
{
  if (!g_enumerated)
    devman_enumerate();
  devman_register_builtin_drivers();
  devman_driver_probe_all();
  struct device_driver *drv = g_drivers;
  while (drv)
  {
    if (drv->module_path)
    {
      const void *addr = 0;
      uint64_t size = 0;
      if (boot_get_module(drv->module_path, &addr, &size))
        klogf(KLOG_INFO, "devman: module '%s' staged for '%s' (%llu bytes)",
              drv->module_path, drv->name, (unsigned long long)size);
      else
        klogf(KLOG_DEBUG,
              "devman: no staged module for '%s' (%s); builtin path", drv->name,
              drv->module_path);
      devman_probe_so(drv);
    }
    drv = drv->next;
  }
  klogf(KLOG_OK, "devman: autoload done total=%u bound=%u unbound=%u",
        g_device_count, devman_bound_count(), devman_unbound_count());
}

bool devman_is_ready(void) { return g_enumerated || g_device_count > 0; }

void devman_dump(void)
{
  if (!g_enumerated)
    devman_enumerate();
  klogf(KLOG_INFO, "devman: device registry dump (%u devices)", g_device_count);
  for (uint32_t i = 0; i < g_device_count; i++)
  {
    const struct device_info *d = &g_devices[i];
    const char *tname = devman_device_type_name(d->type);
    klogf(KLOG_INFO,
          "devman: [%u] type=%s class=%d name='%s' enabled=%d bound=%d", i,
          tname, d->device_class, d->name, d->enabled, d->driver_bound);
    if (d->type == DEVICE_TYPE_PCI)
    {
      klogf(KLOG_DEBUG,
            "  PCI: %04x:%04x bus=%u slot=%u func=%u class=%02x:%02x:%02x "
            "rev=%02x",
            d->pci.vendor_id, d->pci.device_id, d->pci.bus, d->pci.slot,
            d->pci.function, d->pci.class_code, d->pci.subclass,
            d->pci.programming_interface, d->pci.revision);
    }
    if ((d->type == DEVICE_TYPE_ACPI || d->type == DEVICE_TYPE_I2C) &&
        d->acpi.hid[0])
    {
      klogf(KLOG_DEBUG, "  ACPI: HID='%s'", d->acpi.hid);
    }
    if (d->type == DEVICE_TYPE_I2C)
    {
      klogf(KLOG_DEBUG, "  I2C: addr=0x%x speed=%u controller='%s'",
            d->i2c.address, d->i2c.speed_hz, d->i2c.controller);
    }
    if (d->irq_count > 0)
    {
      klogf(KLOG_DEBUG, "  IRQ: count=%u lines=", d->irq_count);
      for (uint32_t j = 0; j < d->irq_count && j < 4; j++)
      {
        klogf(KLOG_DEBUG, " %u", d->irq_lines[j]);
      }
    }
  }
}

const char *devman_device_type_name(enum device_type type)
{
  switch (type)
  {
  case DEVICE_TYPE_PCI:
    return "PCI";
  case DEVICE_TYPE_ACPI:
    return "ACPI";
  case DEVICE_TYPE_ISA:
    return "ISA";
  case DEVICE_TYPE_UART:
    return "UART";
  case DEVICE_TYPE_IRQ:
    return "IRQ";
  case DEVICE_TYPE_I2C:
    return "I2C";
  case DEVICE_TYPE_SPI:
    return "SPI";
  default:
    return "UNKNOWN";
  }
}

const char *devman_device_class_name(enum device_class cls)
{
  switch (cls)
  {
  case CLASS_MASS_STORAGE:
    return "mass_storage";
  case CLASS_NETWORK:
    return "network";
  case CLASS_DISPLAY:
    return "display";
  case CLASS_AUDIO:
    return "audio";
  case CLASS_INPUT:
    return "input";
  case CLASS_BRIDGE:
    return "bridge";
  case CLASS_SERIAL:
    return "serial";
  case CLASS_USB:
    return "usb";
  case CLASS_WIRELESS:
    return "wireless";
  case CLASS_POWER:
    return "power";
  case CLASS_SENSOR:
    return "sensor";
  default:
    return "none";
  }
}

uint32_t devman_get_pci_device_count(void)
{
  if (!g_enumerated)
    devman_enumerate();
  return g_pci_count;
}

uint32_t devman_get_acpi_device_count(void)
{
  if (!g_enumerated)
    devman_enumerate();
  return g_acpi_count;
}
