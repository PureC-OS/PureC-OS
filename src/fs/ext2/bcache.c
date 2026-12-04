#include "include/ext2_bcache.h"
#include "include/ext2_types.h"
#include "include/ext2_block.h"
#include "../../drivers/interrupts/timer.h"
#include "../../io/storage/block_device.h"
#include "../../kernel/diagnostics/klog.h"
#include "../../kernel/sync/mutex.h"
#include "../../lib/string.h"
#include "../../mm/kmalloc.h"
#include "../../mm/oom/oom_reclaim.h"
#include "../../mm/pmm.h"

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

static mutex_t bcache_mutex;
static struct bentry **buckets;
static uint32_t hash_bits;
static uint32_t hash_retry_at;
static uint8_t *run_buffer;
static uint32_t block_size;
static uint32_t per_page;
static uint32_t entry_count;
static uint32_t dirty_count;
static uint32_t dirty_limit;
static uint64_t page_count;
static uint64_t clean_pages;
static uint64_t spare_count;
static struct bentry *lru_head;
static struct bentry *lru_tail;
static struct bentry *dirty_head;
static struct bpage *partial_head;
static struct bpage *all_head;
static struct bpage *spare_head;
static uint64_t first_dirty_ms;
static bool ready;
static bool hooks_registered;
static uint64_t stat_hits, stat_misses, stat_checkpoints, stat_runs;
static char bound_device[32];

void ext2_bcache_bind(const char *device) {
  MUTEX_SCOPE(&bcache_mutex);
  uint32_t n = 0;
  while (device && device[n] && n + 1 < sizeof(bound_device)) {
    bound_device[n] = device[n];
    n++;
  }
  bound_device[n] = '\0';
}

static bool device_matches(void) {
  return !bound_device[0] || strcmp(block_device_name(), bound_device) == 0;
}

static void publish(void) { pmm_cache_update(page_count, clean_pages); }

static uint8_t *entry_data(const struct bentry *e) {
  return e->page->data + (uint32_t)e->slot * block_size;
}

static uint32_t hash_of(uint32_t block, uint32_t bits) {
  return (uint32_t)(block * 2654435761u) >> (32u - bits);
}

static void lru_unlink(struct bentry *e) {
  if (e->lru_prev)
    e->lru_prev->lru_next = e->lru_next;
  else
    lru_head = e->lru_next;
  if (e->lru_next)
    e->lru_next->lru_prev = e->lru_prev;
  else
    lru_tail = e->lru_prev;
  e->lru_prev = e->lru_next = NULL;
}

static void lru_push_front(struct bentry *e) {
  e->lru_prev = NULL;
  e->lru_next = lru_head;
  if (lru_head)
    lru_head->lru_prev = e;
  lru_head = e;
  if (!lru_tail)
    lru_tail = e;
}

static void hash_insert(struct bentry *e) {
  uint32_t h = hash_of(e->block, hash_bits);
  e->hash_next = buckets[h];
  buckets[h] = e;
}

static void hash_remove(struct bentry *e) {
  struct bentry **link = &buckets[hash_of(e->block, hash_bits)];
  while (*link) {
    if (*link == e) {
      *link = e->hash_next;
      e->hash_next = NULL;
      return;
    }
    link = &(*link)->hash_next;
  }
}

static struct bentry *lookup(uint32_t block) {
  for (struct bentry *e = buckets[hash_of(block, hash_bits)]; e;
       e = e->hash_next)
    if (e->block == block)
      return e;
  return NULL;
}

static void hash_grow(void) {
  if (hash_bits >= BCACHE_HASH_MAX_BITS ||
      entry_count <= (1u << hash_bits) * BCACHE_HASH_LOAD ||
      entry_count < hash_retry_at)
    return;
  uint32_t bits = hash_bits + 1;
  struct bentry **grown = kcalloc((size_t)1 << bits, sizeof(*grown));
  if (!grown) {
    hash_retry_at = entry_count + (1u << hash_bits);
    return;
  }
  uint32_t old_size = 1u << hash_bits;
  for (uint32_t i = 0; i < old_size; i++) {
    struct bentry *e = buckets[i];
    while (e) {
      struct bentry *next = e->hash_next;
      uint32_t h = hash_of(e->block, bits);
      e->hash_next = grown[h];
      grown[h] = e;
      e = next;
    }
  }
  kfree(buckets);
  buckets = grown;
  hash_bits = bits;
}

static void partial_link(struct bpage *p) {
  p->prev = NULL;
  p->next = partial_head;
  if (partial_head)
    partial_head->prev = p;
  partial_head = p;
  p->partial = true;
}

static void partial_unlink(struct bpage *p) {
  if (p->prev)
    p->prev->next = p->next;
  else
    partial_head = p->next;
  if (p->next)
    p->next->prev = p->prev;
  p->next = p->prev = NULL;
  p->partial = false;
}

static void all_link(struct bpage *p) {
  p->all_prev = NULL;
  p->all_next = all_head;
  if (all_head)
    all_head->all_prev = p;
  all_head = p;
}

static void all_unlink(struct bpage *p) {
  if (p->all_prev)
    p->all_prev->all_next = p->all_next;
  else
    all_head = p->all_next;
  if (p->all_next)
    p->all_next->all_prev = p->all_prev;
  p->all_next = p->all_prev = NULL;
}

static size_t page_desc_bytes(void) {
  return sizeof(struct bpage) + per_page * sizeof(struct bentry);
}

static struct bpage *page_new(void) {
  uint64_t phys = pmm_allocate_page_nozero();
  if (!phys)
    return NULL;
  struct bpage *p = spare_head;
  if (p) {
    spare_head = p->next;
    spare_count--;
  } else {
    p = kmalloc(page_desc_bytes());
    if (!p) {
      pmm_free_page(phys);
      return NULL;
    }
  }
  memset(p, 0, page_desc_bytes());
  p->data = (uint8_t *)pmm_physical_to_virtual(phys);
  for (uint32_t i = 0; i < per_page; i++) {
    p->slots[i].page = p;
    p->slots[i].slot = (uint8_t)i;
  }
  all_link(p);
  partial_link(p);
  page_count++;
  clean_pages++;
  publish();
  return p;
}

static void page_release(struct bpage *p) {
  if (p->partial)
    partial_unlink(p);
  all_unlink(p);
  pmm_free_page(pmm_virtual_to_physical((uint64_t)(uintptr_t)p->data));
  p->data = NULL;
  page_count--;
  clean_pages--;
  p->next = spare_head;
  spare_head = p;
  spare_count++;
}

static struct bentry *slot_take(struct bpage *p) {
  for (uint32_t i = 0; i < per_page; i++) {
    struct bentry *e = &p->slots[i];
    if (e->used)
      continue;
    e->used = true;
    p->used++;
    if (p->used == per_page)
      partial_unlink(p);
    return e;
  }
  return NULL;
}

static void slot_release(struct bentry *e) {
  struct bpage *p = e->page;
  e->used = false;
  e->dirty = false;
  e->dirty_next = NULL;
  p->used--;
  entry_count--;
  if (!p->partial)
    partial_link(p);
}

static void evict_entry(struct bentry *e) {
  hash_remove(e);
  lru_unlink(e);
  slot_release(e);
}

static void trim_spares(uint64_t keep) {
  while (spare_head && spare_count > keep) {
    struct bpage *p = spare_head;
    spare_head = p->next;
    spare_count--;
    kfree(p);
  }
}

static void release_all(void) {
  while (all_head) {
    struct bpage *p = all_head;
    all_head = p->all_next;
    pmm_free_page(pmm_virtual_to_physical((uint64_t)(uintptr_t)p->data));
    kfree(p);
  }
  trim_spares(0);
  kfree(buckets);
  buckets = NULL;
  hash_bits = 0;
  hash_retry_at = 0;
  lru_head = lru_tail = NULL;
  dirty_head = NULL;
  partial_head = NULL;
  entry_count = 0;
  dirty_count = 0;
  page_count = 0;
  clean_pages = 0;
  first_dirty_ms = 0;
  publish();
}

static uint64_t bcache_reclaim(uint64_t want_pages);

static uint64_t bcache_shrinker(uint64_t want_pages, void *ctx) {
  (void)ctx;
  return bcache_reclaim(want_pages ? want_pages : 1);
}

static bool setup(void) {
  if (ready)
    return true;
  uint32_t size = ext2_volume()->block_size;
  if (size < 1024 || size > PMM_PAGE_SIZE || PMM_PAGE_SIZE % size)
    return false;
  block_size = size;
  per_page = (uint32_t)(PMM_PAGE_SIZE / size);
  if (!buckets) {
    buckets = kcalloc((size_t)1 << BCACHE_HASH_MIN_BITS, sizeof(*buckets));
    if (!buckets)
      return false;
    hash_bits = BCACHE_HASH_MIN_BITS;
  }
  if (!run_buffer) {
    uint64_t run_phys = pmm_allocate_contiguous(BCACHE_RUN_BYTES / PMM_PAGE_SIZE);
    if (run_phys)
      run_buffer = (uint8_t *)pmm_physical_to_virtual(run_phys);
    else
      klog(KLOG_WARN, "ext2: buffer cache without write coalescing");
  }
  uint64_t limit = pmm_total_bytes() / 100u * BCACHE_DIRTY_PERCENT / block_size;
  if (limit < BCACHE_DIRTY_MIN)
    limit = BCACHE_DIRTY_MIN;
  if (limit > UINT32_MAX)
    limit = UINT32_MAX;
  dirty_limit = (uint32_t)limit;
  if (!hooks_registered) {
    hooks_registered = true;
    pmm_set_reclaim_hook(bcache_reclaim);
    (void)oom_reclaim_register(bcache_shrinker, NULL);
  }
  ready = true;
  klogf(KLOG_OK, "ext2: page cache on, block %u bytes, dirty limit %u KiB",
        block_size, (uint32_t)((uint64_t)dirty_limit * block_size / 1024u));
  return true;
}

static bool disk_io(bool write, uint32_t block, void *buffer, uint32_t count) {
  uint32_t spb = block_size / BLOCK_SECTOR_SIZE;
  uint32_t lba = ext2_volume()->partition_lba + block * spb;
  return write ? block_device_write_sectors(lba, buffer, count * spb)
               : block_device_read_sectors(lba, buffer, count * spb);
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

static void mark_clean(struct bentry *e) {
  e->dirty = false;
  e->dirty_next = NULL;
  if (--e->page->dirty == 0)
    clean_pages++;
}

static bool checkpoint_body(void) {
  struct bentry *e = dirty_sort(dirty_head);
  dirty_head = NULL;
  uint32_t max_run = run_buffer ? BCACHE_RUN_BYTES / block_size : 1;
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
      ok &= disk_io(true, e->block, entry_data(e), 1);
    } else {
      uint32_t k = 0;
      for (struct bentry *it = e; k < run; it = it->dirty_next, k++)
        memcpy(run_buffer + k * block_size, entry_data(it), block_size);
      ok &= disk_io(true, e->block, run_buffer, run);
    }
    struct bentry *next = last->dirty_next;
    for (uint32_t k = 0; k < run; k++) {
      struct bentry *it = e;
      e = e->dirty_next;
      mark_clean(it);
    }
    e = next;
    stat_runs++;
  }
  dirty_count = 0;
  first_dirty_ms = 0;
  stat_checkpoints++;
  publish();
  (void)block_device_flush();
  if (!ok)
    klog(KLOG_ERROR, "ext2: checkpoint write failed");
  return ok;
}

static bool checkpoint_locked(void) {
  if (!ready || !dirty_count)
    return true;
  if (device_matches())
    return checkpoint_body();
  return false;
}

static bool checkpoint_forced(void) {
  if (!ready || !dirty_count)
    return true;
  if (device_matches())
    return checkpoint_body();
  int32_t previous = block_device_find(block_device_name());
  int32_t bound = block_device_find(bound_device);
  if (bound < 0 || !block_device_select((uint32_t)bound)) {
    klogf(KLOG_ERROR, "ext2: cannot reach %s, %u dirty blocks lost", bound_device,
          dirty_count);
    return false;
  }
  bool ok = checkpoint_body();
  if (previous >= 0)
    (void)block_device_select((uint32_t)previous);
  return ok;
}

static uint64_t shrink_locked(uint64_t want) {
  uint64_t freed = 0;
  struct bpage *p = partial_head;
  while (p && freed < want) {
    struct bpage *next = p->next;
    if (!p->used) {
      page_release(p);
      freed++;
    }
    p = next;
  }
  struct bentry *e = lru_tail;
  while (e && freed < want) {
    struct bpage *page = e->page;
    struct bentry *prev = e->lru_prev;
    if (page->dirty) {
      e = prev;
      continue;
    }
    while (prev && prev->page == page)
      prev = prev->lru_prev;
    for (uint32_t i = 0; i < per_page; i++)
      if (page->slots[i].used)
        evict_entry(&page->slots[i]);
    page_release(page);
    freed++;
    e = prev;
  }
  if (freed)
    publish();
  return freed;
}

static uint64_t bcache_reclaim(uint64_t want_pages) {
  if (!mutex_trylock(&bcache_mutex))
    return 0;
  uint64_t freed = ready ? shrink_locked(want_pages) : 0;
  mutex_unlock(&bcache_mutex);
  return freed;
}

static struct bentry *clean_tail(void) {
  struct bentry *e = lru_tail;
  while (e && e->dirty)
    e = e->lru_prev;
  return e;
}

static struct bentry *take_entry(void) {
  if (!partial_head && pmm_cache_may_grow())
    (void)page_new();
  if (partial_head)
    return slot_take(partial_head);
  struct bentry *victim = clean_tail();
  if (!victim) {
    checkpoint_forced();
    victim = clean_tail();
  }
  if (!victim)
    return page_new() ? slot_take(partial_head) : NULL;
  struct bpage *page = victim->page;
  evict_entry(victim);
  return slot_take(page);
}

static struct bentry *insert(uint32_t block) {
  struct bentry *e = take_entry();
  if (!e)
    return NULL;
  e->block = block;
  e->dirty = false;
  e->dirty_next = NULL;
  hash_insert(e);
  lru_push_front(e);
  entry_count++;
  hash_grow();
  return e;
}

static void touch(struct bentry *e) {
  if (lru_head == e)
    return;
  lru_unlink(e);
  lru_push_front(e);
}

static void mark_dirty(struct bentry *e) {
  if (!e->dirty) {
    e->dirty = true;
    e->dirty_next = dirty_head;
    dirty_head = e;
    dirty_count++;
    if (e->page->dirty++ == 0) {
      clean_pages--;
      publish();
    }
    if (!first_dirty_ms)
      first_dirty_ms = timer_ticks();
  }
  if (dirty_count >= dirty_limit)
    checkpoint_locked();
}

bool ext2_bcache_read(uint32_t block, void *out) {
  MUTEX_SCOPE(&bcache_mutex);
  if (!setup())
    return disk_io(false, block, out, 1);
  struct bentry *e = lookup(block);
  if (e) {
    stat_hits++;
    touch(e);
    memcpy(out, entry_data(e), block_size);
    return true;
  }
  stat_misses++;
  e = insert(block);
  if (!e)
    return disk_io(false, block, out, 1);
  if (!disk_io(false, block, entry_data(e), 1)) {
    evict_entry(e);
    return false;
  }
  memcpy(out, entry_data(e), block_size);
  return true;
}

bool ext2_bcache_write(uint32_t block, const void *in, uint32_t count) {
  MUTEX_SCOPE(&bcache_mutex);
  if (!setup())
    return disk_io(true, block, (void *)in, count);
  const uint8_t *bytes = (const uint8_t *)in;
  for (uint32_t k = 0; k < count; k++) {
    struct bentry *e = lookup(block + k);
    if (!e)
      e = insert(block + k);
    else
      touch(e);
    if (!e) {
      if (!disk_io(true, block + k, (void *)(bytes + k * block_size), 1))
        return false;
      continue;
    }
    memcpy(entry_data(e), bytes + k * block_size, block_size);
    mark_dirty(e);
  }
  return true;
}

bool ext2_bcache_checkpoint(void) {
  MUTEX_SCOPE(&bcache_mutex);
  return checkpoint_forced();
}

void ext2_bcache_tick(void) {
  MUTEX_SCOPE(&bcache_mutex);
  if (!ready)
    return;
  if (dirty_count) {
    uint64_t age = timer_ticks() - first_dirty_ms;
    if (age >= EXT2_BCACHE_MAX_AGE_MS || dirty_count >= dirty_limit / 2)
      checkpoint_locked();
  }
  uint64_t target = pmm_cache_shrink_target();
  if (target)
    (void)shrink_locked(target);
  trim_spares(BCACHE_SPARE_KEEP);
}

void ext2_bcache_reset(bool write_back) {
  MUTEX_SCOPE(&bcache_mutex);
  if (!ready)
    return;
  if (write_back)
    checkpoint_forced();
  release_all();
  ready = false;
}

void ext2_bcache_stats(struct ext2_bcache_stats *out) {
  MUTEX_SCOPE(&bcache_mutex);
  out->capacity = entry_count;
  out->dirty = dirty_count;
  out->hits = stat_hits;
  out->misses = stat_misses;
  out->checkpoints = stat_checkpoints;
  out->runs = stat_runs;
}
