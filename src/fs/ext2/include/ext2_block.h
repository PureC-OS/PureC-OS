#pragma once

#include <stdbool.h>
#include <stdint.h>

struct ext2_volume;

bool ext2_read_block(struct ext2_volume *vol, uint32_t block, void *out);
bool ext2_write_block(struct ext2_volume *vol, uint32_t block, const void *in);
bool ext2_write_blocks(struct ext2_volume *vol, uint32_t block, const void *in, uint32_t count);
#define EXT2_SCRATCH_SLOTS 10

uint8_t *ext2_scratch_slot(struct ext2_volume *vol, uint32_t slot);
uint8_t *ext2_scratch_block(struct ext2_volume *vol);
uint8_t *ext2_scratch_block2(struct ext2_volume *vol);
uint8_t *ext2_scratch_block3(struct ext2_volume *vol);
uint8_t *ext2_scratch_group(struct ext2_volume *vol);
uint8_t *ext2_scratch_sector(struct ext2_volume *vol);
uint8_t *ext2_scratch_single(struct ext2_volume *vol);
uint8_t *ext2_scratch_dind(struct ext2_volume *vol);
uint8_t *ext2_scratch_tind(struct ext2_volume *vol);
uint8_t *ext2_scratch_indirect(struct ext2_volume *vol);
uint8_t *ext2_scratch_table(struct ext2_volume *vol);
uint8_t *ext2_scratch_data(struct ext2_volume *vol);
bool ext2_volume_scratch_alloc(struct ext2_volume *vol);
uint16_t ext2_read_u16(const uint8_t *p);
uint32_t ext2_read_u32(const uint8_t *p);
void ext2_write_u16(uint8_t *p, uint16_t v);
void ext2_write_u32(uint8_t *p, uint32_t v);
uint32_t ext2_alloc_block(struct ext2_volume *vol);
uint32_t ext2_alloc_block_run(struct ext2_volume *vol, uint32_t want, uint32_t *count);
bool ext2_free_block(struct ext2_volume *vol, uint32_t block);
uint32_t ext2_alloc_inode(struct ext2_volume *vol);
bool ext2_free_inode(struct ext2_volume *vol, uint32_t ino);
bool ext2_write_inode(struct ext2_volume *vol, uint32_t ino, const uint8_t *in);
bool ext2_group_write(struct ext2_volume *vol, uint32_t group, const uint8_t *gd);
