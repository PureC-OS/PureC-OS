#pragma once

#include <stdbool.h>
#include <stdint.h>

#define EXT2_BCACHE_MAX_AGE_MS 3000u

struct ext2_volume;

struct ext2_bcache_stats {
  uint32_t capacity;
  uint32_t dirty;
  uint64_t hits;
  uint64_t misses;
  uint64_t checkpoints;
  uint64_t runs;
};

bool ext2_bcache_create(struct ext2_volume *vol);
void ext2_bcache_destroy(struct ext2_volume *vol, bool write_back);
bool ext2_bcache_read(struct ext2_volume *vol, uint32_t block, void *out);
bool ext2_bcache_write(struct ext2_volume *vol, uint32_t block, const void *in,
                       uint32_t count);
bool ext2_bcache_checkpoint(struct ext2_volume *vol);
void ext2_bcache_tick(struct ext2_volume *vol);
void ext2_bcache_tick_global(void);
void ext2_bcache_stats(struct ext2_volume *vol, struct ext2_bcache_stats *out);
