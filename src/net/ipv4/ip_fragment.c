// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 */
#include <drivers/interrupts/timer.h>
#include <kernel/sync/spinlock.h>
#include <lib/string.h>
#include <mm/kmalloc.h>
#include <net/checksum.h>
#include <net/debug.h>
#include <net/icmp.h>
#include <net/ip.h>
#include <net/net.h>

#define FRAG_TIMEOUT_MS 30000ULL
#define FRAG_HIGH_THRESH (4U * 1024U * 1024U)

struct frag_piece {
  struct frag_piece *next;
  struct net_buffer *buffer;
  uint32_t offset;
  uint32_t length;
};

struct frag_queue {
  struct frag_queue *next;
  uint32_t source;
  uint32_t destination;
  uint16_t id;
  uint8_t protocol;
  bool have_last;
  bool have_first;
  uint32_t total;
  uint32_t received;
  uint32_t memory;
  uint64_t expires_ms;
  struct frag_piece *pieces;
  struct net_buffer *first;
};

static spinlock_t frag_lock = SPINLOCK_INIT;
static struct frag_queue *queues;
static uint32_t frag_memory;

uint32_t ip_frag_memory(void) { return __atomic_load_n(&frag_memory, __ATOMIC_RELAXED); }

static void destroy_queue(struct frag_queue *q) {
  while (q->pieces) {
    struct frag_piece *p = q->pieces;
    q->pieces = p->next;
    net_buffer_release(p->buffer);
    kfree(p);
  }
  kfree(q);
}

static void unlink_locked(struct frag_queue *victim) {
  for (struct frag_queue **link = &queues; *link; link = &(*link)->next)
    if (*link == victim) {
      *link = victim->next;
      frag_memory -= victim->memory;
      return;
    }
}

static struct frag_queue *evict_oldest_locked(void) {
  struct frag_queue *oldest = queues;
  for (struct frag_queue *q = queues; q; q = q->next)
    if (q->expires_ms < oldest->expires_ms)
      oldest = q;
  if (oldest)
    unlink_locked(oldest);
  return oldest;
}

static struct net_buffer *assemble(struct frag_queue *q) {
  struct net_buffer *head = q->first;
  uint16_t header_length = IPCB(head)->header_length;
  struct net_buffer *whole = net_buffer_alloc(header_length + q->total);
  if (!whole)
    return 0;
  uint8_t *out = net_buffer_append(whole, header_length + q->total);
  memcpy(out, head->network_header, header_length);
  for (struct frag_piece *p = q->pieces; p; p = p->next)
    memcpy(out + header_length + p->offset,
           p->buffer->network_header + IPCB(p->buffer)->header_length, p->length);
  net_write_be16(out + 2, (uint16_t)(header_length + q->total));
  net_write_be16(out + 6, 0);
  net_write_be16(out + 10, 0);
  net_write_be16(out + 10, ip_compute_csum(out, header_length));
  whole->device = head->device;
  whole->pkt_type = head->pkt_type;
  whole->network_header = whole->data;
  memcpy(whole->cb, head->cb, sizeof(whole->cb));
  struct ip_cb *cb = IPCB(whole);
  cb->total_length = (uint16_t)(header_length + q->total);
  return whole;
}

struct net_buffer *ip_defrag(struct net_buffer *buffer) {
  struct ip_cb *cb = IPCB(buffer);
  const uint8_t *header = buffer->network_header;
  uint16_t fragment = net_read_be16(header + 6);
  uint32_t offset = (uint32_t)(fragment & IP_OFFSET) * 8U;
  uint32_t length = cb->total_length - cb->header_length;
  bool more = (fragment & IP_MF) != 0;
  if ((more && (length % 8U)) || offset + length > IP_MAX_PACKET - cb->header_length ||
      (!length && more)) {
    NET_INC(ip_statistics, ReasmFails);
    net_buffer_release(buffer);
    return 0;
  }
  struct frag_piece *piece = kmalloc(sizeof(*piece));
  struct frag_queue *fresh = kzalloc(sizeof(*fresh));
  struct frag_queue *dead = 0;
  struct net_buffer *result = 0;
  uint64_t now = timer_ticks();
  uint64_t irq = spin_lock_irqsave(&frag_lock);
  struct frag_queue *q = queues;
  while (q && !(q->source == cb->source && q->destination == cb->destination &&
                q->id == net_read_be16(header + 4) && q->protocol == cb->protocol))
    q = q->next;
  if (!q && fresh) {
    q = fresh;
    fresh = 0;
    q->source = cb->source;
    q->destination = cb->destination;
    q->id = net_read_be16(header + 4);
    q->protocol = cb->protocol;
    q->expires_ms = now + FRAG_TIMEOUT_MS;
    q->next = queues;
    queues = q;
  }
  if (!q || !piece)
    goto fail_locked;
  uint32_t end = offset + length;
  if (!more) {
    if (q->have_last && q->total != end)
      goto discard_locked;
    q->have_last = true;
    q->total = end;
  } else if (q->have_last && end > q->total) {
    goto discard_locked;
  }
  struct frag_piece **link = &q->pieces;
  while (*link && (*link)->offset < offset)
    link = &(*link)->next;
  if (*link && (*link)->offset == offset && (*link)->length == length) {
    spin_unlock_irqrestore(&frag_lock, irq);
    kfree(piece);
    kfree(fresh);
    net_buffer_release(buffer);
    return 0;
  }
  struct frag_piece *before = 0;
  for (struct frag_piece *p = q->pieces; p && p != *link; p = p->next)
    before = p;
  if ((before && before->offset + before->length > offset) ||
      (*link && end > (*link)->offset))
    goto discard_locked;
  piece->buffer = buffer;
  piece->offset = offset;
  piece->length = length;
  piece->next = *link;
  *link = piece;
  piece = 0;
  buffer = 0;
  q->received += length;
  uint32_t weight = net_buffer_footprint((*link)->buffer);
  q->memory += weight;
  frag_memory += weight;
  if (!offset) {
    q->have_first = true;
    q->first = (*link)->buffer;
  }
  if (q->have_first && q->have_last && q->received == q->total) {
    unlink_locked(q);
    spin_unlock_irqrestore(&frag_lock, irq);
    kfree(fresh);
    result = assemble(q);
    if (result)
      NET_INC(ip_statistics, ReasmOKs);
    else
      NET_INC(ip_statistics, ReasmFails);
    destroy_queue(q);
    return result;
  }
  while (frag_memory > FRAG_HIGH_THRESH && queues) {
    struct frag_queue *victim = evict_oldest_locked();
    victim->next = dead;
    dead = victim;
    NET_INC(ip_statistics, ReasmFails);
  }
  spin_unlock_irqrestore(&frag_lock, irq);
  kfree(fresh);
  while (dead) {
    struct frag_queue *next = dead->next;
    destroy_queue(dead);
    dead = next;
  }
  return 0;
discard_locked:
  unlink_locked(q);
  q->next = 0;
  dead = q;
fail_locked:
  spin_unlock_irqrestore(&frag_lock, irq);
  NET_INC(ip_statistics, ReasmFails);
  kfree(piece);
  kfree(fresh);
  net_buffer_release(buffer);
  if (dead)
    destroy_queue(dead);
  return 0;
}

static void frag_expire(uint64_t now) {
  struct frag_queue *expired = 0;
  uint64_t irq = spin_lock_irqsave(&frag_lock);
  struct frag_queue **link = &queues;
  while (*link) {
    struct frag_queue *q = *link;
    if (q->expires_ms > now) {
      link = &q->next;
      continue;
    }
    *link = q->next;
    frag_memory -= q->memory;
    q->next = expired;
    expired = q;
  }
  spin_unlock_irqrestore(&frag_lock, irq);
  while (expired) {
    struct frag_queue *next = expired->next;
    NET_INC(ip_statistics, ReasmTimeout);
    NET_INC(ip_statistics, ReasmFails);
    if (expired->have_first && expired->first)
      icmp_send(expired->first, ICMP_TIME_EXCEEDED, ICMP_EXC_FRAGTIME, 0);
    destroy_queue(expired);
    expired = next;
  }
}

static struct net_periodic frag_periodic = {.name = "ipfrag", .run = frag_expire,
                                            .period_ms = 1000};

void ip_frag_init(void) { net_register_periodic(&frag_periodic); }
