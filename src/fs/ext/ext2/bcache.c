#include "include/ext2_bcache.h"
#include "include/ext2_types.h"
#include "include/ext2_block.h"
#include "../../../drivers/interrupts/timer.h"
#include "../../../io/storage/block_device.h"
#include <kernel/klog.h>
#include "../../../kernel/sync/mutex.h"
#include "../../../lib/string.h"
#include "../../../mm/kmalloc.h"
#include "../../../mm/oom.h"
#include "../../../mm/pmm.h"
#include <mm/page.h>

#define BCACHE_RUN_BYTES (512u * 1024u)
#define BCACHE_HASH_MIN_BITS 10u
#define BCACHE_HASH_MAX_BITS 31u
#define BCACHE_HASH_LOAD 2u
#define BCACHE_DIRTY_PERCENT 10u
#define BCACHE_DIRTY_MIN 64u
#define BCACHE_SPARE_KEEP 64u

struct bpage;

struct bentry {
  uint32_t block;
  uint8_t slot;
  bool used;
  bool dirty;
  struct bpage *page;
  struct bentry *hash_next;
  struct bentry *lru_prev;
  struct bentry *lru_next;
  struct bentry *dirty_next;
};

struct bpage {
  uint8_t *data;
  struct bpage *next;
  struct bpage *prev;
  struct bpage *all_next;
  struct bpage *all_prev;
  uint8_t used;
  uint8_t dirty;
  bool partial;
  struct bentry slots[];
};

struct ext2_bcache {
  struct ext2_volume *vol;
  mutex_t mutex;
  struct bentry **buckets;
  uint32_t hash_bits;
  uint32_t hash_retry_at;
  uint8_t *run_buffer;
  uint64_t run_phys;
  uint32_t block_size;
  uint32_t per_page;
  uint32_t entry_count;
  uint32_t dirty_count;
  uint32_t dirty_limit;
  uint64_t page_count;
  uint64_t clean_pages;
  uint64_t published_pages;
  uint64_t published_clean;
  uint64_t spare_count;
  struct bentry *lru_head;
  struct bentry *lru_tail;
  struct bentry *dirty_head;
  struct bpage *partial_head;
  struct bpage *all_head;
  struct bpage *spare_head;
  uint64_t first_dirty_ms;
  bool ready;
  uint64_t stat_hits, stat_misses, stat_checkpoints, stat_runs;
  struct ext2_bcache *next;
};

static mutex_t caches_lock;
static struct ext2_bcache *caches;
static bool hooks_registered;
static uint64_t total_pages;
static uint64_t total_clean;
static uint64_t total_dirty_bytes;
static uint64_t global_dirty_limit_bytes;

static void publish(struct ext2_bcache *c) {
  uint64_t pages = __atomic_add_fetch(
      &total_pages, c->page_count - c->published_pages, __ATOMIC_RELAXED);
  uint64_t clean = __atomic_add_fetch(
      &total_clean, c->clean_pages - c->published_clean, __ATOMIC_RELAXED);
  c->published_pages = c->page_count;
  c->published_clean = c->clean_pages;
  pmm_cache_update(pages, clean);
}

static uint8_t *entry_data(struct ext2_bcache *c, const struct bentry *e) {
  return e->page->data + (uint32_t)e->slot * c->block_size;
}

static uint32_t hash_of(uint32_t block, uint32_t bits) {
  return (uint32_t)(block * 2654435761u) >> (32u - bits);
}

static void lru_unlink(struct ext2_bcache *c, struct bentry *e) {
  if (e->lru_prev)
    e->lru_prev->lru_next = e->lru_next;
  else
    c->lru_head = e->lru_next;
  if (e->lru_next)
    e->lru_next->lru_prev = e->lru_prev;
  else
    c->lru_tail = e->lru_prev;
  e->lru_prev = e->lru_next = NULL;
}

static void lru_push_front(struct ext2_bcache *c, struct bentry *e) {
  e->lru_prev = NULL;
  e->lru_next = c->lru_head;
  if (c->lru_head)
    c->lru_head->lru_prev = e;
  c->lru_head = e;
  if (!c->lru_tail)
    c->lru_tail = e;
}

static void hash_insert(struct ext2_bcache *c, struct bentry *e) {
  uint32_t h = hash_of(e->block, c->hash_bits);
  e->hash_next = c->buckets[h];
  c->buckets[h] = e;
}

static void hash_remove(struct ext2_bcache *c, struct bentry *e) {
  struct bentry **link = &c->buckets[hash_of(e->block, c->hash_bits)];
  while (*link) {
    if (*link == e) {
      *link = e->hash_next;
      e->hash_next = NULL;
      return;
    }
    link = &(*link)->hash_next;
  }
}

static struct bentry *lookup(struct ext2_bcache *c, uint32_t block) {
  for (struct bentry *e = c->buckets[hash_of(block, c->hash_bits)]; e;
       e = e->hash_next)
    if (e->block == block)
      return e;
  return NULL;
}

static void hash_grow(struct ext2_bcache *c) {
  if (c->hash_bits >= BCACHE_HASH_MAX_BITS ||
      c->entry_count <= (1u << c->hash_bits) * BCACHE_HASH_LOAD ||
      c->entry_count < c->hash_retry_at)
    return;
  uint32_t bits = c->hash_bits + 1;
  struct bentry **grown = kcalloc((size_t)1 << bits, sizeof(*grown));
  if (!grown) {
    c->hash_retry_at = c->entry_count + (1u << c->hash_bits);
    return;
  }
  uint32_t old_size = 1u << c->hash_bits;
  for (uint32_t i = 0; i < old_size; i++) {
    struct bentry *e = c->buckets[i];
    while (e) {
      struct bentry *next = e->hash_next;
      uint32_t h = hash_of(e->block, bits);
      e->hash_next = grown[h];
      grown[h] = e;
      e = next;
    }
  }
  kfree(c->buckets);
  c->buckets = grown;
  c->hash_bits = bits;
}

static void partial_link(struct ext2_bcache *c, struct bpage *p) {
  p->prev = NULL;
  p->next = c->partial_head;
  if (c->partial_head)
    c->partial_head->prev = p;
  c->partial_head = p;
  p->partial = true;
}

static void partial_unlink(struct ext2_bcache *c, struct bpage *p) {
  if (p->prev)
    p->prev->next = p->next;
  else
    c->partial_head = p->next;
  if (p->next)
    p->next->prev = p->prev;
  p->next = p->prev = NULL;
  p->partial = false;
}

static void all_link(struct ext2_bcache *c, struct bpage *p) {
  p->all_prev = NULL;
  p->all_next = c->all_head;
  if (c->all_head)
    c->all_head->all_prev = p;
  c->all_head = p;
}

static void all_unlink(struct ext2_bcache *c, struct bpage *p) {
  if (p->all_prev)
    p->all_prev->all_next = p->all_next;
  else
    c->all_head = p->all_next;
  if (p->all_next)
    p->all_next->all_prev = p->all_prev;
  p->all_next = p->all_prev = NULL;
}

static size_t page_desc_bytes(struct ext2_bcache *c) {
  return sizeof(struct bpage) + c->per_page * sizeof(struct bentry);
}

static struct bpage *page_new(struct ext2_bcache *c) {
  uint64_t phys = pmm_allocate_page_nozero();
  if (!phys)
    return NULL;
  struct bpage *p = c->spare_head;
  if (p) {
    c->spare_head = p->next;
    c->spare_count--;
  } else {
    p = kmalloc(page_desc_bytes(c));
    if (!p) {
      pmm_free_page(phys);
      return NULL;
    }
  }
  memset(p, 0, page_desc_bytes(c));
  page_mark(phys, 1, PAGE_CACHE);
  p->data = (uint8_t *)pmm_physical_to_virtual(phys);
  for (uint32_t i = 0; i < c->per_page; i++) {
    p->slots[i].page = p;
    p->slots[i].slot = (uint8_t)i;
  }
  all_link(c, p);
  partial_link(c, p);
  c->page_count++;
  c->clean_pages++;
  publish(c);
  return p;
}

static void page_release(struct ext2_bcache *c, struct bpage *p) {
  if (p->partial)
    partial_unlink(c, p);
  all_unlink(c, p);
  pmm_free_page(pmm_virtual_to_physical((uint64_t)(uintptr_t)p->data));
  p->data = NULL;
  c->page_count--;
  c->clean_pages--;
  p->next = c->spare_head;
  c->spare_head = p;
  c->spare_count++;
}

static struct bentry *slot_take(struct ext2_bcache *c, struct bpage *p) {
  for (uint32_t i = 0; i < c->per_page; i++) {
    struct bentry *e = &p->slots[i];
    if (e->used)
      continue;
    e->used = true;
    p->used++;
    if (p->used == c->per_page)
      partial_unlink(c, p);
    return e;
  }
  return NULL;
}

static void slot_release(struct ext2_bcache *c, struct bentry *e) {
  struct bpage *p = e->page;
  e->used = false;
  e->dirty = false;
  e->dirty_next = NULL;
  p->used--;
  c->entry_count--;
  if (!p->partial)
    partial_link(c, p);
}

static void evict_entry(struct ext2_bcache *c, struct bentry *e) {
  hash_remove(c, e);
  lru_unlink(c, e);
  slot_release(c, e);
}

static void trim_spares(struct ext2_bcache *c, uint64_t keep) {
  while (c->spare_head && c->spare_count > keep) {
    struct bpage *p = c->spare_head;
    c->spare_head = p->next;
    c->spare_count--;
    kfree(p);
  }
}

static void total_dirty_sub(struct ext2_bcache *c, uint32_t blocks) {
  (void)__atomic_sub_fetch(&total_dirty_bytes,
                           (uint64_t)blocks * c->block_size, __ATOMIC_RELAXED);
}

static void release_all(struct ext2_bcache *c) {
  while (c->all_head) {
    struct bpage *p = c->all_head;
    c->all_head = p->all_next;
    pmm_free_page(pmm_virtual_to_physical((uint64_t)(uintptr_t)p->data));
    kfree(p);
  }
  trim_spares(c, 0);
  if (c->run_buffer) {
    pmm_free_contiguous(c->run_phys, BCACHE_RUN_BYTES / PMM_PAGE_SIZE);
    c->run_buffer = NULL;
    c->run_phys = 0;
  }
  kfree(c->buckets);
  c->buckets = NULL;
  c->hash_bits = 0;
  c->hash_retry_at = 0;
  c->lru_head = c->lru_tail = NULL;
  c->dirty_head = NULL;
  c->partial_head = NULL;
  c->entry_count = 0;
  total_dirty_sub(c, c->dirty_count);
  c->dirty_count = 0;
  c->page_count = 0;
  c->clean_pages = 0;
  c->first_dirty_ms = 0;
  publish(c);
}

static uint64_t bcache_reclaim(uint64_t want_pages);

static uint64_t bcache_shrinker(uint64_t want_pages, void *ctx) {
  (void)ctx;
  return bcache_reclaim(want_pages ? want_pages : 1);
}

static bool setup(struct ext2_bcache *c) {
  if (c->ready)
    return true;
  uint32_t size = c->vol->block_size;
  if (size < 1024 || size > PMM_PAGE_SIZE || PMM_PAGE_SIZE % size)
    return false;
  c->block_size = size;
  c->per_page = (uint32_t)(PMM_PAGE_SIZE / size);
  if (!c->buckets) {
    c->buckets = kcalloc((size_t)1 << BCACHE_HASH_MIN_BITS, sizeof(*c->buckets));
    if (!c->buckets)
      return false;
    c->hash_bits = BCACHE_HASH_MIN_BITS;
  }
  if (!c->run_buffer) {
    uint64_t run_phys = pmm_allocate_contiguous(BCACHE_RUN_BYTES / PMM_PAGE_SIZE);
    if (run_phys) {
      c->run_phys = run_phys;
      c->run_buffer = (uint8_t *)pmm_physical_to_virtual(run_phys);
    }
    else
      klog(KLOG_WARN, "ext2: buffer cache without write coalescing");
  }
  uint64_t limit = pmm_total_bytes() / 100u * BCACHE_DIRTY_PERCENT / c->block_size;
  if (limit < BCACHE_DIRTY_MIN)
    limit = BCACHE_DIRTY_MIN;
  if (limit > UINT32_MAX)
    limit = UINT32_MAX;
  c->dirty_limit = (uint32_t)limit;
  global_dirty_limit_bytes = pmm_total_bytes() / 100u * BCACHE_DIRTY_PERCENT;
  if (!__atomic_exchange_n(&hooks_registered, true, __ATOMIC_ACQ_REL)) {
    pmm_set_reclaim_hook(bcache_reclaim);
    (void)oom_shrinker_register(bcache_shrinker, NULL);
  }
  c->ready = true;
  klogf(KLOG_OK, "ext2: page cache on, block %u bytes, dirty limit %u KiB",
        c->block_size, (uint32_t)((uint64_t)c->dirty_limit * c->block_size / 1024u));
  return true;
}

static bool disk_io(struct ext2_bcache *c, bool write, uint32_t block, void *buffer, uint32_t count) {
  uint32_t spb = c->block_size / BLOCK_SECTOR_SIZE;
  uint32_t sector = block * spb;
  return write ? fs_source_write(&c->vol->source, sector, buffer, count * spb)
               : fs_source_read(&c->vol->source, sector, buffer, count * spb);
}

static struct bentry *dirty_merge(struct bentry *a, struct bentry *b) {
  struct bentry *head = NULL;
  struct bentry **tail = &head;
  while (a && b) {
    if (a->block <= b->block) {
      *tail = a;
      a = a->dirty_next;
    } else {
      *tail = b;
      b = b->dirty_next;
    }
    tail = &(*tail)->dirty_next;
  }
  *tail = a ? a : b;
  return head;
}

static struct bentry *dirty_sort(struct bentry *list) {
  if (!list || !list->dirty_next)
    return list;
  struct bentry *slow = list;
  struct bentry *fast = list->dirty_next;
  while (fast && fast->dirty_next) {
    slow = slow->dirty_next;
    fast = fast->dirty_next->dirty_next;
  }
  struct bentry *right = slow->dirty_next;
  slow->dirty_next = NULL;
  return dirty_merge(dirty_sort(list), dirty_sort(right));
}

static void mark_clean(struct ext2_bcache *c, struct bentry *e) {
  e->dirty = false;
  e->dirty_next = NULL;
  if (--e->page->dirty == 0)
    c->clean_pages++;
}

static bool checkpoint_body(struct ext2_bcache *c) {
  struct bentry *e = dirty_sort(c->dirty_head);
  c->dirty_head = NULL;
  uint32_t max_run = c->run_buffer ? BCACHE_RUN_BYTES / c->block_size : 1;
  bool ok = true;
  while (e) {
    struct bentry *last = e;
    uint32_t run = 1;
    while (run < max_run && last->dirty_next &&
           last->dirty_next->block == last->block + 1) {
      last = last->dirty_next;
      run++;
    }
    if (run == 1) {
      ok &= disk_io(c, true, e->block, entry_data(c, e), 1);
    } else {
      uint32_t k = 0;
      for (struct bentry *it = e; k < run; it = it->dirty_next, k++)
        memcpy(c->run_buffer + k * c->block_size, entry_data(c, it), c->block_size);
      ok &= disk_io(c, true, e->block, c->run_buffer, run);
    }
    struct bentry *next = last->dirty_next;
    for (uint32_t k = 0; k < run; k++) {
      struct bentry *it = e;
      e = e->dirty_next;
      mark_clean(c, it);
    }
    e = next;
    c->stat_runs++;
  }
  total_dirty_sub(c, c->dirty_count);
  c->dirty_count = 0;
  c->first_dirty_ms = 0;
  c->stat_checkpoints++;
  publish(c);
  (void)fs_source_flush(&c->vol->source);
  if (!ok)
    klog(KLOG_ERROR, "ext2: checkpoint write failed");
  return ok;
}

static bool checkpoint_locked(struct ext2_bcache *c) {
  if (!c->ready || !c->dirty_count)
    return true;
  return checkpoint_body(c);
}

static uint64_t shrink_locked(struct ext2_bcache *c, uint64_t want) {
  uint64_t freed = 0;
  struct bpage *p = c->partial_head;
  while (p && freed < want) {
    struct bpage *next = p->next;
    if (!p->used) {
      page_release(c, p);
      freed++;
    }
    p = next;
  }
  struct bentry *e = c->lru_tail;
  while (e && freed < want) {
    struct bpage *page = e->page;
    struct bentry *prev = e->lru_prev;
    if (page->dirty) {
      e = prev;
      continue;
    }
    while (prev && prev->page == page)
      prev = prev->lru_prev;
    for (uint32_t i = 0; i < c->per_page; i++)
      if (page->slots[i].used)
        evict_entry(c, &page->slots[i]);
    page_release(c, page);
    freed++;
    e = prev;
  }
  if (freed)
    publish(c);
  return freed;
}

static uint64_t bcache_reclaim(uint64_t want_pages) {
  if (!mutex_trylock(&caches_lock))
    return 0;
  uint64_t freed = 0;
  for (struct ext2_bcache *c = caches; c && freed < want_pages; c = c->next) {
    if (!mutex_trylock(&c->mutex))
      continue;
    if (c->ready)
      freed += shrink_locked(c, want_pages - freed);
    mutex_unlock(&c->mutex);
  }
  mutex_unlock(&caches_lock);
  return freed;
}

static struct bentry *clean_tail(struct ext2_bcache *c) {
  struct bentry *e = c->lru_tail;
  while (e && e->dirty)
    e = e->lru_prev;
  return e;
}

static struct bentry *take_entry(struct ext2_bcache *c) {
  if (!c->partial_head && pmm_cache_may_grow())
    (void)page_new(c);
  if (c->partial_head)
    return slot_take(c, c->partial_head);
  struct bentry *victim = clean_tail(c);
  if (!victim) {
    checkpoint_locked(c);
    victim = clean_tail(c);
  }
  if (!victim)
    return page_new(c) ? slot_take(c, c->partial_head) : NULL;
  struct bpage *page = victim->page;
  evict_entry(c, victim);
  return slot_take(c, page);
}

static struct bentry *insert(struct ext2_bcache *c, uint32_t block) {
  struct bentry *e = take_entry(c);
  if (!e)
    return NULL;
  e->block = block;
  e->dirty = false;
  e->dirty_next = NULL;
  hash_insert(c, e);
  lru_push_front(c, e);
  c->entry_count++;
  hash_grow(c);
  return e;
}

static void touch(struct ext2_bcache *c, struct bentry *e) {
  if (c->lru_head == e)
    return;
  lru_unlink(c, e);
  lru_push_front(c, e);
}

static void mark_dirty(struct ext2_bcache *c, struct bentry *e) {
  if (!e->dirty) {
    e->dirty = true;
    e->dirty_next = c->dirty_head;
    c->dirty_head = e;
    c->dirty_count++;
    if (e->page->dirty++ == 0) {
      c->clean_pages--;
      publish(c);
    }
    (void)__atomic_add_fetch(&total_dirty_bytes, c->block_size,
                             __ATOMIC_RELAXED);
    if (!c->first_dirty_ms)
      c->first_dirty_ms = timer_ticks();
  }
  if (c->dirty_count >= c->dirty_limit ||
      __atomic_load_n(&total_dirty_bytes, __ATOMIC_RELAXED) >=
          global_dirty_limit_bytes)
    checkpoint_locked(c);
}

bool ext2_bcache_read(struct ext2_volume *vol, uint32_t block, void *out) {
  struct ext2_bcache *c = vol->cache;
  MUTEX_SCOPE(&c->mutex);
  if (!setup(c))
    return disk_io(c, false, block, out, 1);
  struct bentry *e = lookup(c, block);
  if (e) {
    c->stat_hits++;
    touch(c, e);
    memcpy(out, entry_data(c, e), c->block_size);
    return true;
  }
  c->stat_misses++;
  e = insert(c, block);
  if (!e)
    return disk_io(c, false, block, out, 1);
  if (!disk_io(c, false, block, entry_data(c, e), 1)) {
    evict_entry(c, e);
    return false;
  }
  memcpy(out, entry_data(c, e), c->block_size);
  return true;
}

bool ext2_bcache_write(struct ext2_volume *vol, uint32_t block, const void *in,
                       uint32_t count) {
  struct ext2_bcache *c = vol->cache;
  MUTEX_SCOPE(&c->mutex);
  if (!setup(c))
    return disk_io(c, true, block, (void *)in, count);
  const uint8_t *bytes = (const uint8_t *)in;
  for (uint32_t k = 0; k < count; k++) {
    struct bentry *e = lookup(c, block + k);
    if (!e)
      e = insert(c, block + k);
    else
      touch(c, e);
    if (!e) {
      if (!disk_io(c, true, block + k, (void *)(bytes + k * c->block_size), 1))
        return false;
      continue;
    }
    memcpy(entry_data(c, e), bytes + k * c->block_size, c->block_size);
    mark_dirty(c, e);
  }
  return true;
}

bool ext2_bcache_checkpoint(struct ext2_volume *vol) {
  struct ext2_bcache *c = vol->cache;
  MUTEX_SCOPE(&c->mutex);
  return checkpoint_locked(c);
}

void ext2_bcache_tick(struct ext2_volume *vol) {
  struct ext2_bcache *c = vol->cache;
  MUTEX_SCOPE(&c->mutex);
  if (!c->ready || !c->dirty_count)
    return;
  uint64_t age = timer_ticks() - c->first_dirty_ms;
  if (age >= EXT2_BCACHE_MAX_AGE_MS || c->dirty_count >= c->dirty_limit / 2)
    checkpoint_locked(c);
}

void ext2_bcache_tick_global(void) {
  MUTEX_SCOPE(&caches_lock);
  uint64_t target = pmm_cache_shrink_target();
  for (struct ext2_bcache *c = caches; c; c = c->next) {
    MUTEX_SCOPE(&c->mutex);
    if (!c->ready)
      continue;
    if (target) {
      uint64_t freed = shrink_locked(c, target);
      target = freed < target ? target - freed : 0;
    }
    trim_spares(c, BCACHE_SPARE_KEEP);
  }
}

bool ext2_bcache_create(struct ext2_volume *vol) {
  struct ext2_bcache *c = kzalloc(sizeof(*c));
  if (!c)
    return false;
  c->vol = vol;
  vol->cache = c;
  MUTEX_SCOPE(&caches_lock);
  c->next = caches;
  caches = c;
  return true;
}

void ext2_bcache_destroy(struct ext2_volume *vol, bool write_back) {
  struct ext2_bcache *c = vol->cache;
  if (!c)
    return;
  {
    MUTEX_SCOPE(&c->mutex);
    if (write_back)
      (void)checkpoint_locked(c);
    release_all(c);
    c->ready = false;
  }
  {
    MUTEX_SCOPE(&caches_lock);
    for (struct ext2_bcache **link = &caches; *link; link = &(*link)->next)
      if (*link == c) {
        *link = c->next;
        break;
      }
  }
  vol->cache = NULL;
  kfree(c);
}

void ext2_bcache_stats(struct ext2_volume *vol, struct ext2_bcache_stats *out) {
  struct ext2_bcache *c = vol->cache;
  MUTEX_SCOPE(&c->mutex);
  out->capacity = c->entry_count;
  out->dirty = c->dirty_count;
  out->hits = c->stat_hits;
  out->misses = c->stat_misses;
  out->checkpoints = c->stat_checkpoints;
  out->runs = c->stat_runs;
}
