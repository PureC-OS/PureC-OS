// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>

struct stack_record;

struct alloc_track {
  struct stack_record *allocated;
  struct stack_record *freed;
  uint32_t allocated_ms;
  uint32_t freed_ms;
  uint32_t allocated_pid;
  uint32_t freed_pid;
  uint32_t requested;
  uint32_t state;
};

struct alloc_layout {
  uint32_t left;
  uint32_t size;
  uint32_t track;
  uint32_t link;
};

enum alloc_fault_kind {
  ALLOC_OK,
  ALLOC_DOUBLE_FREE,
  ALLOC_TRACK_DAMAGED,
  ALLOC_WRITE_BEFORE,
  ALLOC_WRITE_PAST,
  ALLOC_WRITE_AFTER_FREE
};

struct alloc_fault {
  enum alloc_fault_kind kind;
  int64_t offset;
  uint64_t bytes;
  uint8_t found;
  struct alloc_track track;
};

#ifdef CONFIG_DEBUG_ALLOC
void debug_alloc_init(void);
bool debug_alloc_enabled(void);
uint64_t debug_alloc_layout(struct alloc_layout *layout, uint64_t size,
                            uint64_t align);
struct stack_record *debug_alloc_stack(void);
void debug_alloc_prepare(const struct alloc_layout *layout, void *base);
bool debug_alloc_verify(const struct alloc_layout *layout, void *base,
                        struct alloc_fault *fault);
bool debug_alloc_take(const struct alloc_layout *layout, void *base,
                      uint64_t requested, struct stack_record *stack,
                      struct alloc_fault *fault);
bool debug_alloc_give(const struct alloc_layout *layout, void *base,
                      struct stack_record *stack, struct alloc_fault *fault);
void debug_alloc_forget(const struct alloc_layout *layout, void *base);
void debug_alloc_repair(const struct alloc_layout *layout, void *base);
uint64_t debug_alloc_requested(const struct alloc_layout *layout,
                               const void *base);
uint64_t debug_alloc_large_tail(void);
void debug_alloc_large_take(struct alloc_track *track, void *data,
                            uint64_t size, uint64_t room);
void debug_alloc_large_give(struct alloc_track *track, void *data,
                            uint64_t size, uint64_t room);
void debug_alloc_report(const char *cache, const void *object, uint64_t size,
                        const struct alloc_fault *fault);
void debug_alloc_bad_pointer(const char *what, const char *cache,
                             const void *pointer);
void debug_alloc_describe(const struct alloc_track *track);
#else
static inline void debug_alloc_init(void) {}
static inline bool debug_alloc_enabled(void) { return false; }
static inline uint64_t debug_alloc_layout(struct alloc_layout *layout,
                                          uint64_t size, uint64_t align) {
  size = (size + align - 1) & ~(align - 1);
  layout->left = 0;
  layout->size = (uint32_t)size;
  layout->track = 0;
  layout->link = 0;
  return size;
}
static inline struct stack_record *debug_alloc_stack(void) { return 0; }
static inline void debug_alloc_prepare(const struct alloc_layout *layout,
                                       void *base) {
  (void)layout;
  (void)base;
}
static inline bool debug_alloc_verify(const struct alloc_layout *layout,
                                      void *base, struct alloc_fault *fault) {
  (void)layout;
  (void)base;
  (void)fault;
  return true;
}
static inline bool debug_alloc_take(const struct alloc_layout *layout,
                                    void *base, uint64_t requested,
                                    struct stack_record *stack,
                                    struct alloc_fault *fault) {
  (void)layout;
  (void)base;
  (void)requested;
  (void)stack;
  (void)fault;
  return true;
}
static inline bool debug_alloc_give(const struct alloc_layout *layout,
                                    void *base, struct stack_record *stack,
                                    struct alloc_fault *fault) {
  (void)layout;
  (void)base;
  (void)stack;
  (void)fault;
  return true;
}
static inline void debug_alloc_forget(const struct alloc_layout *layout,
                                      void *base) {
  (void)layout;
  (void)base;
}
static inline void debug_alloc_repair(const struct alloc_layout *layout,
                                      void *base) {
  (void)layout;
  (void)base;
}
static inline uint64_t debug_alloc_requested(const struct alloc_layout *layout,
                                             const void *base) {
  (void)base;
  return layout->size;
}
static inline uint64_t debug_alloc_large_tail(void) { return 0; }
static inline void debug_alloc_large_take(struct alloc_track *track, void *data,
                                          uint64_t size, uint64_t room) {
  (void)track;
  (void)data;
  (void)size;
  (void)room;
}
static inline void debug_alloc_large_give(struct alloc_track *track, void *data,
                                          uint64_t size, uint64_t room) {
  (void)track;
  (void)data;
  (void)size;
  (void)room;
}
static inline void debug_alloc_report(const char *cache, const void *object,
                                      uint64_t size,
                                      const struct alloc_fault *fault) {
  (void)cache;
  (void)object;
  (void)size;
  (void)fault;
}
static inline void debug_alloc_bad_pointer(const char *what, const char *cache,
                                           const void *pointer) {
  (void)what;
  (void)cache;
  (void)pointer;
}
static inline void debug_alloc_describe(const struct alloc_track *track) {
  (void)track;
}
#endif
