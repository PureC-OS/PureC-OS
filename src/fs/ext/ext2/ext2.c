#include "include/ext2.h"
#include <uapi/fs/fs_types.h>
#include "include/ext2_types.h"
#include "include/ext2_bcache.h"
#include "include/ext2_block.h"
#include "include/ext2_super.h"
#include "include/ext2_inode.h"
#include "include/ext2_dir.h"
#include "include/ext2_meta.h"
#include "../../../kernel/diagnostics/klog.h"
#include "../../../lib/string.h"
#include "../../../mm/kmalloc.h"

bool ext2_probe_source(const struct fs_source *source, uint8_t uuid[16])
{
    struct fs_source local = *source;
    uint8_t sb[EXT2_SUPER_BYTES];
    if (!ext2_super_read_raw(&local, sb))
        return false;
    struct ext2_volume probe;
    memset(&probe, 0, sizeof(probe));
    if (!ext2_super_parse(sb, &probe))
        return false;
    if (uuid)
        memcpy(uuid, probe.uuid, 16);
    return true;
}

struct ext2_volume *ext2_volume_mount(const struct fs_source *source)
{
    struct ext2_volume *vol = kzalloc(sizeof(*vol));
    if (!vol)
        return 0;
    vol->source = *source;
    if (!ext2_super_load(vol) || !ext2_volume_scratch_alloc(vol) || !ext2_bcache_create(vol))
    {
        ext2_volume_release(vol);
        return 0;
    }
    vol->mounted = true;
    ext2_orphans_cleanup(vol);
    return vol;
}

void ext2_volume_release(struct ext2_volume *vol)
{
    ext2_bcache_destroy(vol, false);
    kfree(vol->handles);
    kfree(vol->scratch);
    kfree(vol);
}

void ext2_volume_unmount(struct ext2_volume *vol)
{
    if (vol->open_count)
        klogf(KLOG_WARN, "ext2: %s unmounted with %u open files", vol->source.device, vol->open_count);
    bool flushed = ext2_bcache_checkpoint(vol);
    if (!flushed)
        klogf(KLOG_ERROR, "ext2: %s final flush failed", vol->source.device);
    vol->mounted = false;
    ext2_volume_release(vol);
}

bool ext2_volume_sync(struct ext2_volume *vol)
{
    return ext2_bcache_checkpoint(vol);
}

bool ext2_volume_busy(struct ext2_volume *vol)
{
    return vol->open_count != 0;
}

int32_t ext2_list(struct ext2_volume *vol, const char *path, struct fs_directory_entry *entries, uint32_t capacity)
{
    if (!entries || capacity == 0)
    {
        return -3;
    }
    uint32_t ino;
    int32_t st = ext2_dir_resolve(vol, path, &ino);
    if (st < 0)
    {
        return st;
    }
    return ext2_dir_list(vol, ino, entries, capacity);
}

int32_t ext2_list_long(struct ext2_volume *vol, const char *path, struct fs_directory_entry_long *entries, uint32_t capacity)
{
    if (!entries || capacity == 0)
    {
        return -3;
    }
    uint32_t ino;
    int32_t st = ext2_dir_resolve(vol, path, &ino);
    if (st < 0)
    {
        return st;
    }
    return ext2_dir_list_long(vol, ino, entries, capacity);
}
