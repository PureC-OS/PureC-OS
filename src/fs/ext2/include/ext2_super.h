#pragma once

#include <stdbool.h>
#include <stdint.h>

struct ext2_volume;
struct fs_source;

#define EXT2_SUPER_BYTES 1024

bool ext2_super_parse(const uint8_t *sb, struct ext2_volume *out);
bool ext2_super_load(struct ext2_volume *vol);
bool ext2_super_read_raw(struct fs_source *source, uint8_t *sb);
bool ext2_super_get_u32(struct ext2_volume *vol, uint32_t offset, uint32_t *value);
bool ext2_super_set_u32(struct ext2_volume *vol, uint32_t offset, uint32_t value);
