#include "slab.h"
#include "../kernel/diagnostics/klog.h"
#include "../kernel/sync/spinlock.h"
#include "../lib/kconfig.h"
#include "../lib/string.h"
#include "pmm.h"

#define KMEM_DEBUG IS_ENABLED(CONFIG_KMEM_DEBUG)

#define KMEM_MIN_OBJECT 16ULL
#define KMEM_MIN_ALIGN 8ULL
#define KMEM_MAX_SLAB_PAGES 32ULL
#define KMEM_KEEP_EMPTY 1U
#define KMEM_FREE_COOKIE 0x46524545434F4F4BULL
#define KMEM_POISON 0x6B

enum slab_list { SLAB_PARTIAL, SLAB_FULL, SLAB_EMPTY, SLAB_LISTS };

struct kmem_object {
  struct kmem_object *next;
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
};

struct kmem_cache {
  spinlock_t lock;
  const char *name;
  uint64_t slot;
  uint64_t align;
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
static uint32_t *frame_head;
static uint64_t frame_count;
static uint64_t pages_total;
static bool kmem_ready;

static uint64_t align_up(uint64_t value, uint64_t align) {
  return (value + align - 1) & ~(align - 1);
}

static void report(const char *what, const char *name, const void *pointer) {
  klogf(KLOG_ERROR, "kmem: %s in %s at 0x%llx", what, name ? name : "?",
        (unsigned long long)(uintptr_t)pointer);
}

void *kmem_pages_alloc(uint64_t pages) {
  if (!frame_head || !pages)
    return NULL;
  uint64_t physical = pmm_allocate_contiguous(pages);
  if (!physical)
    return NULL;
  uint64_t frame = physical / PMM_PAGE_SIZE;
  if (frame + pages > frame_count) {
    pmm_free_contiguous(physical, pages);
    return NULL;
  }
  for (uint64_t index = 0; index < pages; index++)
    frame_head[frame + index] = (uint32_t)index;
  __atomic_fetch_add(&pages_total, pages, __ATOMIC_RELAXED);
  return pmm_physical_to_virtual(physical);
}

void kmem_pages_free(void *base, uint64_t pages) {
  uint64_t physical = pmm_virtual_to_physical((uint64_t)(uintptr_t)base);
  if (!physical || !pages)
    return;
  uint64_t frame = physical / PMM_PAGE_SIZE;
  for (uint64_t index = 0; index < pages; index++)
    frame_head[frame + index] = 0;
  __atomic_fetch_sub(&pages_total, pages, __ATOMIC_RELAXED);
  pmm_free_contiguous(physical, pages);
}

struct kmem_head *kmem_head_of(const void *pointer) {
  if (!frame_head)
    return NULL;
  uint64_t physical = pmm_virtual_to_physical((uint64_t)(uintptr_t)pointer);
  if (!physical)
    return NULL;
  uint64_t frame = physical / PMM_PAGE_SIZE;
  if (frame >= frame_count)
    return NULL;
  uint64_t distance = frame_head[frame];
  if (distance > frame)
    return NULL;
  return (struct kmem_head *)pmm_physical_to_virtual((frame - distance) *
                                                     PMM_PAGE_SIZE);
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
  cache->align = align;
  cache->slot = align_up(size, align);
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

static struct kmem_slab *slab_create(struct kmem_cache *cache) {
  if (!cache->per_slab)
    return NULL;
  struct kmem_slab *slab = kmem_pages_alloc(cache->slab_pages);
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
  for (uint32_t index = cache->per_slab; index > 0; index--) {
    struct kmem_object *object = slab_object(cache, slab, index - 1);
    if (KMEM_DEBUG)
      memset(object, KMEM_POISON, cache->slot);
    object->next = slab->freelist;
    object->cookie = KMEM_FREE_COOKIE ^ (uint64_t)(uintptr_t)object;
    slab->freelist = object;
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
  frame_count = pmm_total_bytes() / PMM_PAGE_SIZE;
  uint64_t table_pages =
      (frame_count * sizeof(uint32_t) + PMM_PAGE_SIZE - 1) / PMM_PAGE_SIZE;
  uint64_t physical = pmm_allocate_contiguous(table_pages);
  if (!physical) {
    klog(KLOG_ERROR, "kmem: frame table allocation failed");
    return false;
  }
  frame_head = pmm_physical_to_virtual(physical);
  memset(frame_head, 0, table_pages * PMM_PAGE_SIZE);
  cache_setup(&cache_cache, "kmem_cache", sizeof(struct kmem_cache), 64, 0);
  cache_register(&cache_cache);
  kmem_ready = true;
  klogf(KLOG_OK, "kmem: slab allocator ready, frame table %llu KiB, debug %s",
        (unsigned long long)(table_pages * PMM_PAGE_SIZE / 1024),
        KMEM_DEBUG ? "on" : "off");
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

uint64_t kmem_cache_shrink(struct kmem_cache *cache) {
  if (!cache)
    return 0;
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
  struct kmem_slab *chain = NULL;
  uint64_t cflags = spin_lock_irqsave(&cache->lock);
  if (cache->active)
    klogf(KLOG_WARN, "kmem: destroying %s with %llu live objects", cache->name,
          (unsigned long long)cache->active);
  for (uint32_t list = 0; list < SLAB_LISTS; list++) {
    while (cache->lists[list]) {
      struct kmem_slab *slab = cache->lists[list];
      list_remove(cache, slab);
      slab->next = chain;
      chain = slab;
    }
  }
  spin_unlock_irqrestore(&cache->lock, cflags);
  release_slabs(chain);
  kmem_cache_free(&cache_cache, cache);
}

static void check_poison(struct kmem_cache *cache, struct kmem_object *object) {
  const uint8_t *bytes = (const uint8_t *)object;
  for (uint64_t index = sizeof(*object); index < cache->slot; index++) {
    if (bytes[index] != KMEM_POISON) {
      report("write after free", cache->name, object);
      return;
    }
  }
}

void *kmem_cache_alloc(struct kmem_cache *cache) {
  if (!cache)
    return NULL;
  struct kmem_object *object = NULL;
  for (;;) {
    uint64_t flags = spin_lock_irqsave(&cache->lock);
    struct kmem_slab *slab = cache->lists[SLAB_PARTIAL];
    if (!slab)
      slab = cache->lists[SLAB_EMPTY];
    if (slab) {
      object = slab->freelist;
      slab->freelist = object->next;
      slab->inuse++;
      cache->active++;
      if (slab->inuse == slab->total)
        list_move(cache, slab, SLAB_FULL);
      else if (slab->list == SLAB_EMPTY)
        list_move(cache, slab, SLAB_PARTIAL);
      spin_unlock_irqrestore(&cache->lock, flags);
      break;
    }
    spin_unlock_irqrestore(&cache->lock, flags);
    struct kmem_slab *fresh = slab_create(cache);
    if (!fresh)
      return NULL;
    flags = spin_lock_irqsave(&cache->lock);
    list_add(cache, fresh, SLAB_EMPTY);
    cache->slabs++;
    cache->slabs_empty++;
    spin_unlock_irqrestore(&cache->lock, flags);
  }
  if (KMEM_DEBUG)
    check_poison(cache, object);
  object->cookie = 0;
  return object;
}

void *kmem_cache_zalloc(struct kmem_cache *cache) {
  void *object = kmem_cache_alloc(cache);
  if (object)
    memset(object, 0, cache->slot);
  return object;
}

void kmem_slab_free(struct kmem_head *head, void *pointer) {
  struct kmem_slab *slab = (struct kmem_slab *)head;
  struct kmem_cache *cache = slab->cache;
  uint64_t base = (uint64_t)(uintptr_t)slab + cache->first_offset;
  uint64_t address = (uint64_t)(uintptr_t)pointer;
  if (address < base || (address - base) % cache->slot ||
      (address - base) / cache->slot >= slab->total) {
    report("free of misaligned pointer", cache->name, pointer);
    return;
  }
  struct kmem_object *object = pointer;
  if (object->cookie == (KMEM_FREE_COOKIE ^ address)) {
    report("double free", cache->name, pointer);
    return;
  }
  if (KMEM_DEBUG)
    memset(object, KMEM_POISON, cache->slot);
  uint64_t flags = spin_lock_irqsave(&cache->lock);
  if (KMEM_DEBUG) {
    for (struct kmem_object *walk = slab->freelist; walk; walk = walk->next) {
      if (walk == object) {
        spin_unlock_irqrestore(&cache->lock, flags);
        report("double free", cache->name, pointer);
        return;
      }
    }
  }
  object->next = slab->freelist;
  object->cookie = KMEM_FREE_COOKIE ^ address;
  slab->freelist = object;
  slab->inuse--;
  cache->active--;
  struct kmem_slab *chain = NULL;
  if (slab->inuse == 0) {
    list_move(cache, slab, SLAB_EMPTY);
    if (cache->slabs_empty > KMEM_KEEP_EMPTY) {
      list_remove(cache, slab);
      cache->slabs_empty--;
      cache->slabs--;
      slab->next = NULL;
      chain = slab;
    }
  } else if (slab->list == SLAB_FULL) {
    list_move(cache, slab, SLAB_PARTIAL);
  }
  spin_unlock_irqrestore(&cache->lock, flags);
  release_slabs(chain);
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

uint64_t kmem_slab_object_size(const struct kmem_head *head) {
  return ((const struct kmem_slab *)head)->cache->slot;
}

void kmem_cache_foreach(void (*callback)(const struct kmem_cache_stat *stat,
                                         void *context),
                        void *context) {
  uint64_t flags = spin_lock_irqsave(&cache_list_lock);
  for (struct kmem_cache *cache = cache_list; cache; cache = cache->next) {
    struct kmem_cache_stat stat;
    uint64_t cflags = spin_lock_irqsave(&cache->lock);
    stat.name = cache->name;
    stat.object_size = cache->slot;
    stat.objects_total = cache->slabs * cache->per_slab;
    stat.objects_active = cache->active;
    stat.slabs = cache->slabs;
    stat.slabs_empty = cache->slabs_empty;
    stat.pages_per_slab = cache->slab_pages;
    spin_unlock_irqrestore(&cache->lock, cflags);
    callback(&stat, context);
  }
  spin_unlock_irqrestore(&cache_list_lock, flags);
}
