#pragma once

#include "../../vfs/vfs_ops.h"
#include <stdbool.h>
#include <stdint.h>

struct fs_source;

extern const struct vfs_fs_ops fat32_ops;

bool fat32_probe(const struct fs_source *source, uint8_t uuid[16]);
void *fat32_mount(const struct fs_source *source, uint32_t flags);
void fat32_unmount(void *context);
bool fat32_sync(void *context);
bool fat32_busy(void *context);
