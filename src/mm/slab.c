// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 */
#include <mm/slab.h>
#include <kernel/klog.h>
#include <arch/arch.h>
#include <mm/debug_memory.h>
#include "../kernel/smp/cpu.h"
#include "../kernel/smp/percpu.h"
#include "../kernel/sync/spinlock.h"
#include "../lib/string.h"
#include <mm/pmm.h>

#define KMEM_MIN_OBJECT 16ULL
#define KMEM_MIN_ALIGN 8ULL
#define KMEM_MAX_SLAB_PAGES 32ULL
#define KMEM_KEEP_EMPTY 1U
#define KMEM_MAGAZINE 64U
#define KMEM_BATCH (KMEM_MAGAZINE / 2)

enum slab_list { SLAB_PARTIAL, SLAB_FULL, SLAB_EMPTY, SLAB_LISTS };

struct kmem_object {
  uint64_t next;
  uint64_t cookie;
};

struct kmem_slab {
  struct kmem_head head;
  struct kmem_cache *cache;
  struct kmem_slab *next;
  struct kmem_slab *prev;
  struct kmem_object *freelist;
  uint32_t inuse;
  uint32_t total;
  uint32_t list;
  bool isolated;
};

struct kmem_magazine {
  spinlock_t lock;
  uint32_t count;
  struct kmem_object *links[KMEM_MAGAZINE];
} __attribute__((aligned(64)));

struct kmem_cache {
  spinlock_t lock;
  uint64_t secret;
  struct kmem_magazine *magazines;
  uint32_t magazine_size;
  uint32_t magazine_cpus;
  const char *name;
  uint64_t slot;
  uint64_t align;
  struct alloc_layout layout;
  uint32_t flags;
  uint32_t slab_pages;
  uint32_t per_slab;
  uint32_t first_offset;
  struct kmem_slab *lists[SLAB_LISTS];
  uint64_t slabs;
  uint64_t slabs_empty;
  uint64_t active;
  struct kmem_cache *next;
};

static struct kmem_cache cache_cache;
static struct kmem_cache *cache_list;
static spinlock_t cache_list_lock = SPINLOCK_INIT;
static uint64_t pages_total;
static bool kmem_ready;

static uint64_t align_up(uint64_t value, uint64_t align) {
  return (value + align - 1) & ~(align - 1);
}

static void report(const char *what, const char *name, const void *pointer) {
  klogf(KLOG_ERROR, "kmem: %s in %s at 0x%llx", what, name ? name : "?",
        (unsigned long long)(uintptr_t)pointer);
  debug_alloc_bad_pointer(what, name, pointer);
}

void *kmem_pages_alloc(uint64_t pages, enum page_type type) {
  if (!kmem_ready || !pages)
    return NULL;
  uint64_t physical = pmm_allocate_contiguous(pages);
  if (!physical)
    return NULL;
  uint64_t frame = physical / PMM_PAGE_SIZE;
  for (uint64_t index = 0; index < pages; index++)
    page_map[frame + index].head = (uint32_t)index;
  page_mark(physical, pages, type);
  __atomic_fetch_add(&pages_total, pages, __ATOMIC_RELAXED);
  return pmm_physical_to_virtual(physical);
}

void kmem_pages_free(void *base, uint64_t pages) {
  uint64_t physical = pmm_virtual_to_physical((uint64_t)(uintptr_t)base);
  if (!physical || !pages)
    return;
  __atomic_fetch_sub(&pages_total, pages, __ATOMIC_RELAXED);
  pmm_free_contiguous(physical, pages);
}

struct kmem_head *kmem_head_of(const void *pointer) {
  uint64_t physical = pmm_virtual_to_physical((uint64_t)(uintptr_t)pointer);
  uint64_t frame = physical / PMM_PAGE_SIZE;
  struct page *page = physical ? page_of_frame(frame) : NULL;
  if (!page || (page->type != PAGE_SLAB && page->type != PAGE_KMALLOC) ||
      page->head > frame)
    return NULL;
  return pmm_physical_to_virtual((frame - page->head) * PMM_PAGE_SIZE);
}

uint64_t kmem_pages_used(void) {
  return __atomic_load_n(&pages_total, __ATOMIC_RELAXED);
}

static void list_remove(struct kmem_cache *cache, struct kmem_slab *slab) {
  if (slab->prev)
    slab->prev->next = slab->next;
  else
    cache->lists[slab->list] = slab->next;
  if (slab->next)
    slab->next->prev = slab->prev;
  slab->next = NULL;
  slab->prev = NULL;
}

static void list_add(struct kmem_cache *cache, struct kmem_slab *slab,
                     uint32_t list) {
  slab->list = list;
  slab->prev = NULL;
  slab->next = cache->lists[list];
  if (slab->next)
    slab->next->prev = slab;
  cache->lists[list] = slab;
}

static void list_move(struct kmem_cache *cache, struct kmem_slab *slab,
                      uint32_t list) {
  if (slab->list == SLAB_EMPTY)
    cache->slabs_empty--;
  list_remove(cache, slab);
  list_add(cache, slab, list);
  if (list == SLAB_EMPTY)
    cache->slabs_empty++;
}

static void compute_layout(struct kmem_cache *cache) {
  uint64_t header = align_up(sizeof(struct kmem_slab), cache->align);
  uint32_t chosen = 0;
  for (uint64_t pages = 1; pages <= KMEM_MAX_SLAB_PAGES; pages++) {
    uint64_t bytes = pages * PMM_PAGE_SIZE;
    if (bytes <= header)
      continue;
    uint64_t count = (bytes - header) / cache->slot;
    if (!count)
      continue;
    uint64_t waste = bytes - count * cache->slot;
    chosen = (uint32_t)pages;
    if (waste * 8 <= bytes)
      break;
  }
  if (!chosen)
    chosen = (uint32_t)KMEM_MAX_SLAB_PAGES;
  cache->slab_pages = chosen;
  cache->first_offset = (uint32_t)header;
  uint64_t bytes = (uint64_t)chosen * PMM_PAGE_SIZE;
  cache->per_slab = bytes > header ? (uint32_t)((bytes - header) / cache->slot) : 0;
}

static uint64_t secret_new(void) {
  static uint64_t state;
  uint64_t hardware = 0;
  if (arch_hw_random_available())
    for (uint32_t attempt = 0; attempt < 10; attempt++)
      if (arch_hw_random_u64(&hardware))
        break;
  uint64_t value = __atomic_add_fetch(
      &state, arch_read_timestamp() * 2 + 0x9E3779B97F4A7C15ULL,
      __ATOMIC_RELAXED);
  value = (value ^ (value >> 30)) * 0xBF58476D1CE4E5B9ULL;
  value = (value ^ (value >> 27)) * 0x94D049BB133111EBULL;
  return value ^ (value >> 31) ^ hardware;
}

static void magazines_setup(struct kmem_cache *cache) {
  if (debug_alloc_enabled())
    return;
  uint32_t cpus = cpu_registered_count();
  uint64_t pages = (cpus * sizeof(struct kmem_magazine) + PMM_PAGE_SIZE - 1) /
                   PMM_PAGE_SIZE;
  uint64_t physical = pmm_allocate_contiguous(pages);
  if (!physical)
    return;
  cache->magazine_cpus = cpus;
  cache->magazine_size = cache->slot <= 256    ? KMEM_MAGAZINE
                         : cache->slot <= 1024 ? KMEM_MAGAZINE / 2
                         : cache->slot <= 4096 ? KMEM_MAGAZINE / 4
                                               : KMEM_MAGAZINE / 8;
  cache->magazines = pmm_physical_to_virtual(physical);
}

static void cache_setup(struct kmem_cache *cache, const char *name,
                        uint64_t size, uint64_t align, uint32_t flags) {
  spinlock_t lock = SPINLOCK_INIT;
  memset(cache, 0, sizeof(*cache));
  cache->lock = lock;
  cache->name = name;
  if (align < KMEM_MIN_ALIGN)
    align = KMEM_MIN_ALIGN;
  if (align > PMM_PAGE_SIZE)
    align = PMM_PAGE_SIZE;
  if (align & (align - 1)) {
    uint64_t power = KMEM_MIN_ALIGN;
    while (power < align)
      power <<= 1;
    align = power;
  }
  if (size < KMEM_MIN_OBJECT)
    size = KMEM_MIN_OBJECT;
  cache->secret = secret_new();
  cache->align = align;
  cache->slot = debug_alloc_layout(&cache->layout, size, align);
  cache->flags = flags;
  compute_layout(cache);
}

static void cache_register(struct kmem_cache *cache) {
  uint64_t flags = spin_lock_irqsave(&cache_list_lock);
  cache->next = cache_list;
  cache_list = cache;
  spin_unlock_irqrestore(&cache_list_lock, flags);
}

static void *slab_object(struct kmem_cache *cache, struct kmem_slab *slab,
                         uint32_t index) {
  return (uint8_t *)slab + cache->first_offset + (uint64_t)index * cache->slot;
}

static struct kmem_object *object_link(const struct kmem_cache *cache,
                                       void *base) {
  return (struct kmem_object *)((uint8_t *)base + cache->layout.link);
}

static void *link_base(const struct kmem_cache *cache,
                       struct kmem_object *link) {
  return (uint8_t *)link - cache->layout.link;
}

static uint64_t link_cookie(const struct kmem_cache *cache,
                            const struct kmem_object *link) {
  return ~cache->secret ^ ((uint64_t)(uintptr_t)link * 0x9E3779B97F4A7C15ULL);
}

static uint64_t link_code(const struct kmem_cache *cache,
                          const struct kmem_object *link, uint64_t value) {
  return value ^ cache->secret ^ __builtin_bswap64((uint64_t)(uintptr_t)link);
}

static struct kmem_object *link_next(const struct kmem_cache *cache,
                                     const struct kmem_object *link) {
  return (struct kmem_object *)(uintptr_t)link_code(cache, link, link->next);
}

static void link_push(struct kmem_slab *slab, struct kmem_object *link) {
  link->next =
      link_code(slab->cache, link, (uint64_t)(uintptr_t)slab->freelist);
  link->cookie = link_cookie(slab->cache, link);
  slab->freelist = link;
}

static bool link_valid(const struct kmem_slab *slab,
                       const struct kmem_object *link) {
  const struct kmem_cache *cache = slab->cache;
  uint64_t first =
      (uint64_t)(uintptr_t)slab + cache->first_offset + cache->layout.link;
  uint64_t address = (uint64_t)(uintptr_t)link;
  return address >= first && (address - first) % cache->slot == 0 &&
         (address - first) / cache->slot < slab->total &&
         link->cookie == link_cookie(cache, link);
}

static struct kmem_slab *slab_create(struct kmem_cache *cache) {
  if (!cache->per_slab)
    return NULL;
  struct kmem_slab *slab = kmem_pages_alloc(cache->slab_pages, PAGE_SLAB);
  if (!slab)
    return NULL;
  slab->head.magic = KMEM_MAGIC_SLAB;
  slab->head.pages = cache->slab_pages;
  slab->cache = cache;
  slab->next = NULL;
  slab->prev = NULL;
  slab->inuse = 0;
  slab->total = cache->per_slab;
  slab->list = SLAB_EMPTY;
  slab->freelist = NULL;
  slab->isolated = false;
  for (uint32_t index = cache->per_slab; index > 0; index--) {
    void *base = slab_object(cache, slab, index - 1);
    debug_alloc_prepare(&cache->layout, base);
    link_push(slab, object_link(cache, base));
  }
  return slab;
}

static void slab_destroy(struct kmem_slab *slab) {
  uint64_t pages = slab->head.pages;
  slab->head.magic = KMEM_MAGIC_DEAD;
  kmem_pages_free(slab, pages);
}

bool kmem_init(void) {
  if (kmem_ready)
    return true;
  debug_alloc_init();
  cache_setup(&cache_cache, "kmem_cache", sizeof(struct kmem_cache), 64, 0);
  cache_register(&cache_cache);
  kmem_ready = true;
  klogf(KLOG_OK, "kmem: slab allocator ready, debug_alloc %s",
        debug_alloc_enabled() ? "on" : "off");
  return true;
}

struct kmem_cache *kmem_cache_create(const char *name, uint64_t size,
                                     uint64_t align, uint32_t flags) {
  if (!kmem_ready || !size || size > KMEM_MAX_SLAB_PAGES * PMM_PAGE_SIZE / 2)
    return NULL;
  struct kmem_cache *cache = kmem_cache_alloc(&cache_cache);
  if (!cache)
    return NULL;
  cache_setup(cache, name, size, align, flags);
  if (!cache->per_slab) {
    kmem_cache_free(&cache_cache, cache);
    return NULL;
  }
  magazines_setup(cache);
  cache_register(cache);
  return cache;
}

static uint64_t detach_empty(struct kmem_cache *cache, struct kmem_slab **out) {
  uint64_t pages = 0;
  while (cache->lists[SLAB_EMPTY]) {
    struct kmem_slab *slab = cache->lists[SLAB_EMPTY];
    list_remove(cache, slab);
    cache->slabs_empty--;
    cache->slabs--;
    slab->next = *out;
    *out = slab;
    pages += slab->head.pages;
  }
  return pages;
}

static void release_slabs(struct kmem_slab *chain) {
  while (chain) {
    struct kmem_slab *next = chain->next;
    slab_destroy(chain);
    chain = next;
  }
}

static struct kmem_slab *link_return_locked(struct kmem_cache *cache,
                                            struct kmem_slab *slab,
                                            struct kmem_object *link) {
  if (slab->isolated)
    return NULL;
  link_push(slab, link);
  slab->inuse--;
  cache->active--;
  if (slab->inuse == 0) {
    list_move(cache, slab, SLAB_EMPTY);
    if (cache->slabs_empty > KMEM_KEEP_EMPTY) {
      list_remove(cache, slab);
      cache->slabs_empty--;
      cache->slabs--;
      return slab;
    }
  } else if (slab->list == SLAB_FULL) {
    list_move(cache, slab, SLAB_PARTIAL);
  }
  return NULL;
}

static void links_return(struct kmem_cache *cache, struct kmem_object **links,
                         uint32_t count) {
  struct kmem_slab *chain = NULL;
  uint64_t flags = spin_lock_irqsave(&cache->lock);
  for (uint32_t index = 0; index < count; index++) {
    struct kmem_slab *slab = (struct kmem_slab *)kmem_head_of(links[index]);
    struct kmem_slab *empty = link_return_locked(cache, slab, links[index]);
    if (empty) {
      empty->next = chain;
      chain = empty;
    }
  }
  spin_unlock_irqrestore(&cache->lock, flags);
  release_slabs(chain);
}

static void magazines_drain(struct kmem_cache *cache) {
  for (uint32_t cpu = 0; cpu < cache->magazine_cpus; cpu++) {
    struct kmem_magazine *magazine = &cache->magazines[cpu];
    uint32_t count;
    do {
      struct kmem_object *links[KMEM_BATCH];
      count = 0;
      uint64_t flags = spin_lock_irqsave(&magazine->lock);
      while (magazine->count && count < KMEM_BATCH)
        links[count++] = magazine->links[--magazine->count];
      spin_unlock_irqrestore(&magazine->lock, flags);
      if (count)
        links_return(cache, links, count);
    } while (count);
  }
}

uint64_t kmem_cache_shrink(struct kmem_cache *cache) {
  if (!cache)
    return 0;
  magazines_drain(cache);
  struct kmem_slab *chain = NULL;
  uint64_t flags = spin_lock_irqsave(&cache->lock);
  uint64_t pages = detach_empty(cache, &chain);
  spin_unlock_irqrestore(&cache->lock, flags);
  release_slabs(chain);
  return pages;
}

uint64_t kmem_reclaim(void) {
  if (!kmem_ready)
    return 0;
  uint64_t pages = 0;
  uint64_t flags = spin_lock_irqsave(&cache_list_lock);
  for (struct kmem_cache *cache = cache_list; cache; cache = cache->next)
    pages += kmem_cache_shrink(cache);
  spin_unlock_irqrestore(&cache_list_lock, flags);
  return pages;
}

void kmem_cache_destroy(struct kmem_cache *cache) {
  if (!cache || cache == &cache_cache)
    return;
  uint64_t flags = spin_lock_irqsave(&cache_list_lock);
  struct kmem_cache **link = &cache_list;
  while (*link && *link != cache)
    link = &(*link)->next;
  if (!*link) {
    spin_unlock_irqrestore(&cache_list_lock, flags);
    report("destroy of unknown cache", cache->name, cache);
    return;
  }
  *link = cache->next;
  spin_unlock_irqrestore(&cache_list_lock, flags);
  magazines_drain(cache);
  struct kmem_slab *chain = NULL;
  uint64_t cflags = spin_lock_irqsave(&cache->lock);
  if (cache->active)
    klogf(KLOG_WARN, "kmem: destroying %s with %llu live objects", cache->name,
          (unsigned long long)cache->active);
  for (uint32_t list = 0; list < SLAB_LISTS; list++) {
    while (cache->lists[list]) {
      struct kmem_slab *slab = cache->lists[list];
      list_remove(cache, slab);
      for (uint32_t index = 0; index < slab->total; index++)
        debug_alloc_forget(&cache->layout, slab_object(cache, slab, index));
      slab->next = chain;
      chain = slab;
    }
  }
  spin_unlock_irqrestore(&cache->lock, cflags);
  release_slabs(chain);
  if (cache->magazines)
    pmm_free_contiguous(
        pmm_virtual_to_physical((uint64_t)(uintptr_t)cache->magazines),
        (cache->magazine_cpus * sizeof(struct kmem_magazine) + PMM_PAGE_SIZE -
         1) / PMM_PAGE_SIZE);
  kmem_cache_free(&cache_cache, cache);
}

static void *object_pointer(const struct kmem_cache *cache, void *base) {
  return (uint8_t *)base + cache->layout.left;
}

static struct kmem_slab *slab_isolate_locked(struct kmem_cache *cache,
                                             struct kmem_slab *slab) {
  cache->active += slab->total - slab->inuse;
  slab->inuse = slab->total;
  slab->isolated = true;
  slab->freelist = NULL;
  list_move(cache, slab, SLAB_FULL);
  return slab;
}

static uint32_t links_take_locked(struct kmem_cache *cache,
                                  struct kmem_object **links, uint32_t want,
                                  struct kmem_slab **broken) {
  uint32_t count = 0;
  while (count < want && !*broken) {
    struct kmem_slab *slab = cache->lists[SLAB_PARTIAL];
    if (!slab)
      slab = cache->lists[SLAB_EMPTY];
    if (!slab)
      break;
    while (count < want && slab->freelist) {
      struct kmem_object *link = slab->freelist;
      if (!link_valid(slab, link)) {
        *broken = slab_isolate_locked(cache, slab);
        break;
      }
      slab->freelist = link_next(cache, link);
      slab->inuse++;
      cache->active++;
      links[count++] = link;
    }
    if (*broken)
      break;
    if (slab->inuse == slab->total)
      list_move(cache, slab, SLAB_FULL);
    else if (slab->list == SLAB_EMPTY)
      list_move(cache, slab, SLAB_PARTIAL);
  }
  return count;
}

static bool cache_grow(struct kmem_cache *cache) {
  struct kmem_slab *fresh = slab_create(cache);
  if (!fresh)
    return false;
  uint64_t flags = spin_lock_irqsave(&cache->lock);
  list_add(cache, fresh, SLAB_EMPTY);
  cache->slabs++;
  cache->slabs_empty++;
  spin_unlock_irqrestore(&cache->lock, flags);
  return true;
}

static void *debug_take(struct kmem_cache *cache, uint64_t requested) {
  struct stack_record *stack = debug_alloc_stack();
  for (;;) {
    struct kmem_object *link;
    struct kmem_slab *broken = NULL;
    struct alloc_fault fault;
    bool clean = true;
    uint64_t flags = spin_lock_irqsave(&cache->lock);
    uint32_t count = links_take_locked(cache, &link, 1, &broken);
    if (count) {
      link->cookie = 0;
      clean = debug_alloc_take(&cache->layout, link_base(cache, link),
                               requested, stack, &fault);
    }
    spin_unlock_irqrestore(&cache->lock, flags);
    if (broken)
      report("broken free list, slab isolated", cache->name, broken);
    if (count) {
      void *pointer = object_pointer(cache, link_base(cache, link));
      if (!clean)
        debug_alloc_report(cache->name, pointer, cache->layout.size, &fault);
      return pointer;
    }
    if (!broken && !cache_grow(cache))
      return NULL;
  }
}

static struct kmem_magazine *magazine_lock(struct kmem_cache *cache,
                                           uint64_t *flags) {
  if (!cache->magazines || !spin_owner_tracking)
    return NULL;
  *flags = irq_save();
  uint32_t cpu = percpu_cpu_id();
  if (cpu >= cache->magazine_cpus) {
    irq_restore(*flags);
    return NULL;
  }
  struct kmem_magazine *magazine = &cache->magazines[cpu];
  spin_lock(&magazine->lock);
  return magazine;
}

static struct kmem_object *magazine_pop(struct kmem_cache *cache) {
  uint64_t flags;
  struct kmem_magazine *magazine = magazine_lock(cache, &flags);
  if (!magazine)
    return NULL;
  struct kmem_object *link =
      magazine->count ? magazine->links[--magazine->count] : NULL;
  spin_unlock_irqrestore(&magazine->lock, flags);
  return link;
}

static void magazine_push(struct kmem_cache *cache, struct kmem_object **links,
                          uint32_t count) {
  struct kmem_object *spill[KMEM_BATCH];
  uint32_t spilled = 0;
  uint64_t flags;
  struct kmem_magazine *magazine = magazine_lock(cache, &flags);
  if (magazine) {
    if (magazine->count + count > cache->magazine_size)
      while (magazine->count && spilled < cache->magazine_size / 2)
        spill[spilled++] = magazine->links[--magazine->count];
    while (count && magazine->count < cache->magazine_size)
      magazine->links[magazine->count++] = links[--count];
    spin_unlock_irqrestore(&magazine->lock, flags);
  }
  if (spilled)
    links_return(cache, spill, spilled);
  if (count)
    links_return(cache, links, count);
}

static struct kmem_object *links_refill(struct kmem_cache *cache) {
  uint32_t want = cache->magazines ? cache->magazine_size / 2 : 1;
  for (;;) {
    struct kmem_object *links[KMEM_BATCH];
    struct kmem_slab *broken = NULL;
    uint64_t flags = spin_lock_irqsave(&cache->lock);
    uint32_t count = links_take_locked(cache, links, want, &broken);
    spin_unlock_irqrestore(&cache->lock, flags);
    if (broken)
      report("broken free list, slab isolated", cache->name, broken);
    if (count > 1)
      magazine_push(cache, links + 1, count - 1);
    if (count)
      return links[0];
    if (!broken && !cache_grow(cache))
      return NULL;
  }
}

void *kmem_cache_alloc_sized(struct kmem_cache *cache, uint64_t size) {
  if (!cache)
    return NULL;
  if (debug_alloc_enabled())
    return debug_take(cache, size);
  for (;;) {
    struct kmem_object *link = magazine_pop(cache);
    if (!link)
      link = links_refill(cache);
    if (!link)
      return NULL;
    bool intact = link->cookie == link_cookie(cache, link);
    void *pointer = object_pointer(cache, link_base(cache, link));
    if (!intact) {
      report("write after free, object dropped", cache->name, pointer);
      continue;
    }
    link->next = 0;
    link->cookie = 0;
    return pointer;
  }
}

void *kmem_cache_alloc(struct kmem_cache *cache) {
  return cache ? kmem_cache_alloc_sized(cache, cache->layout.size) : NULL;
}

void *kmem_cache_zalloc(struct kmem_cache *cache) {
  void *object = kmem_cache_alloc(cache);
  if (object)
    memset(object, 0, cache->layout.size);
  return object;
}

static void *object_base(const struct kmem_slab *slab, const void *pointer) {
  const struct kmem_cache *cache = slab->cache;
  uint64_t first =
      (uint64_t)(uintptr_t)slab + cache->first_offset + cache->layout.left;
  uint64_t address = (uint64_t)(uintptr_t)pointer;
  if (address < first || (address - first) % cache->slot ||
      (address - first) / cache->slot >= slab->total)
    return NULL;
  return (void *)(uintptr_t)(address - cache->layout.left);
}

void kmem_slab_free(struct kmem_head *head, void *pointer) {
  struct kmem_slab *slab = (struct kmem_slab *)head;
  struct kmem_cache *cache = slab->cache;
  void *base = object_base(slab, pointer);
  if (!base) {
    report("free of misaligned pointer", cache->name, pointer);
    return;
  }
  struct kmem_object *link = object_link(cache, base);
  if (!debug_alloc_enabled()) {
    uint64_t cookie = link_cookie(cache, link);
    if (__atomic_exchange_n(&link->cookie, cookie, __ATOMIC_ACQ_REL) == cookie)
      report("double free", cache->name, pointer);
    else
      magazine_push(cache, &link, 1);
    return;
  }
  struct stack_record *stack = debug_alloc_stack();
  struct alloc_fault fault = {.kind = ALLOC_OK};
  uint64_t flags = spin_lock_irqsave(&cache->lock);
  bool taken = debug_alloc_give(&cache->layout, base, stack, &fault) ||
               fault.kind != ALLOC_DOUBLE_FREE;
  struct kmem_slab *empty =
      taken ? link_return_locked(cache, slab, link) : NULL;
  const char *name = cache->name;
  uint64_t size = cache->layout.size;
  spin_unlock_irqrestore(&cache->lock, flags);
  if (fault.kind != ALLOC_OK)
    debug_alloc_report(name, pointer, size, &fault);
  if (empty) {
    empty->next = NULL;
    release_slabs(empty);
  }
}

void kmem_cache_free(struct kmem_cache *cache, void *object) {
  if (!object)
    return;
  struct kmem_head *head = kmem_head_of(object);
  if (!head || head->magic != KMEM_MAGIC_SLAB) {
    report("invalid pointer", cache ? cache->name : NULL, object);
    return;
  }
  if (((struct kmem_slab *)head)->cache != cache) {
    report("free to wrong cache", cache ? cache->name : NULL, object);
    return;
  }
  kmem_slab_free(head, object);
}

uint64_t kmem_slab_object_size(const struct kmem_head *head,
                               const void *pointer) {
  const struct kmem_slab *slab = (const struct kmem_slab *)head;
  const void *base = object_base(slab, pointer);
  return base ? debug_alloc_requested(&slab->cache->layout, base) : 0;
}

static uint64_t slab_check(struct kmem_cache *cache, struct kmem_slab *slab,
                           uint32_t list) {
  uint64_t errors = 0;
  if (slab->head.magic != KMEM_MAGIC_SLAB || slab->cache != cache ||
      slab->list != list || slab->total != cache->per_slab) {
    klogf(KLOG_ERROR, "kmem: broken slab header in %s at 0x%llx", cache->name,
          (unsigned long long)(uintptr_t)slab);
    debug_memory_error("broken slab header", (uint64_t)(uintptr_t)slab);
    return 1;
  }
  if (slab->isolated)
    return 0;
  uint32_t free = 0;
  for (struct kmem_object *link = slab->freelist; link;
       link = link_next(cache, link)) {
    if (free >= slab->total || !link_valid(slab, link)) {
      klogf(KLOG_ERROR, "kmem: broken free list in %s at 0x%llx", cache->name,
            (unsigned long long)(uintptr_t)link);
      debug_memory_error("broken free list", (uint64_t)(uintptr_t)link);
      return 1;
    }
    free++;
  }
  if (free + slab->inuse != slab->total) {
    klogf(KLOG_ERROR, "kmem: %s slab 0x%llx: %u free + %u used != %u",
          cache->name, (unsigned long long)(uintptr_t)slab, free, slab->inuse,
          slab->total);
    debug_memory_error("lost heap objects", (uint64_t)(uintptr_t)slab);
    errors++;
  }
  for (uint32_t index = 0; index < slab->total; index++) {
    void *base = slab_object(cache, slab, index);
    struct alloc_fault fault;
    if (debug_alloc_verify(&cache->layout, base, &fault))
      continue;
    errors++;
    debug_alloc_report(cache->name, object_pointer(cache, base),
                       cache->layout.size, &fault);
    debug_alloc_repair(&cache->layout, base);
  }
  return errors;
}

uint64_t kmem_check(void) {
  uint64_t errors = 0;
  uint64_t flags = spin_lock_irqsave(&cache_list_lock);
  for (struct kmem_cache *cache = cache_list; cache; cache = cache->next) {
    uint64_t cflags = spin_lock_irqsave(&cache->lock);
    for (uint32_t list = 0; list < SLAB_LISTS; list++)
      for (struct kmem_slab *slab = cache->lists[list]; slab; slab = slab->next)
        errors += slab_check(cache, slab, list);
    spin_unlock_irqrestore(&cache->lock, cflags);
  }
  spin_unlock_irqrestore(&cache_list_lock, flags);
  return errors;
}

bool kmem_describe(const void *pointer) {
  struct kmem_head *head = kmem_head_of(pointer);
  if (!head || head->magic != KMEM_MAGIC_SLAB)
    return false;
  struct kmem_slab *slab = (struct kmem_slab *)head;
  struct kmem_cache *cache = slab->cache;
  uint64_t first = (uint64_t)(uintptr_t)slab + cache->first_offset;
  uint64_t address = (uint64_t)(uintptr_t)pointer;
  if (address < first || (address - first) / cache->slot >= slab->total) {
    klogf(KLOG_INFO, "  slab header of %s, %u of %u objects in use",
          cache->name, slab->inuse, slab->total);
    return true;
  }
  uint32_t index = (uint32_t)((address - first) / cache->slot);
  uint8_t *base = slab_object(cache, slab, index);
  klogf(KLOG_INFO, "  object %u of %s at 0x%llx, size %llu, offset %lld", index,
        cache->name,
        (unsigned long long)(uintptr_t)object_pointer(cache, base),
        (unsigned long long)cache->layout.size,
        (long long)((const uint8_t *)pointer - base) - cache->layout.left);
  if (debug_alloc_enabled())
    debug_alloc_describe((struct alloc_track *)(base + cache->layout.track));
  else
    klogf(KLOG_INFO, "  %s",
          object_link(cache, base)->cookie ==
                  link_cookie(cache, object_link(cache, base))
              ? "free"
              : "in use");
  return true;
}

void kmem_cache_foreach(void (*callback)(const struct kmem_cache_stat *stat,
                                         void *context),
                        void *context) {
  uint64_t flags = spin_lock_irqsave(&cache_list_lock);
  for (struct kmem_cache *cache = cache_list; cache; cache = cache->next) {
    struct kmem_cache_stat stat;
    uint64_t cflags = spin_lock_irqsave(&cache->lock);
    stat.name = cache->name;
    stat.object_size = cache->layout.size;
    stat.objects_total = cache->slabs * cache->per_slab;
    uint64_t cached = 0;
    for (uint32_t cpu = 0; cpu < cache->magazine_cpus; cpu++)
      cached += __atomic_load_n(&cache->magazines[cpu].count, __ATOMIC_RELAXED);
    stat.objects_active = cache->active > cached ? cache->active - cached : 0;
    stat.slabs = cache->slabs;
    stat.slabs_empty = cache->slabs_empty;
    stat.pages_per_slab = cache->slab_pages;
    spin_unlock_irqrestore(&cache->lock, cflags);
    callback(&stat, context);
  }
  spin_unlock_irqrestore(&cache_list_lock, flags);
}
