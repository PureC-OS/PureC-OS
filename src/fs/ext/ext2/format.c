#include "include/ext2_types.h"
#include "include/ext2_block.h"
#include "include/ext2_format.h"
#include "../../../lib/string.h"
#include "../../../kernel/random/krandom.h"

static const uint8_t zero_chunk[32 * 512];

static bool write_zero_sectors(struct fs_source *target, uint32_t sector, uint32_t count)
{
    while (count)
    {
        uint32_t n = count > 32 ? 32 : count;
        if (!fs_source_write(target, sector, zero_chunk, n))
            return false;
        sector += n;
        count -= n;
    }
    return true;
}

int32_t ext2_format_source(const struct fs_source *source)
{
    struct fs_source target = *source;
    uint32_t part_sectors = source->sectors;
    if (part_sectors > 0xFFFFFF00)
        part_sectors = 0xFFFFFF00;
    target.sectors = part_sectors;
    uint32_t total_blocks = part_sectors / (1024 / BLOCK_SECTOR_SIZE);
    if (total_blocks < 128)
        return -13;
    if (total_blocks > 0x7FFFFFFF)
        total_blocks = 0x7FFFFFFF;

    uint32_t blocks_per_group = 8192;
    uint32_t inodes_per_group = 1024;
    uint32_t groups = (total_blocks + blocks_per_group - 1) / blocks_per_group;
    if (groups == 0)
        groups = 1;
    if (groups > 300000)
        groups = 300000;

    uint32_t gd_blocks = (groups * 32 + 1023) / 1024;
    uint32_t bmb0 = 2 + gd_blocks;
    uint32_t imb0 = bmb0 + 1;
    uint32_t itb0 = imb0 + 1;
    uint32_t meta_g0 = 2 + gd_blocks + 1 + 1 + 128;
    uint32_t root_data_block = meta_g0;
    uint32_t meta_g0_alloc = meta_g0 + 1;

    uint32_t meta_blocks_other = 130;

    uint64_t free_blocks_tmp = 0;
    for (uint32_t g = 0; g < groups; g++)
    {
        uint32_t grp_blocks = blocks_per_group;
        if (g == groups - 1)
        {
            uint32_t rem = total_blocks % blocks_per_group;
            if (rem)
                grp_blocks = rem;
        }
        uint32_t meta = (g == 0) ? meta_g0_alloc : meta_blocks_other;
        if (grp_blocks > meta)
            free_blocks_tmp += (grp_blocks - meta);
    }
    if (free_blocks_tmp > UINT32_MAX)
        free_blocks_tmp = UINT32_MAX;

    uint32_t free_inodes_tmp = inodes_per_group * groups - 11;
    uint8_t sb[1024];
    memset(sb, 0, 1024);
    ext2_write_u32(sb + 0, inodes_per_group * groups);
    ext2_write_u32(sb + 4, total_blocks);
    ext2_write_u32(sb + 12, (uint32_t)free_blocks_tmp);
    ext2_write_u32(sb + 16, free_inodes_tmp);
    ext2_write_u32(sb + 20, 1);
    ext2_write_u32(sb + 24, 0);
    ext2_write_u32(sb + 32, blocks_per_group);
    ext2_write_u32(sb + 36, 8192);
    ext2_write_u32(sb + 40, inodes_per_group);
    sb[56] = 0x53;
    sb[57] = 0xEF;
    ext2_write_u16(sb + 58, 1);
    ext2_write_u32(sb + 76, 1);
    ext2_write_u32(sb + 84, 11);
    ext2_write_u16(sb + 88, 128);
    ext2_write_u32(sb + 92, 1);
    krandom_fill(sb + 104, 16);
    sb[104 + 6] = (uint8_t)((sb[104 + 6] & 0x0F) | 0x40);
    sb[104 + 8] = (uint8_t)((sb[104 + 8] & 0x3F) | 0x80);

    uint8_t blk[1024];

    if (!fs_source_write(&target, 2, sb, 2))
        return -1;

    uint32_t current_g = 0;
    for (uint32_t b = 0; b < gd_blocks; b++)
    {
        memset(blk, 0, 1024);
        for (uint32_t i = 0; i < 32 && current_g < groups; i++, current_g++)
        {
            uint32_t bmb, imb, itb;
            uint16_t free_b, free_i;
            if (current_g == 0)
            {
                bmb = bmb0;
                imb = imb0;
                itb = itb0;
                free_b = (blocks_per_group > meta_g0_alloc) ? (uint16_t)(blocks_per_group - meta_g0_alloc) : 0;
                free_i = (uint16_t)(inodes_per_group - 11);
            }
            else
            {
                bmb = current_g * blocks_per_group;
                imb = bmb + 1;
                itb = bmb + 2;
                uint32_t grp_blocks = blocks_per_group;
                if (current_g == groups - 1)
                {
                    uint32_t rem = total_blocks % blocks_per_group;
                    if (rem)
                        grp_blocks = rem;
                }
                free_b = (grp_blocks > meta_blocks_other) ? (uint16_t)(grp_blocks - meta_blocks_other) : 0;
                free_i = (uint16_t)inodes_per_group;
            }
            uint8_t *entry = blk + i * 32;
            ext2_write_u32(entry + 0, bmb);
            ext2_write_u32(entry + 4, imb);
            ext2_write_u32(entry + 8, itb);
            ext2_write_u16(entry + 12, free_b);
            ext2_write_u16(entry + 14, free_i);
            if (current_g == 0)
                ext2_write_u16(entry + 16, 2);
        }
        uint32_t gd_sector = 4 + b * 2;
        if (!fs_source_write(&target, gd_sector, blk, 2))
            return -1;
    }
    memset(blk, 0, 1024);
    for (uint32_t bit = 0; bit < meta_g0_alloc; bit++)
    {
        blk[bit / 8] |= (uint8_t)(1 << (bit % 8));
    }
    if (!fs_source_write(&target, bmb0 * 2, blk, 2))
        return -1;
    memset(blk, 0, 1024);
    for (int i = 0; i < 11; i++)
    {
        blk[i / 8] |= (uint8_t)(1 << (i % 8));
    }
    if (!fs_source_write(&target, imb0 * 2, blk, 2))
        return -1;
    for (uint32_t b = 0; b < 128; b++)
    {
        if (b == 0)
        {
            memset(blk, 0, 1024);
            uint8_t *ino2 = blk + 128;
            ext2_write_u16(ino2 + 0, 0x41ED);
            ext2_write_u32(ino2 + 4, 1024);
            ext2_write_u32(ino2 + 28, 2);
            ext2_write_u32(ino2 + 40, root_data_block);
            ext2_write_u16(ino2 + 26, 2);
            if (!fs_source_write(&target, (itb0 + b) * 2, blk, 2))
                return -1;
        }
    }
    if (!write_zero_sectors(&target, (itb0 + 1) * 2, 127 * 2))
        return -1;

    memset(blk, 0, 1024);
    ext2_write_u32(blk + 0, 2);
    ext2_write_u16(blk + 4, 12);
    blk[6] = 1;
    blk[7] = 2;
    blk[8] = '.';
    ext2_write_u32(blk + 12, 2);
    ext2_write_u16(blk + 16, 1012);
    blk[18] = 2;
    blk[19] = 2;
    blk[20] = '.';
    blk[21] = '.';
    if (!fs_source_write(&target, root_data_block * 2, blk, 2))
        return -1;

    for (uint32_t g = 1; g < groups; g++)
    {
        uint32_t bmb = g * blocks_per_group;
        uint32_t imb = bmb + 1;
        uint32_t itb = bmb + 2;

        memset(blk, 0, 1024);
        for (uint32_t b = 0; b < meta_blocks_other; b++)
            blk[b / 8] |= (uint8_t)(1 << (b % 8));
        if (!fs_source_write(&target, bmb * 2, blk, 2))
            return -1;

        if (!write_zero_sectors(&target, imb * 2, (1 + 128) * 2))
            return -1;
    }

    if (!fs_source_flush(&target))
    {
        return -1;
    }
    return 0;
}
