// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 */
#include "include/ext2_swap.h"
#include "include/ext2.h"
#include "include/ext2_block.h"
#include "include/ext2_dir.h"
#include "include/ext2_inode.h"
#include <kernel/klog.h>
#include <mm/kmalloc.h>
#include <mm/swap.h>
#include <uapi/fs/fs_types.h>

bool ext2_inode_pinned(const struct ext2_volume *vol, uint32_t ino)
{
    for (const struct ext2_pin *pin = vol->pins; pin; pin = pin->next)
        if (pin->inode == ino)
            return true;
    return false;
}

void ext2_swap_deactivate(struct ext2_volume *vol, uint32_t ino)
{
    struct ext2_pin **link = &vol->pins;
    while (*link && (*link)->inode != ino)
        link = &(*link)->next;
    struct ext2_pin *pin = *link;
    if (!pin)
        return;
    *link = pin->next;
    kfree(pin);
}

static uint32_t page_block(struct ext2_volume *vol, const uint8_t *ib, uint32_t page,
                           bool *hole)
{
    uint32_t per_page = SWAP_PAGE_BYTES / vol->block_size;
    uint32_t first = ext2_inode_block_ptr(vol, ib, page * per_page);
    bool usable = true;
    for (uint32_t index = 0; index < per_page; index++)
    {
        uint32_t block = index ? ext2_inode_block_ptr(vol, ib, page * per_page + index) : first;
        if (block < vol->first_data_block + 1 || block >= vol->total_blocks)
        {
            *hole = true;
            return 0;
        }
        if (block != first + index)
            usable = false;
    }
    return usable ? first : 0;
}

int32_t ext2_swap_activate(struct ext2_volume *vol, const char *path, uint32_t *ino,
                           uint32_t *device, vfs_swap_page_fn add, void *arg)
{
    if (!vol->mounted || !vol->block_size || SWAP_PAGE_BYTES % vol->block_size)
        return FS_ERROR_UNSUPPORTED;
    int32_t status = ext2_dir_resolve(vol, path, ino);
    if (status < 0)
        return status;
    uint8_t ib[256];
    if (!ext2_inode_read(vol, *ino, ib))
        return FS_ERROR_IO;
    if ((ext2_read_u16(ib) & 0xF000) != EXT2_S_IFREG)
        return FS_ERROR_NOT_FILE;
    if (ext2_inode_pinned(vol, *ino))
        return FS_ERROR_BUSY;
    if (!ext2_volume_sync(vol))
        return FS_ERROR_IO;
    struct ext2_pin *pin = kmalloc(sizeof(*pin));
    if (!pin)
        return FS_ERROR_NO_SPACE;
    pin->inode = *ino;
    pin->next = vol->pins;
    vol->pins = pin;
    *device = vol->source.index;
    uint32_t pages = ext2_read_u32(ib + 4) / SWAP_PAGE_BYTES;
    uint32_t sectors = vol->block_size / BLOCK_SECTOR_SIZE;
    for (uint32_t page = 0; page < pages; page++)
    {
        bool hole = false;
        uint32_t block = page_block(vol, ib, page, &hole);
        if (hole)
        {
            klogf(KLOG_WARN, "ext2: swap file %s has holes", path);
            ext2_swap_deactivate(vol, *ino);
            return FS_ERROR_INVALID;
        }
        if (block && !add(arg, page, vol->partition_lba + block * sectors))
        {
            ext2_swap_deactivate(vol, *ino);
            return FS_ERROR_NO_SPACE;
        }
    }
    return 0;
}
