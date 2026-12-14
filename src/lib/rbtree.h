#ifndef RBTREE_H
#define RBTREE_H

#include <stddef.h>
#include <stdbool.h>
#include <stdint.h>

struct rb_node {
    struct rb_node *parent, *left, *right;
    uint8_t red;
};

struct rb_root {
    struct rb_node *root;
};

typedef void (*rb_recompute_fn)(struct rb_node *node);

#define rb_entry(ptr, type, member) \
    ((type *)((char *)(ptr) - offsetof(type, member)))

void rb_link_node(struct rb_node *n, struct rb_node *parent, struct rb_node **link);
void rb_insert_fixup(struct rb_root *r, struct rb_node *n, rb_recompute_fn rc);
void rb_erase(struct rb_root *r, struct rb_node *n, rb_recompute_fn rc);
struct rb_node *rb_first(const struct rb_root *r);
struct rb_node *rb_next(const struct rb_node *n);

#endif
