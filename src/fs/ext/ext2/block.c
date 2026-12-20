#include "include/ext2_types.h"
#include "include/ext2_block.h"
#include "include/ext2_bcache.h"
#include "include/ext2_inode.h"
#include "../../../io/storage/block_device.h"
#include "../../../kernel/diagnostics/klog.h"
#include "../../../mm/kmalloc.h"

bool ext2_volume_scratch_alloc(struct ext2_volume *vol)
{
    size_t bytes = BLOCK_SECTOR_SIZE + (size_t)EXT2_SCRATCH_SLOTS * vol->block_size;
    vol->scratch = kzalloc(bytes);
    return vol->scratch != 0;
}

uint8_t *ext2_scratch_slot(struct ext2_volume *vol, uint32_t slot)
{
    return vol->scratch + BLOCK_SECTOR_SIZE + (size_t)slot * vol->block_size;
}

uint8_t *ext2_scratch_sector(struct ext2_volume *vol)
{
    return vol->scratch;
}

uint8_t *ext2_scratch_block(struct ext2_volume *vol)
{
    return ext2_scratch_slot(vol, 0);
}

uint8_t *ext2_scratch_block2(struct ext2_volume *vol)
{
    return ext2_scratch_slot(vol, 1);
}

uint8_t *ext2_scratch_block3(struct ext2_volume *vol)
{
    return ext2_scratch_slot(vol, 2);
}

uint8_t *ext2_scratch_group(struct ext2_volume *vol)
{
    return ext2_scratch_slot(vol, 3);
}

uint8_t *ext2_scratch_single(struct ext2_volume *vol)
{
    return ext2_scratch_slot(vol, 4);
}

uint8_t *ext2_scratch_dind(struct ext2_volume *vol)
{
    return ext2_scratch_slot(vol, 5);
}

uint8_t *ext2_scratch_tind(struct ext2_volume *vol)
{
    return ext2_scratch_slot(vol, 6);
}

uint8_t *ext2_scratch_indirect(struct ext2_volume *vol)
{
    return ext2_scratch_slot(vol, 7);
}

uint8_t *ext2_scratch_table(struct ext2_volume *vol)
{
    return ext2_scratch_slot(vol, 8);
}

uint8_t *ext2_scratch_data(struct ext2_volume *vol)
{
    return ext2_scratch_slot(vol, 9);
}

uint16_t ext2_read_u16(const uint8_t *p)
{
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

uint32_t ext2_read_u32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

void ext2_write_u16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

void ext2_write_u32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static bool block_number_valid(struct ext2_volume *vol, uint32_t block)
{
    if (!vol->mounted || !vol->total_blocks)
        return false;
    if (block >= vol->total_blocks)
        return false;
    uint64_t spb = vol->block_size / BLOCK_SECTOR_SIZE;
    if (!spb)
        return false;
    if ((uint64_t)block * spb > (uint64_t)0xFFFFFFFFU - vol->partition_lba)
        return false;
    return true;
}

bool ext2_read_block(struct ext2_volume *vol, uint32_t block, void *out)
{
    if (!block_number_valid(vol, block))
    {
        return false;
    }
    return ext2_bcache_read(vol, block, out);
}

bool ext2_write_block(struct ext2_volume *vol, uint32_t block, const void *in)
{
    if (!block_number_valid(vol, block))
    {
        klogf(KLOG_ERROR,
              "ext2: reject wild block write block=%u total=%u", block,
              vol->total_blocks);
        return false;
    }
    return ext2_bcache_write(vol, block, in, 1);
}

bool ext2_write_blocks(struct ext2_volume *vol, uint32_t block, const void *in, uint32_t count)
{
    if (!count)
        return true;
    if (!block_number_valid(vol, block) || !block_number_valid(vol, block + count - 1))
    {
        klogf(KLOG_ERROR,
              "ext2: reject wild run write block=%u count=%u total=%u", block,
              count, vol->total_blocks);
        return false;
    }
    return ext2_bcache_write(vol, block, in, count);
}

bool ext2_group_write(struct ext2_volume *vol, uint32_t group, const uint8_t *gd)
{
    uint32_t gd_block = (vol->block_size == 1024) ? 2 : 1;
    uint32_t per = vol->block_size / 32;
    uint32_t block = gd_block + group / per;
    uint32_t idx = group % per;
    if (!ext2_read_block(vol, block, ext2_scratch_group(vol)))
        return false;
    for (int i = 0; i < 32; i++)
        ext2_scratch_group(vol)[idx * 32 + i] = gd[i];
    return ext2_write_block(vol, block, ext2_scratch_group(vol));
}

bool ext2_write_inode(struct ext2_volume *vol, uint32_t ino, const uint8_t *in)
{
    if (ino == 0 || ino > vol->total_inodes)
        return false;
    uint32_t group = (ino - 1) / vol->inodes_per_group;
    uint32_t index = (ino - 1) % vol->inodes_per_group;
    uint8_t gd[32];
    uint32_t gd_block = (vol->block_size == 1024) ? 2 : 1;
    uint32_t per = vol->block_size / 32;
    uint32_t b = gd_block + group / per;
    uint32_t idx = group % per;
    if (!ext2_read_block(vol, b, ext2_scratch_block(vol)))
        return false;
    for (int i = 0; i < 32; i++)
        gd[i] = ext2_scratch_block(vol)[idx * 32 + i];
    uint32_t table = ext2_read_u32(gd + 8);
    uint32_t blk_off = index / vol->inodes_per_block;
    uint32_t off = (index % vol->inodes_per_block) * vol->inode_size;
    uint32_t block = table + blk_off;
    if (!ext2_read_block(vol, block, ext2_scratch_block(vol)))
        return false;
    for (uint32_t i = 0; i < vol->inode_size; i++)
        ext2_scratch_block(vol)[off + i] = in[i];
    return ext2_write_block(vol, block, ext2_scratch_block(vol));
}

static uint32_t ext2_metadata_blocks_per_group(struct ext2_volume *vol)
{
    uint32_t itb = (vol->inodes_per_group + vol->inodes_per_block - 1) / vol->inodes_per_block;
    if (itb == 0)
        itb = 1;
    return 2 + itb;
}

static uint32_t ext2_group_reserved_blocks(struct ext2_volume *vol, uint32_t group)
{
    uint32_t meta = ext2_metadata_blocks_per_group(vol);
    if (group != 0)
        return meta;
    uint32_t bsz = vol->block_size ? vol->block_size : 1024;
    uint32_t gd_blocks =
        (vol->groups_count * 32 + bsz - 1) / bsz;
    return 2 + gd_blocks + meta + 1;
}

static uint32_t ext2_group_end(struct ext2_volume *vol, uint32_t g, uint32_t groups)
{
    uint32_t end = vol->blocks_per_group;
    if (g == groups - 1)
    {
        uint32_t rem = vol->total_blocks % vol->blocks_per_group;
        if (rem)
            end = rem;
    }
    if (end > vol->block_size * 8)
        end = vol->block_size * 8;
    return end;
}

static uint32_t ext2_alloc_run_internal(struct ext2_volume *vol, uint32_t want, uint32_t *count, bool zero)
{
    uint32_t groups = vol->groups_count;
    if (groups == 0)
        groups = 1;
    if (want == 0)
        want = 1;
    for (uint32_t g = 0; g < groups; g++)
    {
        uint8_t gd[32];
        if (!ext2_group_desc_read(vol, g, gd))
            continue;
        if (ext2_read_u16(gd + 12) == 0)
            continue;
        uint32_t bmb = ext2_read_u32(gd);
        if (!bmb)
            continue;
        uint8_t bmp[4096];
        if (!ext2_read_block(vol, bmb, bmp))
            continue;
        uint32_t start = ext2_group_reserved_blocks(vol, g);
        uint32_t end = ext2_group_end(vol, g, groups);
        for (uint32_t b = start; b < end; b++)
        {
            if (bmp[b / 8] & (1u << (b % 8)))
                continue;
            uint32_t n = 0;
            while (b + n < end && n < want &&
                   (bmp[(b + n) / 8] & (1u << ((b + n) % 8))) == 0)
            {
                bmp[(b + n) / 8] |= (uint8_t)(1u << ((b + n) % 8));
                n++;
            }
            if (!ext2_write_block(vol, bmb, bmp))
                return 0;
            uint16_t free = ext2_read_u16(gd + 12);
            ext2_write_u16(gd + 12, free > n ? (uint16_t)(free - n) : 0);
            ext2_group_write(vol, g, gd);
            uint32_t abs = g * vol->blocks_per_group + b;
            if (zero)
            {
                static const uint8_t zero_block[4096];
                for (uint32_t i = 0; i < n; i++)
                    ext2_write_block(vol, abs + i, zero_block);
            }
            if (count)
                *count = n;
            return abs;
        }
    }
    klogf(KLOG_ERROR, "ext2_alloc_block: no free block groups=%u total=%u", vol->groups_count, vol->total_blocks);
    return 0;
}

uint32_t ext2_alloc_block(struct ext2_volume *vol)
{
    return ext2_alloc_run_internal(vol, 1, 0, true);
}

uint32_t ext2_alloc_block_run(struct ext2_volume *vol, uint32_t want, uint32_t *count)
{
    return ext2_alloc_run_internal(vol, want, count, false);
}

bool ext2_free_block(struct ext2_volume *vol, uint32_t block)
{
    if (block == 0 || block >= vol->total_blocks)
        return false;
    uint32_t g = block / vol->blocks_per_group;
    if (g >= vol->groups_count)
        return false;
    uint32_t off = block % vol->blocks_per_group;
    uint32_t reserved = ext2_group_reserved_blocks(vol, g);
    if (off < reserved)
    {
        klogf(KLOG_WARN, "ext2_free_block: attempt to free reserved block %u", block);
        return false;
    }
    uint8_t gd[32];
    if (!ext2_group_desc_read(vol, g, gd))
        return false;
    uint32_t bmb = ext2_read_u32(gd);
    if (!bmb)
        return false;
    uint8_t bmp[4096];
    if (!ext2_read_block(vol, bmb, bmp))
        return false;
    uint32_t byte = off / 8;
    uint32_t bit = off % 8;
    if (byte >= vol->block_size)
        return false;
    if ((bmp[byte] & (1u << bit)) == 0)
    {
        klogf(KLOG_WARN, "ext2_free_block: block %u already free", block);
        return true;
    }
    bmp[byte] &= (uint8_t)~(1u << bit);
    if (!ext2_write_block(vol, bmb, bmp))
        return false;
    uint16_t free = ext2_read_u16(gd + 12);
    ext2_write_u16(gd + 12, free + 1);
    return ext2_group_write(vol, g, gd);
}

uint32_t ext2_alloc_inode(struct ext2_volume *vol)
{
    uint32_t groups = vol->groups_count;
    if (groups == 0)
        groups = 1;
    for (uint32_t g = 0; g < groups; g++)
    {
        uint8_t gd[32];
        if (!ext2_group_desc_read(vol, g, gd))
            continue;
        uint32_t imb = ext2_read_u32(gd + 4);
        if (!imb)
            continue;
        uint8_t bmp[4096];
        if (!ext2_read_block(vol, imb, bmp))
            continue;
        uint32_t start = (g == 0) ? 11 : 0;
        for (uint32_t i = start; i < vol->inodes_per_group; i++)
        {
            uint32_t byte = i / 8;
            uint32_t bit = i % 8;
            if ((bmp[byte] & (1u << bit)) == 0)
            {
                bmp[byte] |= (1u << bit);
                if (!ext2_write_block(vol, imb, bmp))
                    return 0;
                uint16_t free = ext2_read_u16(gd + 14);
                if (free)
                    ext2_write_u16(gd + 14, free - 1);
                ext2_group_write(vol, g, gd);
                return g * vol->inodes_per_group + i + 1;
            }
        }
    }
    klogf(KLOG_ERROR, "ext2_alloc_inode: no free inode groups=%u", vol->groups_count);
    return 0;
}

bool ext2_free_inode(struct ext2_volume *vol, uint32_t ino)
{
    if (ino == 0 || ino > vol->total_inodes)
        return false;
    if (ino <= 11)
    {
        klogf(KLOG_WARN, "ext2_free_inode: attempt to free reserved inode %u", ino);
        return false;
    }
    uint32_t g = (ino - 1) / vol->inodes_per_group;
    uint32_t idx = (ino - 1) % vol->inodes_per_group;
    uint8_t gd[32];
    if (!ext2_group_desc_read(vol, g, gd))
        return false;
    uint32_t imb = ext2_read_u32(gd + 4);
    if (!imb)
        return false;
    uint8_t bmp[4096];
    if (!ext2_read_block(vol, imb, bmp))
        return false;
    uint32_t byte = idx / 8;
    uint32_t bit = idx % 8;
    if ((bmp[byte] & (1u << bit)) == 0)
    {
        klogf(KLOG_WARN, "ext2_free_inode: inode %u already free", ino);
        return true;
    }
    bmp[byte] &= (uint8_t)~(1u << bit);
    if (!ext2_write_block(vol, imb, bmp))
        return false;
    uint16_t free = ext2_read_u16(gd + 14);
    ext2_write_u16(gd + 14, free + 1);
    if (!ext2_group_write(vol, g, gd))
        return false;
    uint8_t zero[256] = {0};
    return ext2_write_inode(vol, ino, zero);
}
