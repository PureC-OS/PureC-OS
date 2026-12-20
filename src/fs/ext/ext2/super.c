#include "include/ext2_types.h"
#include "include/ext2_block.h"
#include "include/ext2_super.h"
#include "../../../lib/string.h"

bool ext2_super_parse(const uint8_t *sb, struct ext2_volume *out)
{
    uint16_t magic = ext2_read_u16(sb + 56);
    if (magic != EXT2_MAGIC)
    {
        return false;
    }
    uint32_t log_block_size = ext2_read_u32(sb + 24);
    uint32_t blocks_per_group = ext2_read_u32(sb + 32);
    uint32_t inodes_per_group = ext2_read_u32(sb + 40);
    uint32_t total_blocks = ext2_read_u32(sb + 4);
    uint32_t total_inodes = ext2_read_u32(sb + 0);
    uint32_t first_data_block = ext2_read_u32(sb + 20);
    uint16_t inode_size = ext2_read_u16(sb + 88);
    if (inode_size == 0)
    {
        inode_size = 128;
    }
    if (log_block_size > 2)
    {
        return false;
    }
    uint32_t block_size = 1024U << log_block_size;
    if (blocks_per_group == 0 || inodes_per_group == 0 || total_blocks == 0)
    {
        return false;
    }
    out->block_size = block_size;
    out->blocks_per_group = blocks_per_group;
    out->inodes_per_group = inodes_per_group;
    out->total_blocks = total_blocks;
    out->total_inodes = total_inodes;
    out->first_data_block = first_data_block;
    out->inode_size = inode_size;
    out->groups_count = (total_blocks + blocks_per_group - 1) / blocks_per_group;
    if (out->groups_count == 0)
    {
        out->groups_count = 1;
    }
    uint32_t ipb = block_size / inode_size;
    out->inodes_per_block = ipb ? ipb : 1;
    if (out->groups_count > 300000)
    {
        return false;
    }
    if (ext2_read_u32(sb + 76) >= 1)
        memcpy(out->uuid, sb + 104, 16);
    else
        memset(out->uuid, 0, 16);
    return true;
}

bool ext2_super_read_raw(struct fs_source *source, uint8_t *sb)
{
    return fs_source_read(source, 1024 / BLOCK_SECTOR_SIZE, sb, EXT2_SUPER_BYTES / BLOCK_SECTOR_SIZE);
}

bool ext2_super_load(struct ext2_volume *vol)
{
    uint8_t sb[EXT2_SUPER_BYTES];
    if (!ext2_super_read_raw(&vol->source, sb))
    {
        return false;
    }
    if (!ext2_super_parse(sb, vol))
    {
        return false;
    }
    vol->partition_lba = vol->source.lba;
    return true;
}

static bool super_sector(uint32_t offset, uint32_t *sector, uint32_t *in_sector)
{
    if (offset + 4 > 1024)
        return false;
    uint32_t byte = 1024 + offset;
    *sector = byte / BLOCK_SECTOR_SIZE;
    *in_sector = byte % BLOCK_SECTOR_SIZE;
    return *in_sector + 4 <= BLOCK_SECTOR_SIZE;
}

bool ext2_super_get_u32(struct ext2_volume *vol, uint32_t offset, uint32_t *value)
{
    uint32_t sector, at;
    uint8_t buffer[BLOCK_SECTOR_SIZE];
    if (!super_sector(offset, &sector, &at) || !fs_source_read(&vol->source, sector, buffer, 1))
        return false;
    *value = ext2_read_u32(buffer + at);
    return true;
}

bool ext2_super_set_u32(struct ext2_volume *vol, uint32_t offset, uint32_t value)
{
    uint32_t sector, at;
    uint8_t buffer[BLOCK_SECTOR_SIZE];
    if (!super_sector(offset, &sector, &at) || !fs_source_read(&vol->source, sector, buffer, 1))
        return false;
    ext2_write_u32(buffer + at, value);
    return fs_source_write(&vol->source, sector, buffer, 1);
}
