#include "fat32_abi.h"
#include "../fs_registry.h"
#include "../vfs_mount.h"
#include "../../io/storage/block_device.h"
#include "../../kernel/diagnostics/klog.h"
#include "../../lib/string.h"

extern const struct vfs_fs_ops fat32_ops;
void *fat32_attach(uint32_t device_index, uint32_t partition_lba);

#define FAT32_MAX_DEVICES 8
#define GPT_MAX_ENTRIES 128

static const uint8_t esp_type_guid[16] = {0x28, 0x73, 0x2A, 0xC1, 0x1F, 0xF8,
                                          0xD2, 0x11, 0xBA, 0x4B, 0x00, 0xA0,
                                          0xC9, 0x3E, 0xC9, 0x3B};

static uint8_t gpt_sector[BLOCK_SECTOR_SIZE] __attribute__((aligned(4096)));

static uint32_t read_u32(const uint8_t *p) {
  return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
         ((uint32_t)p[3] << 24);
}

static uint64_t read_u64(const uint8_t *p) {
  return (uint64_t)read_u32(p) | ((uint64_t)read_u32(p + 4) << 32);
}

static uint32_t find_esp(uint32_t device) {
  if (!block_device_raw_run(device, false, 1, gpt_sector, 1))
    return 0;
  if (memcmp(gpt_sector, "EFI PART", 8) != 0)
    return 0;
  uint64_t table = read_u64(gpt_sector + 72);
  uint32_t count = read_u32(gpt_sector + 80);
  uint32_t size = read_u32(gpt_sector + 84);
  if (size < 128 || size > BLOCK_SECTOR_SIZE || table == 0 ||
      table > UINT32_MAX)
    return 0;
  if (count > GPT_MAX_ENTRIES)
    count = GPT_MAX_ENTRIES;
  uint32_t per_sector = BLOCK_SECTOR_SIZE / size;
  for (uint32_t i = 0; i < count; i++) {
    if (i % per_sector == 0 &&
        !block_device_raw_run(device, false,
                              (uint32_t)table + i / per_sector, gpt_sector, 1))
      return 0;
    const uint8_t *entry = gpt_sector + (i % per_sector) * size;
    if (memcmp(entry, esp_type_guid, 16) != 0)
      continue;
    uint64_t first = read_u64(entry + 32);
    if (first && first <= UINT32_MAX)
      return (uint32_t)first;
  }
  return 0;
}

static bool mount_esp(uint32_t device, uint32_t esp);

static bool fat32_mount_boot(void) {
  static bool tried;
  if (tried)
    return false;
  tried = true;
  uint32_t devices = block_device_count();
  if (devices > FAT32_MAX_DEVICES)
    devices = FAT32_MAX_DEVICES;
  uint32_t device = 0;
  uint32_t esp = 0;
  for (; device < devices; device++) {
    esp = find_esp(device);
    if (esp)
      break;
  }
  if (!esp) {
    klog(KLOG_INFO, "fat32: no EFI system partition found");
    return false;
  }
  return mount_esp(device, esp);
}

static bool fat32_mount_boot_device(uint32_t device) {
  uint32_t esp = find_esp(device);
  if (!esp) {
    klogf(KLOG_WARN, "fat32: dev %u has no EFI system partition", device);
    return false;
  }
  return mount_esp(device, esp);
}

static bool fat32_attached;
static uint32_t fat32_attached_device;
static uint32_t fat32_attached_lba;
static const struct vfs_fs_ops *fat32_attached_ops;
static void *fat32_attached_context;

static bool open_device(uint32_t device, bool force,
                        const struct vfs_fs_ops **ops, void **context) {
  uint32_t esp = find_esp(device);
  if (!esp)
    return false;
  if (fat32_attached && !force) {
    if (fat32_attached_device != device || fat32_attached_lba != esp)
      return false;
    *ops = fat32_attached_ops;
    *context = fat32_attached_context;
    return true;
  }
  void *volume = fat32_attach(device, esp);
  if (!volume) {
    klogf(KLOG_WARN, "fat32: dev %u lba %u is not a FAT32 volume", device, esp);
    return false;
  }
  fat32_attached = true;
  fat32_attached_device = device;
  fat32_attached_lba = esp;
  fat32_attached_ops = &fat32_ops;
  fat32_attached_context = volume;
  *ops = fat32_attached_ops;
  *context = volume;
  return true;
}

static bool fat32_open_named_device(const char *name,
                                    const struct vfs_fs_ops **ops,
                                    void **context) {
  int32_t device = block_device_find(name);
  if (device < 0)
    return false;
  return open_device((uint32_t)device, false, ops, context);
}

static bool mount_esp(uint32_t device, uint32_t esp) {
  const struct vfs_fs_ops *ops;
  void *context;
  if (!open_device(device, true, &ops, &context)) {
    klogf(KLOG_WARN, "fat32: dev %u lba %u cannot be mounted on /boot", device,
          esp);
    return false;
  }
  if (vfs_mount_replace("/boot", ops, context, "esp", 0) < 0) {
    klog(KLOG_WARN, "fat32: cannot mount /boot");
    return false;
  }
  klogf(KLOG_OK, "fat32: ESP (dev %u, lba %u) mounted on /boot (rw)", device,
        esp);
  return true;
}

static struct fs_driver fat32_driver = {
    .name = "fat32",
    .alias = "vfat",
    .ops = &fat32_ops,
    .open_device = fat32_open_named_device,
    .mount_boot = fat32_mount_boot,
    .mount_boot_device = fat32_mount_boot_device,
};

void module_init(void) { (void)register_filesystem(&fat32_driver); }
