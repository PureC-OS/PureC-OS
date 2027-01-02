// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 */
#include <drivers/interrupts/timer.h>
#include <lib/string.h>
#include <mm/kmalloc.h>
#include <net/ethernet.h>
#include <net/neighbour.h>
#include <uapi/kernel/errno.h>

#define INITIAL_BUCKETS 16U

static void count(uint64_t *counter) {
  __atomic_fetch_add(counter, 1, __ATOMIC_RELAXED);
}

static uint32_t hash_key(const struct neigh_table *table,
                         const struct net_device *device, const void *key) {
  const uint8_t *bytes = key;
  uint32_t hash = 2166136261U ^ (uint32_t)(uintptr_t)device;
  for (uint32_t i = 0; i < table->key_len; i++)
    hash = (hash ^ bytes[i]) * 16777619U;
  return hash ^ (hash >> 15);
}

void neigh_table_init(struct neigh_table *table) {
  table->buckets = kzalloc(INITIAL_BUCKETS * sizeof(*table->buckets));
  table->bucket_count = table->buckets ? INITIAL_BUCKETS : 0;
}

static struct neighbour *find_locked(struct neigh_table *table,
                                     struct net_device *device, const void *key) {
  if (!table->bucket_count)
    return 0;
  uint32_t bucket = hash_key(table, device, key) % table->bucket_count;
  for (struct neighbour *n = table->buckets[bucket]; n; n = n->next)
    if (n->device == device && memcmp(n->key, key, table->key_len) == 0)
      return n;
  return 0;
}

static struct neighbour *create_locked(struct neigh_table *table,
                                       struct net_device *device, const void *key,
                                       struct neighbour *fresh) {
  if (!fresh || !table->bucket_count)
    return 0;
  uint32_t bucket = hash_key(table, device, key) % table->bucket_count;
  fresh->table = table;
  fresh->device = device;
  memcpy(fresh->key, key, table->key_len);
  fresh->state = NUD_NONE;
  fresh->updated_ms = fresh->used_ms = timer_ticks();
  fresh->next = table->buckets[bucket];
  table->buckets[bucket] = fresh;
  table->entries++;
  count(&table->stats.allocs);
  return fresh;
}

static void destination_for(struct net_device *device, const struct neighbour *n,
                            uint8_t out[6]) {
  if (netif_is_loopback(device))
    memcpy(out, device->mac, 6);
  else
    memcpy(out, n->ha, 6);
}

static bool transmit(struct net_device *device, struct net_buffer *buffer,
                     uint16_t protocol, const uint8_t *ha) {
  if (!eth_header(buffer, device, protocol, ha)) {
    net_buffer_release(buffer);
    return false;
  }
  return dev_queue_xmit(buffer);
}

static void queue_pending(struct neigh_table *table, struct neighbour *n,
                          struct net_buffer *buffer) {
  while (n->pending.head &&
         n->pending.bytes + buffer->length > table->queue_bytes) {
    net_buffer_release(net_buffer_queue_pop(&n->pending));
    count(&table->stats.unresolved_discards);
  }
  net_buffer_queue_push(&n->pending, buffer);
}

static bool noarp_device(const struct net_device *device) {
  return netif_is_loopback(device) || (device->flags & IFF_NOARP);
}

int32_t neigh_output(struct neigh_table *table, struct net_device *device,
                     const void *key, struct net_buffer *buffer) {
  count(&table->stats.lookups);
  if (noarp_device(device)) {
    uint8_t ha[6];
    if (netif_is_loopback(device))
      memcpy(ha, device->mac, 6);
    else
      memcpy(ha, device->broadcast, 6);
    return transmit(device, buffer, table->protocol, ha) ? 0 : -KERR_NOBUFS;
  }
  struct neighbour *fresh = kzalloc(sizeof(*fresh));
  uint64_t now = timer_ticks();
  uint64_t flags = spin_lock_irqsave(&table->lock);
  struct neighbour *n = find_locked(table, device, key);
  if (!n) {
    n = create_locked(table, device, key, fresh);
    fresh = 0;
  }
  if (!n) {
    spin_unlock_irqrestore(&table->lock, flags);
    kfree(fresh);
    net_buffer_release(buffer);
    count(&table->stats.unresolved_discards);
    return -KERR_NOBUFS;
  }
  n->used_ms = now;
  if (n->state & NUD_VALID) {
    uint8_t ha[6];
    destination_for(device, n, ha);
    if (n->state == NUD_STALE) {
      n->state = NUD_DELAY;
      n->next_probe_ms = now + table->delay_probe_ms;
    }
    spin_unlock_irqrestore(&table->lock, flags);
    kfree(fresh);
    count(&table->stats.hits);
    return transmit(device, buffer, table->protocol, ha) ? 0 : -KERR_NOBUFS;
  }
  bool solicit = false;
  if (n->state == NUD_NONE || n->state == NUD_FAILED) {
    n->state = NUD_INCOMPLETE;
    n->probes = 1;
    n->next_probe_ms = now + table->retrans_ms;
    n->updated_ms = now;
    solicit = true;
  }
  queue_pending(table, n, buffer);
  uint8_t key_copy[NEIGH_KEY_MAX];
  memcpy(key_copy, n->key, table->key_len);
  spin_unlock_irqrestore(&table->lock, flags);
  kfree(fresh);
  if (solicit) {
    count(&table->stats.solicits);
    table->solicit(device, key_copy, 0, 0);
  }
  return 0;
}

int32_t neigh_update(struct neigh_table *table, struct net_device *device,
                     const void *key, const uint8_t *ha, uint8_t state,
                     uint32_t update_flags) {
  struct neighbour *fresh =
      (update_flags & NEIGH_UPDATE_F_CREATE) ? kzalloc(sizeof(*fresh)) : 0;
  uint64_t now = timer_ticks();
  uint64_t flags = spin_lock_irqsave(&table->lock);
  struct neighbour *n = find_locked(table, device, key);
  if (!n && (update_flags & NEIGH_UPDATE_F_CREATE)) {
    n = create_locked(table, device, key, fresh);
    fresh = 0;
  }
  if (!n) {
    spin_unlock_irqrestore(&table->lock, flags);
    kfree(fresh);
    return -KERR_NOENT;
  }
  if ((n->state & NUD_PERMANENT) && !(update_flags & NEIGH_UPDATE_F_ADMIN)) {
    spin_unlock_irqrestore(&table->lock, flags);
    kfree(fresh);
    return 0;
  }
  bool valid = (n->state & NUD_VALID) != 0;
  bool changed = ha && memcmp(n->ha, ha, 6) != 0;
  if (changed && valid && !(update_flags & NEIGH_UPDATE_F_OVERRIDE) &&
      state != NUD_REACHABLE) {
    spin_unlock_irqrestore(&table->lock, flags);
    kfree(fresh);
    return 0;
  }
  if (ha)
    memcpy(n->ha, ha, 6);
  if (state == NUD_STALE && valid && !changed)
    state = n->state;
  n->state = state;
  n->updated_ms = now;
  n->probes = 0;
  if (state & NUD_CONNECTED)
    n->confirmed_ms = now;
  count(&table->stats.updates);
  struct net_buffer *pending = 0;
  if (state & NUD_VALID) {
    pending = n->pending.head;
    n->pending.head = n->pending.tail = 0;
    n->pending.footprint = n->pending.count = n->pending.bytes = 0;
  }
  uint8_t destination[6];
  destination_for(device, n, destination);
  spin_unlock_irqrestore(&table->lock, flags);
  kfree(fresh);
  while (pending) {
    struct net_buffer *next = pending->next;
    pending->next = 0;
    (void)transmit(device, pending, table->protocol, destination);
    pending = next;
  }
  return 0;
}

bool neigh_lookup_ha(struct neigh_table *table, struct net_device *device,
                     const void *key, uint8_t ha[6], uint8_t *state) {
  uint64_t flags = spin_lock_irqsave(&table->lock);
  struct neighbour *n = find_locked(table, device, key);
  bool found = n && (n->state & NUD_VALID);
  if (n && state)
    *state = n->state;
  if (found && ha)
    memcpy(ha, n->ha, 6);
  spin_unlock_irqrestore(&table->lock, flags);
  return found;
}

bool neigh_exists(struct neigh_table *table, struct net_device *device,
                  const void *key) {
  uint64_t flags = spin_lock_irqsave(&table->lock);
  bool found = find_locked(table, device, key) != 0;
  spin_unlock_irqrestore(&table->lock, flags);
  return found;
}

void neigh_confirm(struct neigh_table *table, struct net_device *device,
                   const void *key) {
  uint64_t now = timer_ticks();
  uint64_t flags = spin_lock_irqsave(&table->lock);
  struct neighbour *n = find_locked(table, device, key);
  if (n && (n->state & (NUD_REACHABLE | NUD_STALE | NUD_DELAY | NUD_PROBE))) {
    n->state = NUD_REACHABLE;
    n->confirmed_ms = now;
    n->probes = 0;
  }
  spin_unlock_irqrestore(&table->lock, flags);
}

static void unlink_locked(struct neigh_table *table, struct neighbour *victim) {
  uint32_t bucket = hash_key(table, victim->device, victim->key) % table->bucket_count;
  for (struct neighbour **link = &table->buckets[bucket]; *link;
       link = &(*link)->next) {
    if (*link != victim)
      continue;
    *link = victim->next;
    table->entries--;
    count(&table->stats.destroys);
    return;
  }
}

static void free_neighbour(struct neighbour *n) {
  net_buffer_queue_clear(&n->pending);
  kfree(n);
}

int32_t neigh_delete(struct neigh_table *table, struct net_device *device,
                     const void *key) {
  uint64_t flags = spin_lock_irqsave(&table->lock);
  struct neighbour *n = find_locked(table, device, key);
  if (n)
    unlink_locked(table, n);
  spin_unlock_irqrestore(&table->lock, flags);
  if (!n)
    return -KERR_NOENT;
  free_neighbour(n);
  return 0;
}

void neigh_flush_device(struct neigh_table *table, struct net_device *device) {
  struct neighbour *dead = 0;
  uint64_t flags = spin_lock_irqsave(&table->lock);
  for (uint32_t b = 0; b < table->bucket_count; b++) {
    struct neighbour **link = &table->buckets[b];
    while (*link) {
      struct neighbour *n = *link;
      if (n->device != device || (n->state & NUD_PERMANENT)) {
        link = &n->next;
        continue;
      }
      *link = n->next;
      table->entries--;
      n->work_next = dead;
      dead = n;
    }
  }
  spin_unlock_irqrestore(&table->lock, flags);
  while (dead) {
    struct neighbour *next = dead->work_next;
    free_neighbour(dead);
    dead = next;
  }
}

static void grow(struct neigh_table *table) {
  uint32_t wanted = table->bucket_count * 2U;
  if (table->entries <= table->bucket_count * 2U || wanted > (1U << 20))
    return;
  struct neighbour **fresh = kzalloc(wanted * sizeof(*fresh));
  if (!fresh)
    return;
  uint64_t flags = spin_lock_irqsave(&table->lock);
  struct neighbour **old = table->buckets;
  uint32_t old_count = table->bucket_count;
  table->buckets = fresh;
  table->bucket_count = wanted;
  for (uint32_t b = 0; b < old_count; b++) {
    struct neighbour *n = old[b];
    while (n) {
      struct neighbour *next = n->next;
      uint32_t bucket = hash_key(table, n->device, n->key) % wanted;
      n->next = fresh[bucket];
      fresh[bucket] = n;
      n = next;
    }
  }
  spin_unlock_irqrestore(&table->lock, flags);
  kfree(old);
}

struct probe_work {
  struct net_device *device;
  uint8_t key[NEIGH_KEY_MAX];
  uint8_t ha[6];
  bool unicast;
};

void neigh_periodic(struct neigh_table *table, uint64_t now) {
  grow(table);
  struct neighbour *dead = 0;
  struct net_buffer *failed = 0;
  struct probe_work *work = 0;
  uint32_t work_count = 0, work_capacity = 0;
  uint64_t flags = spin_lock_irqsave(&table->lock);
  for (uint32_t b = 0; b < table->bucket_count; b++) {
    struct neighbour **link = &table->buckets[b];
    while (*link) {
      if (work_count == work_capacity) {
        uint32_t capacity = work_capacity ? work_capacity * 2U : 8U;
        spin_unlock_irqrestore(&table->lock, flags);
        struct probe_work *grown = krealloc(work, capacity * sizeof(*work));
        flags = spin_lock_irqsave(&table->lock);
        if (!grown)
          goto unlock;
        work = grown;
        work_capacity = capacity;
        link = &table->buckets[b];
        continue;
      }
      struct neighbour *n = *link;
      bool probe = false, unicast = false;
      switch (n->state) {
      case NUD_INCOMPLETE:
        if (now < n->next_probe_ms)
          break;
        if (n->probes >= table->mcast_probes) {
          n->state = NUD_FAILED;
          n->updated_ms = now;
          count(&table->stats.res_failed);
          struct net_buffer *q = n->pending.head;
          n->pending.head = n->pending.tail = 0;
          n->pending.footprint = n->pending.count = n->pending.bytes = 0;
          while (q) {
            struct net_buffer *next = q->next;
            q->next = failed;
            failed = q;
            q = next;
          }
          break;
        }
        n->probes++;
        n->next_probe_ms = now + table->retrans_ms;
        probe = true;
        break;
      case NUD_REACHABLE:
        if (now - n->confirmed_ms >= table->reachable_ms) {
          n->state = NUD_STALE;
          n->updated_ms = now;
        }
        break;
      case NUD_DELAY:
        if (now - n->confirmed_ms < table->delay_probe_ms) {
          n->state = NUD_REACHABLE;
          break;
        }
        if (now >= n->next_probe_ms) {
          n->state = NUD_PROBE;
          n->probes = 1;
          n->next_probe_ms = now + table->retrans_ms;
          probe = unicast = true;
        }
        break;
      case NUD_PROBE:
        if (now < n->next_probe_ms)
          break;
        if (n->probes >= table->ucast_probes) {
          n->state = NUD_FAILED;
          n->updated_ms = now;
          count(&table->stats.res_failed);
          break;
        }
        n->probes++;
        n->next_probe_ms = now + table->retrans_ms;
        probe = unicast = true;
        break;
      default:
        break;
      }
      if ((n->state == NUD_STALE || n->state == NUD_FAILED) &&
          now - n->used_ms >= table->gc_stale_ms &&
          now - n->updated_ms >= table->gc_stale_ms) {
        *link = n->next;
        table->entries--;
        count(&table->stats.destroys);
        n->work_next = dead;
        dead = n;
        continue;
      }
      if (probe) {
        struct probe_work *w = &work[work_count++];
        w->device = n->device;
        memcpy(w->key, n->key, table->key_len);
        memcpy(w->ha, n->ha, 6);
        w->unicast = unicast;
      }
      link = &n->next;
    }
  }
unlock:
  spin_unlock_irqrestore(&table->lock, flags);
  for (uint32_t i = 0; i < work_count; i++) {
    count(&table->stats.solicits);
    table->solicit(work[i].device, work[i].key, work[i].unicast ? work[i].ha : 0,
                   0);
  }
  kfree(work);
  while (failed) {
    struct net_buffer *next = failed->next;
    failed->next = 0;
    if (table->error_report)
      table->error_report(failed);
    net_buffer_release(failed);
    failed = next;
  }
  while (dead) {
    struct neighbour *next = dead->work_next;
    free_neighbour(dead);
    dead = next;
  }
}

uint32_t neigh_count(struct neigh_table *table) {
  return __atomic_load_n(&table->entries, __ATOMIC_RELAXED);
}

uint32_t neigh_snapshot(struct neigh_table *table, struct neigh_snapshot **out) {
  *out = 0;
  uint32_t capacity = neigh_count(table) + 8U;
  struct neigh_snapshot *list = kmalloc(capacity * sizeof(*list));
  if (!list)
    return 0;
  uint64_t now = timer_ticks();
  uint32_t total = 0;
  uint64_t flags = spin_lock_irqsave(&table->lock);
  for (uint32_t b = 0; b < table->bucket_count; b++)
    for (struct neighbour *n = table->buckets[b]; n && total < capacity; n = n->next) {
      struct neigh_snapshot *s = &list[total++];
      s->device = n->device;
      memcpy(s->key, n->key, NEIGH_KEY_MAX);
      memcpy(s->ha, n->ha, 6);
      s->state = n->state;
      s->age_ms = now - n->updated_ms;
    }
  spin_unlock_irqrestore(&table->lock, flags);
  *out = list;
  return total;
}
