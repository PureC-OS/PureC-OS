#include "lib/rbtree.h"

static inline bool is_red(const struct rb_node *n)
{
    return n && n->red;
}

static void recompute_up(struct rb_node *n, rb_recompute_fn rc)
{
    if (!rc)
        return;
    for (; n; n = n->parent)
        rc(n);
}

static void replace_child(struct rb_root *r, struct rb_node *old, struct rb_node *nw)
{
    struct rb_node *p = old->parent;
    if (!p)
        r->root = nw;
    else if (p->left == old)
        p->left = nw;
    else
        p->right = nw;
    if (nw)
        nw->parent = p;
}

static void rotate_left(struct rb_root *r, struct rb_node *x, rb_recompute_fn rc)
{
    struct rb_node *y = x->right;
    x->right = y->left;
    if (y->left)
        y->left->parent = x;
    replace_child(r, x, y);
    y->left = x;
    x->parent = y;
    if (rc) {
        rc(x);
        rc(y);
    }
}

static void rotate_right(struct rb_root *r, struct rb_node *x, rb_recompute_fn rc)
{
    struct rb_node *y = x->left;
    x->left = y->right;
    if (y->right)
        y->right->parent = x;
    replace_child(r, x, y);
    y->right = x;
    x->parent = y;
    if (rc) {
        rc(x);
        rc(y);
    }
}

void rb_link_node(struct rb_node *n, struct rb_node *parent, struct rb_node **link)
{
    n->parent = parent;
    n->left = n->right = NULL;
    n->red = 1;
    *link = n;
}

void rb_insert_fixup(struct rb_root *r, struct rb_node *n, rb_recompute_fn rc)
{
    recompute_up(n, rc);

    while (n->parent && n->parent->red) {
        struct rb_node *p = n->parent;
        struct rb_node *g = p->parent;
        struct rb_node *u;

        if (!g)
            break;
        if (p == g->left) {
            u = g->right;
            if (is_red(u)) {
                p->red = 0;
                u->red = 0;
                g->red = 1;
                n = g;
                continue;
            }
            if (n == p->right) {
                rotate_left(r, p, rc);
                n = p;
                p = n->parent;
            }
            p->red = 0;
            g->red = 1;
            rotate_right(r, g, rc);
        } else {
            u = g->left;
            if (is_red(u)) {
                p->red = 0;
                u->red = 0;
                g->red = 1;
                n = g;
                continue;
            }
            if (n == p->left) {
                rotate_right(r, p, rc);
                n = p;
                p = n->parent;
            }
            p->red = 0;
            g->red = 1;
            rotate_left(r, g, rc);
        }
        break;
    }
    r->root->red = 0;
}

static void erase_fixup(struct rb_root *r, struct rb_node *x, struct rb_node *p, rb_recompute_fn rc)
{
    while (x != r->root && !is_red(x)) {
        struct rb_node *w;

        if (!p)
            break;
        if (x == p->left) {
            w = p->right;
            if (is_red(w)) {
                w->red = 0;
                p->red = 1;
                rotate_left(r, p, rc);
                w = p->right;
            }
            if (!is_red(w->left) && !is_red(w->right)) {
                w->red = 1;
                x = p;
                p = x->parent;
            } else {
                if (!is_red(w->right)) {
                    w->left->red = 0;
                    w->red = 1;
                    rotate_right(r, w, rc);
                    w = p->right;
                }
                w->red = p->red;
                p->red = 0;
                w->right->red = 0;
                rotate_left(r, p, rc);
                x = r->root;
                break;
            }
        } else {
            w = p->left;
            if (is_red(w)) {
                w->red = 0;
                p->red = 1;
                rotate_right(r, p, rc);
                w = p->left;
            }
            if (!is_red(w->left) && !is_red(w->right)) {
                w->red = 1;
                x = p;
                p = x->parent;
            } else {
                if (!is_red(w->left)) {
                    w->right->red = 0;
                    w->red = 1;
                    rotate_left(r, w, rc);
                    w = p->left;
                }
                w->red = p->red;
                p->red = 0;
                w->left->red = 0;
                rotate_right(r, p, rc);
                x = r->root;
                break;
            }
        }
    }
    if (x)
        x->red = 0;
}

void rb_erase(struct rb_root *r, struct rb_node *z, rb_recompute_fn rc)
{
    struct rb_node *x, *xp;
    uint8_t ycolor;

    if (!z->left) {
        x = z->right;
        xp = z->parent;
        ycolor = z->red;
        replace_child(r, z, x);
    } else if (!z->right) {
        x = z->left;
        xp = z->parent;
        ycolor = z->red;
        replace_child(r, z, x);
    } else {
        struct rb_node *y = z->right;
        while (y->left)
            y = y->left;
        ycolor = y->red;
        x = y->right;
        if (y->parent == z) {
            xp = y;
        } else {
            xp = y->parent;
            replace_child(r, y, x);
            y->right = z->right;
            y->right->parent = y;
        }
        replace_child(r, z, y);
        y->left = z->left;
        y->left->parent = y;
        y->red = z->red;
    }

    recompute_up(xp, rc);
    if (!ycolor)
        erase_fixup(r, x, xp, rc);

    z->parent = z->left = z->right = NULL;
}

struct rb_node *rb_first(const struct rb_root *r)
{
    struct rb_node *n = r->root;
    if (!n)
        return NULL;
    while (n->left)
        n = n->left;
    return n;
}

struct rb_node *rb_next(const struct rb_node *n)
{
    struct rb_node *p;

    if (n->right) {
        n = n->right;
        while (n->left)
            n = n->left;
        return (struct rb_node *)n;
    }
    while ((p = n->parent) && n == p->right)
        n = p;
    return p;
}
