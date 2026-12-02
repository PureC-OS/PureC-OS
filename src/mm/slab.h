#pragma once
#include <stdbool.h>
#include <stdint.h>

#define KMEM_MAGIC_SLAB 0x4B4D454D534C4142ULL
#define KMEM_MAGIC_LARGE 0x4B4D454D4C524745ULL
#define KMEM_MAGIC_DEAD 0x4B4D454D44454144ULL

struct kmem_cache;

struct kmem_head {
  uint64_t magic;
  uint64_t pages;
};

struct kmem_cache_stat {
  const char *name;
  uint64_t object_size;
  uint64_t objects_total;
  uint64_t objects_active;
  uint64_t slabs;
  uint64_t slabs_empty;
  uint64_t pages_per_slab;
};

bool kmem_init(void);
struct kmem_cache *kmem_cache_create(const char *name, uint64_t size,
                                     uint64_t align, uint32_t flags);
void kmem_cache_destroy(struct kmem_cache *cache);
void *kmem_cache_alloc(struct kmem_cache *cache);
void *kmem_cache_zalloc(struct kmem_cache *cache);
void kmem_cache_free(struct kmem_cache *cache, void *object);
uint64_t kmem_cache_shrink(struct kmem_cache *cache);
uint64_t kmem_reclaim(void);
uint64_t kmem_pages_used(void);
void kmem_cache_foreach(void (*callback)(const struct kmem_cache_stat *stat,
                                         void *context),
                        void *context);

void *kmem_pages_alloc(uint64_t pages);
void kmem_pages_free(void *base, uint64_t pages);
struct kmem_head *kmem_head_of(const void *pointer);
void kmem_slab_free(struct kmem_head *head, void *object);
uint64_t kmem_slab_object_size(const struct kmem_head *head);
