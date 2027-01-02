#pragma once
#include <stdbool.h>
#include <stddef.h>

bool kmalloc_init(void);
void *kmalloc(size_t size);
void *kzalloc(size_t size);
void *kcalloc(size_t count, size_t size);
void *krealloc(void *pointer, size_t size);
void kfree(void *pointer);
size_t ksize(const void *pointer);
bool kmalloc_describe(const void *pointer);
char *kstrdup(const char *text);
char *kstrndup(const char *text, size_t limit);
void *kmemdup(const void *source, size_t size);
