#include "fat32.h"
#include "../../vfs/fs_registry.h"

static struct fs_driver fat32_driver = {
    .name = "fat32",
    .alias = "vfat",
    .ops = &fat32_ops,
    .mount = fat32_mount,
    .unmount = fat32_unmount,
    .sync = fat32_sync,
    .busy = fat32_busy,
    .probe = fat32_probe,
};

void module_init(void) { (void)register_filesystem(&fat32_driver); }
