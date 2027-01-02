// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 */
#include <mm/kmalloc.h>
#include <kernel/klog.h>
#include "../lib/string.h"
#include <mm/pmm.h>
#include <mm/slab.h>
#include <mm/debug_alloc.h>
#include <stdint.h>

#define KMALLOC_CLASSES 12
#define KMALLOC_MAX_SMALL 8192ULL
#define KMALLOC_LARGE_HEADER 64ULL
#define KMALLOC_MAX_LARGE (1ULL << 40)

struct kmalloc_large {
  struct kmem_head head;
  uint64_t size;
  struct alloc_track track;
};

_Static_assert(sizeof(struct kmalloc_large) <= KMALLOC_LARGE_HEADER,
               "large block header does not fit");

static uint64_t large_room(const struct kmem_head *head) {
  return head->pages * PMM_PAGE_SIZE - KMALLOC_LARGE_HEADER;
}

static const uint64_t class_sizes[KMALLOC_CLASSES] = {
    16, 32, 64, 96, 128, 192, 256, 512, 1024, 2048, 4096, 8192};
static const char *const class_names[KMALLOC_CLASSES] = {
    "kmalloc-16",  "kmalloc-32",  "kmalloc-64",   "kmalloc-96",
    "kmalloc-128", "kmalloc-192", "kmalloc-256",  "kmalloc-512",
    "kmalloc-1k",  "kmalloc-2k",  "kmalloc-4k",   "kmalloc-8k"};
static struct kmem_cache *class_caches[KMALLOC_CLASSES];
static bool ready;

bool kmalloc_init(void) {
  if (ready)
    return true;
  if (!kmem_init())
    return false;
  for (int index = 0; index < KMALLOC_CLASSES; index++) {
    class_caches[index] =
        kmem_cache_create(class_names[index], class_sizes[index], 16, 0);
    if (!class_caches[index]) {
      klogf(KLOG_ERROR, "kmalloc: cache %s unavailable", class_names[index]);
      return false;
    }
  }
  ready = true;
  return true;
}

static uint32_t class_index(size_t size) {
  if (size <= 16)
    return 0;
  uint32_t order = 64 - (uint32_t)__builtin_clzll((uint64_t)size - 1);
  if (order <= 6)
    return order - 4;
  if (order == 7)
    return size <= 96 ? 3 : 4;
  if (order == 8)
    return size <= 192 ? 5 : 6;
  return order - 2;
}

void *kmalloc(size_t size) {
  if (!ready)
    return NULL;
  if (size <= KMALLOC_MAX_SMALL)
    return kmem_cache_alloc_sized(class_caches[class_index(size)], size);
  if (size > KMALLOC_MAX_LARGE)
    return NULL;
  uint64_t pages =
      ((uint64_t)size + KMALLOC_LARGE_HEADER + debug_alloc_large_tail() +
       PMM_PAGE_SIZE - 1) /
      PMM_PAGE_SIZE;
  struct kmalloc_large *block = kmem_pages_alloc(pages, PAGE_KMALLOC);
  if (!block)
    return NULL;
  block->head.magic = KMEM_MAGIC_LARGE;
  block->head.pages = pages;
  block->size = size;
  void *data = (uint8_t *)block + KMALLOC_LARGE_HEADER;
  debug_alloc_large_take(&block->track, data, size, large_room(&block->head));
  return data;
}

void *kzalloc(size_t size) {
  void *pointer = kmalloc(size);
  if (pointer)
    memset(pointer, 0, size);
  return pointer;
}

void *kcalloc(size_t count, size_t size) {
  size_t total;
  if (__builtin_mul_overflow(count, size, &total))
    return NULL;
  return kzalloc(total);
}

void kfree(void *pointer) {
  if (!pointer)
    return;
  struct kmem_head *head = kmem_head_of(pointer);
  if (!head) {
    klogf(KLOG_ERROR, "kfree: pointer 0x%llx is not kernel heap memory",
          (unsigned long long)(uintptr_t)pointer);
    debug_alloc_bad_pointer("free of a pointer outside the heap", NULL, pointer);
    return;
  }
  if (head->magic == KMEM_MAGIC_SLAB) {
    kmem_slab_free(head, pointer);
    return;
  }
  if (head->magic == KMEM_MAGIC_LARGE) {
    if ((uint8_t *)pointer != (uint8_t *)head + KMALLOC_LARGE_HEADER) {
      klogf(KLOG_ERROR, "kfree: bad large block pointer 0x%llx",
            (unsigned long long)(uintptr_t)pointer);
      debug_alloc_bad_pointer("free inside a large block", NULL, pointer);
      return;
    }
    struct kmalloc_large *block = (struct kmalloc_large *)head;
    debug_alloc_large_give(&block->track, pointer, block->size,
                           large_room(head));
    uint64_t pages = head->pages;
    head->magic = KMEM_MAGIC_DEAD;
    kmem_pages_free(head, pages);
    return;
  }
  if (head->magic == KMEM_MAGIC_DEAD) {
    klogf(KLOG_ERROR, "kfree: double free of 0x%llx",
          (unsigned long long)(uintptr_t)pointer);
    return;
  }
  klogf(KLOG_ERROR, "kfree: pointer 0x%llx has no allocator header",
        (unsigned long long)(uintptr_t)pointer);
}

size_t ksize(const void *pointer) {
  if (!pointer)
    return 0;
  struct kmem_head *head = kmem_head_of(pointer);
  if (!head)
    return 0;
  if (head->magic == KMEM_MAGIC_SLAB)
    return kmem_slab_object_size(head, pointer);
  if (head->magic == KMEM_MAGIC_LARGE)
    return debug_alloc_enabled() ? ((const struct kmalloc_large *)head)->size
                                 : large_room(head);
  return 0;
}

bool kmalloc_describe(const void *pointer) {
  struct kmem_head *head = kmem_head_of(pointer);
  if (!head || head->magic != KMEM_MAGIC_LARGE)
    return false;
  const struct kmalloc_large *block = (const struct kmalloc_large *)head;
  klogf(KLOG_INFO, "  large block at 0x%llx, size %llu, %llu pages",
        (unsigned long long)(uintptr_t)head + KMALLOC_LARGE_HEADER,
        (unsigned long long)block->size, (unsigned long long)head->pages);
  if (debug_alloc_enabled())
    debug_alloc_describe(&block->track);
  return true;
}

void *krealloc(void *pointer, size_t size) {
  if (!pointer)
    return kmalloc(size);
  if (!size) {
    kfree(pointer);
    return NULL;
  }
  size_t have = ksize(pointer);
  if (!have)
    return NULL;
  if (size <= have && size > have / 2)
    return pointer;
  void *fresh = kmalloc(size);
  if (!fresh)
    return NULL;
  memcpy(fresh, pointer, size < have ? size : have);
  kfree(pointer);
  return fresh;
}

char *kstrdup(const char *text) {
  if (!text)
    return NULL;
  size_t length = strlen(text) + 1;
  char *copy = kmalloc(length);
  if (copy)
    memcpy(copy, text, length);
  return copy;
}

char *kstrndup(const char *text, size_t limit) {
  if (!text)
    return NULL;
  size_t length = 0;
  while (length < limit && text[length])
    length++;
  char *copy = kmalloc(length + 1);
  if (!copy)
    return NULL;
  memcpy(copy, text, length);
  copy[length] = '\0';
  return copy;
}

void *kmemdup(const void *source, size_t size) {
  void *copy = kmalloc(size);
  if (copy)
    memcpy(copy, source, size);
  return copy;
}
