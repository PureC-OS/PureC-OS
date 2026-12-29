#include "include/ext2_types.h"
#include <uapi/fs/fs_types.h>
#include "include/ext2_time.h"
#include "include/ext2_block.h"
#include "include/ext2_inode.h"
#include "include/ext2_dir.h"
#include "../../../lib/string.h"

int32_t ext2_dir_find(struct ext2_volume *vol, uint32_t dir_ino, const char *name, uint32_t *out_ino, uint8_t *out_type)
{
    uint8_t ibuf[256];
    if (!ext2_inode_read(vol, dir_ino, ibuf))
    {
        return -1;
    }
    uint16_t mode = ext2_read_u16(ibuf);
    if ((mode & 0xF000) != EXT2_S_IFDIR)
    {
        return -7;
    }
    uint32_t size = ext2_read_u32(ibuf + 4);
    uint32_t offset = 0;
    size_t nlen = strlen(name);
    while (offset < size)
    {
        uint32_t logical = offset / vol->block_size;
        uint32_t off = offset % vol->block_size;
        uint32_t block = ext2_inode_block_ptr(vol, ibuf, logical);
        if (block == 0)
        {
            return -2;
        }
        uint8_t *blk = ext2_scratch_block(vol);
        if (!ext2_read_block(vol, block, blk))
        {
            return -1;
        }
        if (off + 8 > vol->block_size)
        {
            offset = (logical + 1) * vol->block_size;
            continue;
        }
        uint8_t *e = blk + off;
        uint32_t ino = ext2_read_u32(e);
        uint16_t rec = ext2_read_u16(e + 4);
        uint8_t nl = e[6];
        if (rec == 0 || rec > vol->block_size - off)
        {
            return -3;
        }
        if (nl > vol->block_size - off - 8)
        {
            return -3;
        }
        if (ino != 0 && ino > vol->total_inodes)
        {
            offset += rec;
            continue;
        }
        if (ino != 0 && nl == nlen && memcmp(e + 8, name, nlen) == 0)
        {
            if (out_ino)
            {
                *out_ino = ino;
            }
            if (out_type)
            {
                *out_type = e[7];
            }
            return 0;
        }
        offset += rec;
    }
    return -2;
}

int32_t ext2_dir_resolve(struct ext2_volume *vol, const char *path, uint32_t *out_ino)
{
    if (!vol->mounted || !path || !path[0])
    {
        return -3;
    }
    const char *p = path;
    while (*p == '/')
    {
        p++;
    }
    if (!*p)
    {
        *out_ino = EXT2_ROOT_INO;
        return 0;
    }
    uint32_t cur = EXT2_ROOT_INO;
    char comp[EXT2_NAME_MAX + 1];
    while (*p)
    {
        uint32_t len = 0;
        while (*p && *p != '/')
        {
            if (len >= EXT2_NAME_MAX)
            {
                return -3;
            }
            comp[len++] = *p++;
        }
        comp[len] = '\0';
        while (*p == '/')
        {
            p++;
        }
        uint32_t next;
        int32_t st = ext2_dir_find(vol, cur, comp, &next, 0);
        if (st < 0)
        {
            return st;
        }
        cur = next;
        if (!*p)
        {
            *out_ino = cur;
            return 0;
        }
        uint8_t ib[256];
        if (!ext2_inode_read(vol, cur, ib))
        {
            return -1;
        }
        uint16_t mode = ext2_read_u16(ib);
        if ((mode & 0xF000) != EXT2_S_IFDIR)
        {
            return -7;
        }
    }
    return -3;
}

int32_t ext2_dir_list(struct ext2_volume *vol, uint32_t dir_ino, struct fs_directory_entry *entries, uint32_t capacity)
{
    uint8_t ibuf[256];
    if (!ext2_inode_read(vol, dir_ino, ibuf))
    {
        return -1;
    }
    uint16_t mode = ext2_read_u16(ibuf);
    if ((mode & 0xF000) != EXT2_S_IFDIR)
    {
        return -7;
    }
    uint32_t size = ext2_read_u32(ibuf + 4);
    uint32_t offset = 0;
    uint32_t count = 0;
    while (offset < size && count < capacity)
    {
        uint32_t logical = offset / vol->block_size;
        uint32_t off = offset % vol->block_size;
        uint32_t block = ext2_inode_block_ptr(vol, ibuf, logical);
        if (block == 0)
        {
            break;
        }
        uint8_t *blk = ext2_scratch_block(vol);
        if (!ext2_read_block(vol, block, blk))
        {
            return -1;
        }
        if (off + 8 > vol->block_size)
        {
            offset = (logical + 1) * vol->block_size;
            continue;
        }
        uint8_t *e = blk + off;
        uint32_t ino = ext2_read_u32(e);
        uint16_t rec = ext2_read_u16(e + 4);
        uint8_t nl = e[6];
        if (rec == 0)
        {
            break;
        }
        if (rec > vol->block_size - off || nl > vol->block_size - off - 8)
        {
            break;
        }
        if (ino != 0 && ino > vol->total_inodes)
        {
            offset += rec;
            continue;
        }
        if (ino != 0)
        {
            if (nl > 0 && nl < FS_DIRECTORY_NAME_CAPACITY)
            {
                bool dot = (nl == 1 && e[8] == '.') || (nl == 2 && e[8] == '.' && e[9] == '.');
                if (!dot)
                {
                    memcpy(entries[count].name, e + 8, nl);
                    entries[count].name[nl] = '\0';
                    uint8_t eib[256];
                    if (ext2_inode_read(vol, ino, eib))
                    {
                        entries[count].size = ext2_read_u32(eib + 4);
                        uint16_t em = ext2_read_u16(eib);
                        entries[count].attributes = ((em & 0xF000) == EXT2_S_IFDIR) ? FS_ATTRIBUTE_DIRECTORY : 0;
                    }
                    else
                    {
                        entries[count].size = 0;
                        entries[count].attributes = 0;
                    }
                    count++;
                    if (count == capacity)
                    {
                        return (int32_t)count;
                    }
                }
            }
        }
        offset += rec;
    }
    return (int32_t)count;
}

int32_t ext2_dir_list_long(struct ext2_volume *vol, uint32_t dir_ino, struct fs_directory_entry_long *entries, uint32_t capacity)
{
    uint8_t ibuf[256];
    if (!ext2_inode_read(vol, dir_ino, ibuf))
    {
        return -1;
    }
    uint16_t mode = ext2_read_u16(ibuf);
    if ((mode & 0xF000) != EXT2_S_IFDIR)
    {
        return -7;
    }
    uint32_t size = ext2_read_u32(ibuf + 4);
    uint32_t offset = 0;
    uint32_t count = 0;
    while (offset < size && count < capacity)
    {
        uint32_t logical = offset / vol->block_size;
        uint32_t off = offset % vol->block_size;
        uint32_t block = ext2_inode_block_ptr(vol, ibuf, logical);
        if (block == 0)
        {
            break;
        }
        uint8_t *blk = ext2_scratch_block(vol);
        if (!ext2_read_block(vol, block, blk))
        {
            return -1;
        }
        if (off + 8 > vol->block_size)
        {
            offset = (logical + 1) * vol->block_size;
            continue;
        }
        uint8_t *e = blk + off;
        uint32_t ino = ext2_read_u32(e);
        uint16_t rec = ext2_read_u16(e + 4);
        uint8_t nl = e[6];
        if (rec == 0)
        {
            break;
        }
        if (rec > vol->block_size - off || nl > vol->block_size - off - 8)
        {
            break;
        }
        if (ino != 0 && ino > vol->total_inodes)
        {
            offset += rec;
            continue;
        }
        if (ino != 0)
        {
            if (nl > 0 && nl < FS_LONG_NAME_CAPACITY)
            {
                bool dot = (nl == 1 && e[8] == '.') || (nl == 2 && e[8] == '.' && e[9] == '.');
                if (!dot)
                {
                    memcpy(entries[count].name, e + 8, nl);
                    entries[count].name[nl] = '\0';
                    entries[count].reserved[0] = 0;
                    entries[count].reserved[1] = 0;
                    entries[count].reserved[2] = 0;
                    uint8_t eib[256];
                    if (ext2_inode_read(vol, ino, eib))
                    {
                        entries[count].size = ext2_read_u32(eib + 4);
                        uint16_t em = ext2_read_u16(eib);
                        entries[count].attributes = ((em & 0xF000) == EXT2_S_IFDIR) ? FS_ATTRIBUTE_DIRECTORY : 0;
                    }
                    else
                    {
                        entries[count].size = 0;
                        entries[count].attributes = 0;
                    }
                    count++;
                    if (count == capacity)
                    {
                        return (int32_t)count;
                    }
                }
            }
        }
        offset += rec;
    }
    return (int32_t)count;
}

int32_t ext2_dir_add_entry(struct ext2_volume *vol, uint32_t dir_ino, const char *name, uint32_t ino, uint8_t file_type)
{
    uint8_t dib[256];
    if (!ext2_inode_read(vol, dir_ino, dib))
        return -1;
    uint32_t nlen = strlen(name);
    if (nlen == 0 || nlen > EXT2_NAME_MAX)
        return -3;
    uint32_t rec_needed = 8 + ((nlen + 3) & ~3);
    uint32_t size = ext2_read_u32(dib + 4);
    uint32_t block_count = (size + vol->block_size - 1) / vol->block_size;
    if (block_count == 0)
        block_count = 1;
    for (uint32_t logical = 0; logical < block_count; logical++)
    {
        uint32_t block = ext2_inode_block_ptr(vol, dib, logical);
        if (block == 0)
            continue;
        uint8_t tmpblk[4096];
        if (!ext2_read_block(vol, block, tmpblk))
            return -1;
        uint32_t off = 0;
        while (off < vol->block_size)
        {
            uint8_t *e = tmpblk + off;
            uint16_t cur = ext2_read_u16(e + 4);
            if (cur == 0 || cur > vol->block_size - off)
                return -3;
            uint32_t e_ino = ext2_read_u32(e);
            uint32_t global = logical * vol->block_size + off;
            if (e_ino == 0)
            {
                if (cur >= rec_needed)
                {
                    ext2_write_u32(e, ino);
                    ext2_write_u16(e + 4, cur);
                    e[6] = (uint8_t)nlen;
                    e[7] = file_type;
                    memcpy(e + 8, name, nlen);
                    for (uint32_t k = 8 + nlen; k < cur; k++)
                        e[k] = 0;
                    return ext2_write_block(vol, block, tmpblk) ? 0 : -1;
                }
            }
            else
            {
                uint8_t nl = e[6];
                uint32_t ideal = 8 + ((nl + 3) & ~3);
                if (global + cur >= size)
                {
                    uint32_t remain = cur - ideal;
                    if (remain >= rec_needed)
                    {
                        ext2_write_u16(e + 4, (uint16_t)ideal);
                        uint8_t *ne = e + ideal;
                        ext2_write_u32(ne, ino);
                        ext2_write_u16(ne + 4, (uint16_t)remain);
                        ne[6] = (uint8_t)nlen;
                        ne[7] = file_type;
                        memcpy(ne + 8, name, nlen);
                        for (uint32_t k = 8 + nlen; k < remain; k++)
                            ne[k] = 0;
                        uint32_t new_size = global + ideal + remain;
                        if (new_size > size)
                        {
                            ext2_write_u32(dib + 4, new_size);
                            uint32_t bsec = ext2_read_u32(dib + 28);
                            ext2_write_inode(vol, dir_ino, dib);
                        }
                        return ext2_write_block(vol, block, tmpblk) ? 0 : -1;
                    }
                }
            }
            off += cur;
        }
    }
    uint32_t logical = block_count;
    uint32_t nb = ext2_alloc_block(vol);
    if (!nb)
        return -4;
    uint8_t newblk[4096];
    memset(newblk, 0, vol->block_size);
    ext2_write_u32(newblk, ino);
    ext2_write_u16(newblk + 4, (uint16_t)vol->block_size);
    newblk[6] = (uint8_t)nlen;
    newblk[7] = file_type;
    memcpy(newblk + 8, name, nlen);
    if (!ext2_write_block(vol, nb, newblk))
    {
        ext2_free_block(vol, nb);
        return -1;
    }
    if (!ext2_inode_read(vol, dir_ino, dib))
    {
        ext2_free_block(vol, nb);
        return -1;
    }
    size = ext2_read_u32(dib + 4);
    if (logical < 12)
    {
        ext2_write_u32(dib + 40 + logical * 4, nb);
    }
    else
    {
        uint32_t per = vol->block_size / 4;
        if (logical < 12 + per)
        {
            uint32_t sind = ext2_read_u32(dib + 40 + 12 * 4);
            if (!sind)
            {
                sind = ext2_alloc_block(vol);
                if (!sind)
                {
                    ext2_free_block(vol, nb);
                    return -4;
                }
                static const uint8_t zero[4096];
                if (!ext2_write_block(vol, sind, zero))
                {
                    ext2_free_block(vol, sind);
                    ext2_free_block(vol, nb);
                    return -1;
                }
                ext2_write_u32(dib + 40 + 12 * 4, sind);
            }
            uint8_t ibuf[4096];
            if (!ext2_read_block(vol, sind, ibuf))
            {
                ext2_free_block(vol, nb);
                return -1;
            }
            ext2_write_u32(ibuf + (logical - 12) * 4, nb);
            if (!ext2_write_block(vol, sind, ibuf))
            {
                ext2_free_block(vol, nb);
                return -1;
            }
        }
        else
        {
            ext2_free_block(vol, nb);
            return -4;
        }
    }
    uint32_t new_size = size + vol->block_size;
    ext2_write_u32(dib + 4, new_size);
    uint32_t bsec = ext2_read_u32(dib + 28);
    ext2_write_u32(dib + 28, bsec + vol->block_size / 512);
    if (!ext2_write_inode(vol, dir_ino, dib))
    {
        ext2_free_block(vol, nb);
        return -1;
    }
    return 0;
}

int32_t ext2_dir_create(struct ext2_volume *vol, uint32_t parent_ino, const char *name)
{
    uint32_t new_ino = ext2_alloc_inode(vol);
    if (!new_ino)
        return -4;
    uint32_t blk = ext2_alloc_block(vol);
    if (!blk)
        return -4;
    uint32_t bsz = vol->block_size;
    if (bsz < 1024)
        bsz = 1024;
    uint8_t ib[256] = {0};
    ext2_write_u16(ib, 0x41ED);
    ext2_write_u16(ib + 2, 0);
    ext2_write_u32(ib + 4, bsz);
    ext2_write_u32(ib + 28, bsz / 512);
    ext2_write_u32(ib + 40, blk);
    ext2_write_u16(ib + EXT2_INODE_LINKS, 2);
    ext2_stamp_new(ib);
    if (!ext2_write_inode(vol, new_ino, ib))
        return -1;
    uint8_t *b = ext2_scratch_block(vol);
    memset(b, 0, bsz);
    ext2_write_u32(b, new_ino);
    ext2_write_u16(b + 4, 12);
    b[6] = 1;
    b[7] = 2;
    b[8] = '.';
    ext2_write_u32(b + 12, parent_ino);
    ext2_write_u16(b + 16, (uint16_t)(bsz - 12));
    b[18] = 2;
    b[19] = 2;
    b[20] = '.';
    b[21] = '.';
    if (!ext2_write_block(vol, blk, b))
        return -1;
    int32_t r = ext2_dir_add_entry(vol, parent_ino, name, new_ino, 2);
    if (r < 0)
        return r;
    uint8_t pb[256];
    if (ext2_inode_read(vol, parent_ino, pb))
    {
        uint16_t links = ext2_read_u16(pb + 26);
        ext2_write_u16(pb + 26, links + 1);
        ext2_write_inode(vol, parent_ino, pb);
    }
    return 0;
}
