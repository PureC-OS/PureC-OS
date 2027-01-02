#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "spinlock.h"

#define WAIT_FOREVER UINT64_MAX

struct wait_queue;

struct wait_entry {
  struct wait_entry *prev;
  struct wait_entry *next;
  struct wait_queue *queue;
  struct wait_queue *home;
  struct wait_entry *owner;
  struct wait_entry *chain;
  int32_t tid;
  bool woken;
};

struct wait_queue {
  spinlock_t lock;
  struct wait_entry *head;
  struct wait_entry *tail;
  uint64_t wakes;
  uint32_t homes;
};

#define WAIT_QUEUE_INIT {SPINLOCK_INIT, 0, 0, 0, 0}

struct wait_set {
  struct wait_entry owner;
  struct wait_entry *entries;
  struct wait_entry *last;
  struct wait_entry *cursor;
  uint64_t wake_tick;
  uint32_t depth;
  bool degraded;
};

void wait_queue_init(struct wait_queue *queue);
void wait_entry_init(struct wait_entry *entry);
void wait_queue_add(struct wait_queue *queue, struct wait_entry *entry);
void wait_queue_add_locked(struct wait_queue *queue, struct wait_entry *entry);
void wait_queue_add_head_locked(struct wait_queue *queue, struct wait_entry *entry);
void wait_queue_remove(struct wait_queue *queue, struct wait_entry *entry);
void wait_queue_remove_locked(struct wait_queue *queue, struct wait_entry *entry);
bool wait_queue_referenced(struct wait_queue *queue);
bool wait_entry_woken(const struct wait_entry *entry);
bool wait_entry_block(struct wait_entry *entry, uint64_t deadline);
uint32_t wait_queue_wake_one(struct wait_queue *queue);
uint32_t wait_queue_wake_all(struct wait_queue *queue);
uint32_t wait_queue_wake_one_locked(struct wait_queue *queue);
uint32_t wait_queue_wake_all_locked(struct wait_queue *queue);
uint64_t wait_queue_wakes(const struct wait_queue *queue);
bool wait_can_block(void);
uint64_t wait_deadline(uint64_t milliseconds);
bool wait_deadline_passed(uint64_t deadline);
void wait_set_init(struct wait_set *set);
void wait_set_begin(struct wait_set *set);
void wait_set_add(struct wait_set *set, struct wait_queue *queue);
void wait_set_wake_at(struct wait_set *set, uint64_t tick);
bool wait_set_block(struct wait_set *set, uint64_t deadline);
void wait_set_destroy(struct wait_set *set);