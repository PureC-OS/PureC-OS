#include "include/ext2_types.h"
#include "include/ext2_time.h"
#include "../types/fs_types.h"
#include "include/ext2_block.h"
#include "include/ext2_inode.h"
#include "include/ext2_dir.h"
#include "include/ext2_file.h"
#include "include/ext2_meta.h"
#include "../../lib/string.h"
#include "../../kernel/diagnostics/klog.h"
#include "../../mm/pmm.h"

static struct ext2_handle *g_handles;
static uint32_t g_handles_capacity;
static uint64_t g_handles_phys;
static uint64_t g_handles_pages;

static bool ext2_handles_ensure(struct ext2_volume *vol, uint32_t want)
{
    if (want < g_handles_capacity)
        return true;
    uint32_t grown = g_handles_capacity ? g_handles_capacity * 2 : EXT2_HANDLES_INITIAL;
    if (grown < want)
        grown = want;
    if (grown > (1u << 20))
        return false;
    uint64_t pages = ((uint64_t)grown * sizeof(struct ext2_handle) + 4095) / 4096;
    uint64_t phys = pmm_allocate_contiguous(pages);
    if (!phys)
        return false;
    struct ext2_handle *tab = (struct ext2_handle *)pmm_physical_to_virtual(phys);
    memset(tab, 0, (size_t)(pages * 4096));
    if (g_handles && g_handles_capacity)
        memcpy(tab, g_handles, (size_t)g_handles_capacity * sizeof(struct ext2_handle));
    if (g_handles_phys)
        pmm_free_contiguous(g_handles_phys, g_handles_pages);
    g_handles = tab;
    g_handles_capacity = (uint32_t)((pages * 4096) / sizeof(struct ext2_handle));
    g_handles_phys = phys;
    g_handles_pages = pages;
    return true;
}

void ext2_file_handles_reset(void)
{
    if (g_handles && g_handles_capacity)
        memset(g_handles, 0, (size_t)g_handles_capacity * sizeof(struct ext2_handle));
}

int32_t ext2_file_open(struct ext2_volume *vol, const char *path)
{
    uint32_t ino;
    int32_t st = ext2_dir_resolve(vol, path, &ino);
    if (st < 0)
    {
        return st;
    }
    uint8_t ib[256];
    if (!ext2_inode_read(vol, ino, ib))
    {
        return -1;
    }
    uint16_t mode = ext2_read_u16(ib);
    if ((mode & 0xF000) == EXT2_S_IFDIR)
    {
        return -6;
    }
    for (int i = 0;; i++)
    {
        if ((uint32_t)i >= g_handles_capacity && !ext2_handles_ensure(vol, (uint32_t)i + 1))
            return -4;
        if (!g_handles[i].used)
        {
            g_handles[i].used = true;
            g_handles[i].inode = ino;
            g_handles[i].size = ext2_read_u32(ib + 4);
            g_handles[i].position = 0;
            return EXT2_DESCRIPTOR_BASE + i;
        }
    }
    return -4;
}

int32_t ext2_file_read(struct ext2_volume *vol, int32_t descriptor, void *buffer, uint32_t count)
{
    int idx = descriptor - EXT2_DESCRIPTOR_BASE;
    if (idx < 0 || (uint32_t)idx >= g_handles_capacity || !g_handles || !g_handles[idx].used)
    {
        return -3;
    }
    if (!buffer && count)
    {
        return -3;
    }
    struct ext2_handle *h = &g_handles[idx];
    uint8_t ib[256];
    if (!ext2_inode_read(vol, h->inode, ib))
    {
        return -1;
    }
    h->size = ext2_read_u32(ib + 4);
    if (h->position >= h->size)
    {
        return 0;
    }
    if (h->position + count > h->size)
    {
        count = h->size - h->position;
    }
    int32_t got = ext2_inode_read_data(vol, ib, h->position, buffer, count);
    if (got > 0)
    {
        h->position += (uint32_t)got;
    }
    return got;
}

int64_t ext2_file_seek(struct ext2_volume *vol, int32_t descriptor, int64_t offset, uint32_t whence)
{
    int idx = descriptor - EXT2_DESCRIPTOR_BASE;
    if (idx < 0 || (uint32_t)idx >= g_handles_capacity || !g_handles || !g_handles[idx].used)
    {
        return -3;
    }
    if (whence != SEEK_SET && whence != SEEK_CUR && whence != SEEK_END)
    {
        return -3;
    }
    struct ext2_handle *h = &g_handles[idx];
    uint8_t seek_ib[256];
    if (whence == SEEK_END && ext2_inode_read(vol, h->inode, seek_ib))
        h->size = ext2_read_u32(seek_ib + 4);
    int64_t base = 0;
    if (whence == SEEK_CUR)
        base = (int64_t)h->position;
    else if (whence == SEEK_END)
        base = (int64_t)h->size;
    int64_t target = base + offset;
    if (target < 0)
    {
        return -3;
    }
    h->position = (uint32_t)(target > 0xFFFFFFFFLL ? 0xFFFFFFFFLL : target);
    return (int64_t)h->position;
}

#define EXT2_WRITE_RUN_MAX 256U

static int32_t ext2_write_data(struct ext2_volume *vol, uint32_t ino, const uint8_t *data, uint32_t size)
{
    uint32_t bsz = vol->block_size;
    uint32_t per = bsz / 4;
    uint8_t ib[256];
    uint8_t old_ib[256];
    if (!ext2_inode_read(vol, ino, ib))
        return -1;
    memcpy(old_ib, ib, 256);
    uint32_t bcnt = (size + bsz - 1) / bsz;
    memset(ib + 40, 0, 60);
    static uint8_t single_buf[4096];
    static uint8_t dind_buf_s[4096];
    static uint8_t tind_buf_s[4096];
    static uint8_t cur_ind_buf[4096];
    uint8_t *single = single_buf;
    uint8_t *dind_buf = dind_buf_s;
    uint8_t *tind_buf = tind_buf_s;
    uint8_t *cur_ind = cur_ind_buf;
    memset(single, 0, bsz);
    memset(dind_buf, 0, bsz);
    memset(tind_buf, 0, bsz);
    uint32_t single_blk = 0, dind_blk = 0, tind_blk = 0;
    uint32_t dind_used = 0;
    uint32_t cur_ind_blk = 0;
    bool fail = false;
    uint32_t run_next = 0, run_left = 0;
    for (uint32_t i = 0; i < bcnt; i++)
    {
        if (!run_left)
        {
            uint32_t want = bcnt - i;
            if (want > EXT2_WRITE_RUN_MAX)
                want = EXT2_WRITE_RUN_MAX;
            run_next = ext2_alloc_block_run(vol, want, &run_left);
            if (!run_next)
                run_left = 0;
        }
        if (!run_left)
        {
            klogf(KLOG_ERROR, "ext2: alloc block failed i=%u bcnt=%u size=%u", i, bcnt, size);
            fail = true;
            break;
        }
        uint32_t off = i * bsz;
        uint32_t left = size - off;
        uint32_t cur = left > bsz ? bsz : left;
        uint32_t nb = run_next++;
        run_left--;
        bool wrote;
        if (cur == bsz)
            wrote = ext2_write_block(vol, nb, data + off);
        else
        {
            uint8_t *tmp = ext2_scratch_block(vol);
            memset(tmp, 0, bsz);
            memcpy(tmp, data + off, cur);
            wrote = ext2_write_block(vol, nb, tmp);
        }
        if (!wrote)
        {
            ext2_free_block(vol, nb);
            fail = true;
            break;
        }
        if (i < 12)
        {
            ext2_write_u32(ib + 40 + i * 4, nb);
        }
        else if (i < 12 + per)
        {
            if (!single_blk)
            {
                single_blk = ext2_alloc_block(vol);
                if (!single_blk)
                {
                    ext2_free_block(vol, nb);
                    fail = true;
                    break;
                }
            }
            ext2_write_u32(single + (i - 12) * 4, nb);
        }
        else if (i < 12 + per + per * per)
        {
            if (!dind_blk)
            {
                dind_blk = ext2_alloc_block(vol);
                if (!dind_blk)
                {
                    ext2_free_block(vol, nb);
                    fail = true;
                    break;
                }
            }
            uint32_t idx = i - (12 + per);
            uint32_t which = idx / per;
            uint32_t inner = idx % per;
            if (which != dind_used)
            {
                if (cur_ind_blk)
                {
                    if (!ext2_write_block(vol, cur_ind_blk, cur_ind))
                    {
                        fail = true;
                        break;
                    }
                    ext2_write_u32(dind_buf + dind_used * 4, cur_ind_blk);
                }
                cur_ind_blk = ext2_alloc_block(vol);
                if (!cur_ind_blk)
                {
                    ext2_free_block(vol, nb);
                    fail = true;
                    break;
                }
                memset(cur_ind, 0, bsz);
                dind_used = which;
            }
            else if (!cur_ind_blk)
            {
                cur_ind_blk = ext2_alloc_block(vol);
                if (!cur_ind_blk)
                {
                    ext2_free_block(vol, nb);
                    fail = true;
                    break;
                }
                memset(cur_ind, 0, bsz);
                dind_used = 0;
            }
            ext2_write_u32(cur_ind + inner * 4, nb);
            if (inner == per - 1 || i + 1 == bcnt)
            {
                if (!ext2_write_block(vol, cur_ind_blk, cur_ind))
                {
                    fail = true;
                    break;
                }
                ext2_write_u32(dind_buf + which * 4, cur_ind_blk);
                cur_ind_blk = 0;
            }
        }
        else
        {
            if (!tind_blk)
            {
                tind_blk = ext2_alloc_block(vol);
                if (!tind_blk)
                {
                    ext2_free_block(vol, nb);
                    fail = true;
                    break;
                }
                memset(tind_buf, 0, bsz);
            }
            uint32_t idx = i - (12 + per + per * per);
            uint32_t d = idx / (per * per);
            uint32_t r = idx % (per * per);
            uint32_t w = r / per;
            uint32_t inner = r % per;
            if (d >= per)
            {
                ext2_free_block(vol, nb);
                fail = true;
                break;
            }
            uint32_t dblk = ext2_read_u32(tind_buf + d * 4);
            if (!dblk)
            {
                dblk = ext2_alloc_block(vol);
                if (!dblk)
                {
                    ext2_free_block(vol, nb);
                    fail = true;
                    break;
                }
                uint8_t *zero = ext2_scratch_block(vol);
                memset(zero, 0, bsz);
                if (!ext2_write_block(vol, dblk, zero))
                {
                    ext2_free_block(vol, dblk);
                    ext2_free_block(vol, nb);
                    fail = true;
                    break;
                }
                ext2_write_u32(tind_buf + d * 4, dblk);
            }
            uint8_t *dbuf2 = ext2_scratch_block2(vol);
            if (!ext2_read_block(vol, dblk, dbuf2))
                memset(dbuf2, 0, bsz);
            uint32_t iblk = ext2_read_u32(dbuf2 + w * 4);
            if (!iblk)
            {
                iblk = ext2_alloc_block(vol);
                if (!iblk)
                {
                    ext2_free_block(vol, nb);
                    fail = true;
                    break;
                }
                uint8_t *zero2 = ext2_scratch_block(vol);
                memset(zero2, 0, bsz);
                if (!ext2_write_block(vol, iblk, zero2))
                {
                    ext2_free_block(vol, iblk);
                    ext2_free_block(vol, nb);
                    fail = true;
                    break;
                }
                ext2_write_u32(dbuf2 + w * 4, iblk);
                if (!ext2_write_block(vol, dblk, dbuf2))
                {
                    fail = true;
                    break;
                }
            }
            uint8_t *sbuf = ext2_scratch_block(vol);
            if (!ext2_read_block(vol, iblk, sbuf))
                memset(sbuf, 0, bsz);
            ext2_write_u32(sbuf + inner * 4, nb);
            if (!ext2_write_block(vol, iblk, sbuf))
            {
                fail = true;
                break;
            }
        }
    }
    while (run_left)
    {
        ext2_free_block(vol, run_next++);
        run_left--;
    }
    if (fail)
    {
        if (single_blk)
            ext2_write_u32(ib + 40 + 12 * 4, single_blk);
        if (dind_blk)
        {
            if (cur_ind_blk)
            {
                ext2_free_block(vol, cur_ind_blk);
            }
            if (dind_used > 0)
            {
                ext2_write_u32(ib + 40 + 13 * 4, dind_blk);
            }
            else
            {
                ext2_free_block(vol, dind_blk);
            }
        }
        if (tind_blk)
            ext2_write_u32(ib + 40 + 14 * 4, tind_blk);
        ext2_inode_free_blocks(vol, ib);
        return -4;
    }
    if (single_blk)
    {
        if (!ext2_write_block(vol, single_blk, single))
        {
            ext2_inode_free_blocks(vol, ib);
            return -1;
        }
        ext2_write_u32(ib + 40 + 12 * 4, single_blk);
    }
    if (dind_blk)
    {
        if (cur_ind_blk)
        {
            if (!ext2_write_block(vol, cur_ind_blk, cur_ind))
            {
                ext2_inode_free_blocks(vol, ib);
                return -1;
            }
            ext2_write_u32(dind_buf + dind_used * 4, cur_ind_blk);
        }
        if (!ext2_write_block(vol, dind_blk, dind_buf))
        {
            ext2_inode_free_blocks(vol, ib);
            return -1;
        }
        ext2_write_u32(ib + 40 + 13 * 4, dind_blk);
    }
    if (tind_blk)
    {
        if (!ext2_write_block(vol, tind_blk, tind_buf))
        {
            ext2_inode_free_blocks(vol, ib);
            return -1;
        }
        ext2_write_u32(ib + 40 + 14 * 4, tind_blk);
    }
    ext2_write_u32(ib + 4, size);
    ext2_write_u32(ib + 28, bcnt * (bsz / 512));
    if (ext2_read_u16(ib + EXT2_INODE_LINKS) == 0 && !ext2_file_inode_open(vol, ino))
        ext2_write_u16(ib + EXT2_INODE_LINKS, 1);
    ext2_stamp_modified(ib);
    ext2_inode_free_blocks(vol, old_ib);
    return ext2_write_inode(vol, ino, ib) ? (int32_t)size : -1;
}

static int32_t ext2_create_file_internal(struct ext2_volume *vol, const char *path)
{
    const char *p = path;
    while (*p == '/')
        p++;
    if (!*p)
        return -3;
    char parent[256] = {0}, base[64] = {0};
    const char *slash = 0;
    for (const char *t = p; *t; t++)
        if (*t == '/')
            slash = t;
    if (slash)
    {
        uint32_t plen = slash - p;
        if (plen >= sizeof(parent))
            return -3;
        memcpy(parent, "/", 1);
        memcpy(parent + 1, p, plen);
        parent[plen + 1] = '\0';
        const char *b = slash + 1;
        uint32_t blen = strlen(b);
        if (blen >= sizeof(base))
            return -3;
        memcpy(base, b, blen);
    }
    else
    {
        parent[0] = '/';
        base[0] = '\0';
        uint32_t blen = strlen(p);
        if (blen >= sizeof(base))
            return -3;
        memcpy(base, p, blen);
    }
    uint32_t par_ino;
    char pardir[256];
    if (slash)
    {
        uint32_t l = slash - p;
        pardir[0] = '/';
        memcpy(pardir + 1, p, l);
        pardir[l + 1] = '\0';
    }
    else
    {
        pardir[0] = '/';
        pardir[1] = '\0';
    }
    if (slash)
    {
        int32_t st = ext2_dir_resolve(vol, pardir, &par_ino);
        if (st < 0)
        {
            st = ext2_file_create_dir(vol, pardir);
            if (st < 0 && st != -5)
                return st;
            st = ext2_dir_resolve(vol, pardir, &par_ino);
            if (st < 0)
                return st;
        }
    }
    else
        par_ino = 2;
    uint32_t exist;
    if (ext2_dir_find(vol, par_ino, base, &exist, 0) == 0)
        return -5;
    uint32_t nino = ext2_alloc_inode(vol);
    if (!nino)
        return -4;
    uint8_t ib[256] = {0};
    ext2_write_u16(ib, 0x81A4);
    ext2_write_u32(ib + 4, 0);
    ext2_write_u16(ib + EXT2_INODE_LINKS, 1);
    ext2_stamp_new(ib);
    if (!ext2_write_inode(vol, nino, ib))
        return -1;
    int32_t r = ext2_dir_add_entry(vol, par_ino, base, nino, 1);
    return r < 0 ? r : 0;
}

int32_t ext2_file_close(struct ext2_volume *vol, int32_t d)
{
    int idx = d - EXT2_DESCRIPTOR_BASE;
    if (idx < 0 || (uint32_t)idx >= g_handles_capacity || !g_handles || !g_handles[idx].used)
    {
        return -3;
    }
    uint32_t ino = g_handles[idx].inode;
    g_handles[idx].used = false;
    ext2_inode_release_if_orphan(vol, ino);
    return 0;
}

int32_t ext2_file_create(struct ext2_volume *vol, const char *path)
{
    return ext2_create_file_internal(vol, path);
}

int32_t ext2_file_write(struct ext2_volume *vol, const char *path, const void *buffer, uint32_t count)
{
    uint32_t ino;
    int32_t st = ext2_dir_resolve(vol, path, &ino);
    if (st < 0)
    {
        st = ext2_create_file_internal(vol, path);
        if (st < 0 && st != -5)
            return st;
        st = ext2_dir_resolve(vol, path, &ino);
    }
    if (st < 0)
        return st;
    uint8_t ib[256];
    if (!ext2_inode_read(vol, ino, ib))
        return -1;
    uint16_t mode = ext2_read_u16(ib);
    if ((mode & 0xF000) == 0x4000)
        return -6;
    if (count == 0)
        return ext2_write_data(vol, ino, (const uint8_t *)buffer, 0);
    return ext2_write_data(vol, ino, (const uint8_t *)buffer, count);
}

static bool ext2_set_block_ptr(struct ext2_volume *vol, uint8_t *ib, uint32_t logical, uint32_t block,
                               uint32_t *metadata_blocks)
{
    uint32_t per = vol->block_size / 4;
    uint8_t *pointers = ib + 40;
    if (logical < 12)
    {
        ext2_write_u32(pointers + logical * 4, block);
        return true;
    }
    uint64_t rest = logical - 12;
    uint32_t levels, root_slot;
    if (rest < per)
    {
        levels = 1;
        root_slot = 12;
    }
    else if ((rest -= per) < (uint64_t)per * per)
    {
        levels = 2;
        root_slot = 13;
    }
    else
    {
        rest -= (uint64_t)per * per;
        if (rest >= (uint64_t)per * per * per)
            return false;
        levels = 3;
        root_slot = 14;
    }
    static uint8_t table[4096];
    uint32_t current = ext2_read_u32(pointers + root_slot * 4);
    if (!current)
    {
        current = ext2_alloc_block(vol);
        if (!current)
            return false;
        ext2_write_u32(pointers + root_slot * 4, current);
        (*metadata_blocks)++;
    }
    for (uint32_t level = levels; level >= 1; level--)
    {
        uint64_t span = 1;
        for (uint32_t i = 1; i < level; i++)
            span *= per;
        uint32_t slot = (uint32_t)(rest / span);
        rest %= span;
        if (!ext2_read_block(vol, current, table))
            return false;
        if (level == 1)
        {
            ext2_write_u32(table + slot * 4, block);
            return ext2_write_block(vol, current, table);
        }
        uint32_t next = ext2_read_u32(table + slot * 4);
        if (!next)
        {
            next = ext2_alloc_block(vol);
            if (!next)
                return false;
            ext2_write_u32(table + slot * 4, next);
            if (!ext2_write_block(vol, current, table))
            {
                ext2_free_block(vol, next);
                return false;
            }
            (*metadata_blocks)++;
        }
        current = next;
    }
    return false;
}

static int32_t ext2_append_data(struct ext2_volume *vol, uint32_t ino, uint8_t *ib, const uint8_t *data,
                                uint32_t count)
{
    uint32_t bsz = vol->block_size;
    uint32_t old = ext2_read_u32(ib + 4);
    if (count > UINT32_MAX - old)
        return -4;
    static uint8_t block_data[4096];
    uint32_t done = 0, position = old, data_blocks = 0, metadata_blocks = 0;
    int32_t status = 0;
    while (done < count)
    {
        uint32_t logical = position / bsz;
        uint32_t offset = position % bsz;
        uint32_t chunk = bsz - offset;
        if (chunk > count - done)
            chunk = count - done;
        uint32_t block = offset ? ext2_inode_block_ptr(vol, ib, logical) : 0;
        if (block)
        {
            if (!ext2_read_block(vol, block, block_data))
            {
                status = -1;
                break;
            }
        }
        else
        {
            memset(block_data, 0, bsz);
            block = ext2_alloc_block(vol);
            if (!block)
            {
                status = -4;
                break;
            }
            if (!ext2_set_block_ptr(vol, ib, logical, block, &metadata_blocks))
            {
                ext2_free_block(vol, block);
                status = -4;
                break;
            }
            data_blocks++;
        }
        memcpy(block_data + offset, data + done, chunk);
        if (!ext2_write_block(vol, block, block_data))
        {
            status = -1;
            break;
        }
        done += chunk;
        position += chunk;
    }
    if (done)
    {
        ext2_write_u32(ib + 4, old + done);
        ext2_write_u32(ib + 28, ext2_read_u32(ib + 28) +
                                    (data_blocks + metadata_blocks) * (bsz / 512));
        ext2_stamp_modified(ib);
        if (!ext2_write_inode(vol, ino, ib))
            return -1;
    }
    return status < 0 ? status : (int32_t)done;
}

int32_t ext2_file_append(struct ext2_volume *vol, const char *path, const void *buffer, uint32_t count)
{
    uint32_t ino;
    int32_t st = ext2_dir_resolve(vol, path, &ino);
    if (st < 0)
        return ext2_file_write(vol, path, buffer, count);
    if (count == 0)
        return 0;
    uint8_t ib[256];
    if (!ext2_inode_read(vol, ino, ib))
        return -1;
    if ((ext2_read_u16(ib) & 0xF000) == 0x4000)
        return -6;
    if (ext2_read_u32(ib + 4) == 0)
        return ext2_write_data(vol, ino, (const uint8_t *)buffer, count) < 0
                   ? -1
                   : (int32_t)count;
    return ext2_append_data(vol, ino, ib, (const uint8_t *)buffer, count);
}

int32_t ext2_file_create_dir(struct ext2_volume *vol, const char *path)
{
    const char *p = path;
    while (*p == '/')
        p++;
    if (!*p)
        return -3;
    const char *slash = 0;
    for (const char *t = p; *t; t++)
        if (*t == '/')
            slash = t;
    char pardir[256], base[64] = {0};
    if (slash)
    {
        uint32_t l = slash - p;
        pardir[0] = '/';
        memcpy(pardir + 1, p, l);
        pardir[l + 1] = '\0';
        const char *b = slash + 1;
        uint32_t bl = strlen(b);
        if (bl >= sizeof(base))
            return -3;
        memcpy(base, b, bl);
    }
    else
    {
        pardir[0] = '/';
        pardir[1] = '\0';
        uint32_t bl = strlen(p);
        if (bl >= sizeof(base))
            return -3;
        memcpy(base, p, bl);
    }
    uint32_t par;
    int32_t st = ext2_dir_resolve(vol, pardir, &par);
    if (st < 0)
        return st;
    uint32_t exist;
    if (ext2_dir_find(vol, par, base, &exist, 0) == 0)
        return -5;
    return ext2_dir_create(vol, par, base);
}

bool ext2_file_inode_open(struct ext2_volume *vol, uint32_t ino)
{
    if (!g_handles)
        return false;
    for (uint32_t i = 0; i < g_handles_capacity; i++)
        if (g_handles[i].used && g_handles[i].inode == ino)
            return true;
    return false;
}

static struct ext2_handle *handle_of(struct ext2_volume *vol, int32_t descriptor)
{
    int idx = descriptor - EXT2_DESCRIPTOR_BASE;
    if (idx < 0 || (uint32_t)idx >= g_handles_capacity || !g_handles || !g_handles[idx].used)
        return 0;
    return &g_handles[idx];
}

int32_t ext2_file_size(struct ext2_volume *vol, int32_t descriptor, uint64_t *size)
{
    struct ext2_handle *h = handle_of(vol, descriptor);
    uint8_t ib[256];
    if (!h || !size)
        return -3;
    if (!ext2_inode_read(vol, h->inode, ib))
        return -1;
    h->size = ext2_read_u32(ib + 4);
    *size = h->size;
    return 0;
}

int32_t ext2_file_pwrite(struct ext2_volume *vol, int32_t descriptor, uint64_t offset, const void *buffer, uint32_t count)
{
    struct ext2_handle *h = handle_of(vol, descriptor);
    if (!h || (!buffer && count))
        return -3;
    if (!count)
        return 0;
    if (offset + count > 0xFFFFFFFFULL)
        return -4;
    uint32_t bsz = vol->block_size;
    uint8_t ib[256];
    if (!ext2_inode_read(vol, h->inode, ib))
        return -1;
    if ((ext2_read_u16(ib) & 0xF000) != EXT2_S_IFREG)
        return -6;
    uint32_t old = ext2_read_u32(ib + 4);
    if (old == 0 && offset == 0 && ext2_read_u32(ib + 28) == 0)
    {
        int32_t written = ext2_write_data(vol, h->inode, (const uint8_t *)buffer, count);
        if (written >= 0)
            h->size = count;
        return written < 0 ? written : (int32_t)count;
    }
    static uint8_t block_data[4096];
    const uint8_t *data = (const uint8_t *)buffer;
    uint32_t done = 0, position = (uint32_t)offset, data_blocks = 0, metadata_blocks = 0;
    int32_t status = 0;
    while (done < count)
    {
        uint32_t logical = position / bsz;
        uint32_t at = position % bsz;
        uint32_t chunk = bsz - at;
        if (chunk > count - done)
            chunk = count - done;
        uint32_t block = ext2_inode_block_ptr(vol, ib, logical);
        if (block)
        {
            if ((at || chunk < bsz) && !ext2_read_block(vol, block, block_data))
            {
                status = -1;
                break;
            }
        }
        else
        {
            memset(block_data, 0, bsz);
            block = ext2_alloc_block(vol);
            if (!block)
            {
                status = -4;
                break;
            }
            if (!ext2_set_block_ptr(vol, ib, logical, block, &metadata_blocks))
            {
                ext2_free_block(vol, block);
                status = -4;
                break;
            }
            data_blocks++;
        }
        memcpy(block_data + at, data + done, chunk);
        if (!ext2_write_block(vol, block, block_data))
        {
            status = -1;
            break;
        }
        done += chunk;
        position += chunk;
    }
    if (done || data_blocks || metadata_blocks)
    {
        if (position > old)
            ext2_write_u32(ib + 4, position);
        ext2_write_u32(ib + 28, ext2_read_u32(ib + 28) +
                                    (data_blocks + metadata_blocks) * (bsz / 512));
        ext2_stamp_modified(ib);
        if (!ext2_write_inode(vol, h->inode, ib))
            return -1;
        h->size = ext2_read_u32(ib + 4);
    }
    return status < 0 && !done ? status : (int32_t)done;
}

int32_t ext2_file_truncate(struct ext2_volume *vol, int32_t descriptor, uint64_t length)
{
    struct ext2_handle *h = handle_of(vol, descriptor);
    if (!h)
        return -3;
    if (length > 0xFFFFFFFFULL)
        return -4;
    uint8_t ib[256];
    if (!ext2_inode_read(vol, h->inode, ib))
        return -1;
    if ((ext2_read_u16(ib) & 0xF000) != EXT2_S_IFREG)
        return -6;
    uint32_t old = ext2_read_u32(ib + 4);
    if (length == old)
        return 0;
    if (length > old)
    {
        ext2_write_u32(ib + 4, (uint32_t)length);
        ext2_stamp_modified(ib);
        if (!ext2_write_inode(vol, h->inode, ib))
            return -1;
        h->size = (uint32_t)length;
        return 0;
    }
    uint64_t pages = (length + 4095) / 4096;
    uint64_t phys = pages ? pmm_allocate_contiguous(pages) : 0;
    if (pages && !phys)
        return -4;
    uint8_t *keep = phys ? (uint8_t *)pmm_physical_to_virtual(phys) : 0;
    int32_t status = 0;
    if (length && ext2_inode_read_data(vol, ib, 0, keep, (uint32_t)length) != (int32_t)length)
        status = -1;
    if (status == 0 && ext2_write_data(vol, h->inode, keep ? keep : (const uint8_t *)"", (uint32_t)length) < 0)
        status = -1;
    if (phys)
        pmm_free_contiguous(phys, pages);
    if (status == 0)
        h->size = (uint32_t)length;
    return status;
}
