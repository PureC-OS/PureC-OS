#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "libnsfb.h"
#include "libnsfb_plot.h"
#include "libnsfb_event.h"

#include "nsfb.h"
#include "surface.h"
#include "plot.h"

#include "vb.h"

struct purec_state {
    struct vb_window *window;
    nsfb_event_t *queue;
    size_t head;
    size_t count;
    size_t cap;
    uint32_t buttons;
    bool closed;
};

static struct purec_state *state_of(nsfb_t *nsfb)
{
    return (struct purec_state *)nsfb->surface_priv;
}

/* the queue grows as needed, ring buffer */
static nsfb_event_t *queue_slot(struct purec_state *state)
{
    if (state->count == state->cap) {
        size_t cap = state->cap ? state->cap * 2 : 32;
        nsfb_event_t *bigger = malloc(cap * sizeof(*bigger));
        if (bigger == NULL)
            return NULL;
        for (size_t i = 0; i < state->count; i++)
            bigger[i] = state->queue[(state->head + i) % state->cap];
        free(state->queue);
        state->queue = bigger;
        state->cap = cap;
        state->head = 0;
    }
    nsfb_event_t *slot = &state->queue[(state->head + state->count) % state->cap];
    state->count++;
    memset(slot, 0, sizeof(*slot));
    return slot;
}

static void queue_key(struct purec_state *state, bool down, int key)
{
    nsfb_event_t *e = queue_slot(state);
    if (e == NULL)
        return;
    e->type = down ? NSFB_EVENT_KEY_DOWN : NSFB_EVENT_KEY_UP;
    e->value.keycode = (enum nsfb_key_code_e)key;
}

static void queue_tap(struct purec_state *state, int key)
{
    queue_key(state, true, key);
    queue_key(state, false, key);
}

static void queue_move(struct purec_state *state, int x, int y)
{
    nsfb_event_t *e = queue_slot(state);
    if (e == NULL)
        return;
    e->type = NSFB_EVENT_MOVE_ABSOLUTE;
    e->value.vector.x = x;
    e->value.vector.y = y;
    e->value.vector.z = 0;
}

static void queue_resize(struct purec_state *state, int width, int height)
{
    nsfb_event_t *e = queue_slot(state);
    if (e == NULL)
        return;
    e->type = NSFB_EVENT_RESIZE;
    e->value.resize.w = width;
    e->value.resize.h = height;
}

static void queue_control(struct purec_state *state, enum nsfb_control_e code)
{
    nsfb_event_t *e = queue_slot(state);
    if (e == NULL)
        return;
    e->type = NSFB_EVENT_CONTROL;
    e->value.controlcode = code;
}

static bool queue_pop(struct purec_state *state, nsfb_event_t *event)
{
    if (state->count == 0)
        return false;
    *event = state->queue[state->head];
    state->head = (state->head + 1) % state->cap;
    state->count--;
    return true;
}

static int purec_defaults(nsfb_t *nsfb)
{
    nsfb->width = 800;
    nsfb->height = 600;
    nsfb->format = NSFB_FMT_XRGB8888;
    select_plotters(nsfb);
    return 0;
}

static int purec_initialise(nsfb_t *nsfb)
{
    struct purec_state *state = calloc(1, sizeof(*state));
    if (state == NULL)
        return -1;
    if (vb_connect() < 0) {
        free(state);
        return -1;
    }
    state->window = vb_window_create(nsfb->width, nsfb->height, "NetSurf");
    if (state->window == NULL) {
        vb_disconnect();
        free(state);
        return -1;
    }
    nsfb->surface_priv = state;
    nsfb->width = vb_window_width(state->window);
    nsfb->height = vb_window_height(state->window);
    nsfb->format = NSFB_FMT_XRGB8888;
    select_plotters(nsfb);
    size_t size = (size_t)nsfb->width * (size_t)nsfb->height * 4;
    nsfb->ptr = malloc(size);
    if (nsfb->ptr == NULL) {
        vb_window_destroy(state->window);
        vb_disconnect();
        free(state);
        nsfb->surface_priv = NULL;
        return -1;
    }
    memset(nsfb->ptr, 0xff, size);
    nsfb->linelen = nsfb->width * 4;
    memcpy(vb_window_pixels(state->window), nsfb->ptr, size);
    vb_window_damage_all(state->window);
    return 0;
}

static int purec_set_geometry(nsfb_t *nsfb, int width, int height,
                              enum nsfb_format_e format)
{
    (void)format;
    if (width > 0)
        nsfb->width = width;
    if (height > 0)
        nsfb->height = height;
    nsfb->format = NSFB_FMT_XRGB8888;
    select_plotters(nsfb);
    if (nsfb->ptr != NULL) {
        size_t size = (size_t)nsfb->width * (size_t)nsfb->height * 4;
        uint8_t *bigger = realloc(nsfb->ptr, size);
        if (bigger == NULL)
            return -1;
        nsfb->ptr = bigger;
        memset(nsfb->ptr, 0xff, size);
    }
    nsfb->linelen = nsfb->width * 4;
    return 0;
}

static int purec_finalise(nsfb_t *nsfb)
{
    struct purec_state *state = state_of(nsfb);
    if (state != NULL) {
        if (state->window != NULL)
            vb_window_destroy(state->window);
        vb_disconnect();
        free(state->queue);
        free(state);
        nsfb->surface_priv = NULL;
    }
    free(nsfb->ptr);
    nsfb->ptr = NULL;
    return 0;
}

/* copy the damaged part into the shared window buffer and tell videod */
static int purec_update(nsfb_t *nsfb, nsfb_bbox_t *box)
{
    struct purec_state *state = state_of(nsfb);
    if (state == NULL || state->window == NULL || nsfb->ptr == NULL)
        return 0;
    int ww = vb_window_width(state->window);
    int wh = vb_window_height(state->window);
    int x0 = box->x0 < 0 ? 0 : box->x0;
    int y0 = box->y0 < 0 ? 0 : box->y0;
    int x1 = box->x1 > nsfb->width ? nsfb->width : box->x1;
    int y1 = box->y1 > nsfb->height ? nsfb->height : box->y1;
    if (x1 > ww)
        x1 = ww;
    if (y1 > wh)
        y1 = wh;
    if (x1 <= x0 || y1 <= y0)
        return 0;
    uint32_t *dst = vb_window_pixels(state->window);
    const uint32_t *src = (const uint32_t *)nsfb->ptr;
    for (int y = y0; y < y1; y++)
        memcpy(dst + (size_t)y * (size_t)ww + x0,
               src + (size_t)y * (size_t)nsfb->width + x0,
               (size_t)(x1 - x0) * 4);
    vb_window_damage(state->window, x0, y0, x1 - x0, y1 - y0);
    return 0;
}

static int purec_hid_to_special(int hid)
{
    if (hid >= 0x3a && hid <= 0x45)
        return NSFB_KEY_F1 + (hid - 0x3a);
    switch (hid) {
    case 0x49: return NSFB_KEY_INSERT;
    case 0x4a: return NSFB_KEY_HOME;
    case 0x4b: return NSFB_KEY_PAGEUP;
    case 0x4c: return 127;
    case 0x4d: return NSFB_KEY_END;
    case 0x4e: return NSFB_KEY_PAGEDOWN;
    case 0x4f: return NSFB_KEY_RIGHT;
    case 0x50: return NSFB_KEY_LEFT;
    case 0x51: return NSFB_KEY_DOWN;
    case 0x52: return NSFB_KEY_UP;
    default: return 0;
    }
}

static void purec_key(struct purec_state *state, const struct vb_event *ev)
{
    if (!ev->pressed)
        return;
    bool ctrl = (ev->mods & VB_MOD_CTRL) != 0;
    bool alt = (ev->mods & VB_MOD_ALT) != 0;
    bool shifted = false;
    int key = purec_hid_to_special(ev->key);
    if (key == 0) {
        char c = vb_key_char(ev);
        if (c == 0)
            return;
        key = (unsigned char)c;
        if (key == '\n')
            key = NSFB_KEY_RETURN;
        else if (key >= 'A' && key <= 'Z') {
            key = key - 'A' + 'a';
            shifted = true;
        }
    } else if (ev->mods & VB_MOD_SHIFT) {
        shifted = true;
    }
    if (shifted)
        queue_key(state, true, NSFB_KEY_LSHIFT);
    if (ctrl)
        queue_key(state, true, NSFB_KEY_LCTRL);
    if (alt)
        queue_key(state, true, NSFB_KEY_LALT);
    queue_tap(state, key);
    if (alt)
        queue_key(state, false, NSFB_KEY_LALT);
    if (ctrl)
        queue_key(state, false, NSFB_KEY_LCTRL);
    if (shifted)
        queue_key(state, false, NSFB_KEY_LSHIFT);
}

static void purec_pointer(struct purec_state *state, const struct vb_event *ev)
{
    static const struct { uint32_t bit; int key; } map[] = {
        { VB_BUTTON_LEFT, NSFB_KEY_MOUSE_1 },
        { VB_BUTTON_MIDDLE, NSFB_KEY_MOUSE_2 },
        { VB_BUTTON_RIGHT, NSFB_KEY_MOUSE_3 },
    };
    queue_move(state, ev->x, ev->y);
    for (size_t i = 0; i < sizeof(map) / sizeof(map[0]); i++) {
        if (!(ev->changed & map[i].bit))
            continue;
        queue_key(state, (ev->buttons & map[i].bit) != 0, map[i].key);
    }
    state->buttons = ev->buttons;
    for (int w = ev->wheel; w != 0; w += w > 0 ? -1 : 1)
        queue_tap(state, w > 0 ? NSFB_KEY_MOUSE_4 : NSFB_KEY_MOUSE_5);
}

static void purec_handle(nsfb_t *nsfb, struct purec_state *state,
                         const struct vb_event *ev)
{
    switch (ev->type) {
    case VB_EVENT_KEY:
        purec_key(state, ev);
        break;
    case VB_EVENT_POINTER:
        purec_pointer(state, ev);
        break;
    case VB_EVENT_CLOSE:
    case VB_EVENT_DISCONNECT:
        state->closed = true;
        queue_control(state, NSFB_CONTROL_QUIT);
        break;
    case VB_EVENT_CONFIGURE:
        if (ev->width > 0 && ev->height > 0 &&
            (ev->width != nsfb->width || ev->height != nsfb->height) &&
            vb_window_resize(state->window, ev->width, ev->height) == 0)
            queue_resize(state, ev->width, ev->height);
        break;
    default:
        break;
    }
}

static int64_t purec_now_ms(void)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (int64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000;
}

static bool purec_input(nsfb_t *nsfb, nsfb_event_t *event, int timeout)
{
    struct purec_state *state = state_of(nsfb);
    if (state == NULL)
        return false;
    int64_t deadline = timeout > 0 ? purec_now_ms() + timeout : 0;
    for (;;) {
        if (queue_pop(state, event))
            return true;
        if (state->closed) {
            event->type = NSFB_EVENT_CONTROL;
            event->value.controlcode = NSFB_CONTROL_QUIT;
            return true;
        }
        int wait = 0;
        if (timeout < 0)
            wait = -1;
        else if (timeout > 0) {
            int64_t left = deadline - purec_now_ms();
            wait = left > 0 ? (int)left : 0;
        }
        struct vb_event ev;
        int r = vb_next_event(&ev, wait);
        while (r != 0) {
            purec_handle(nsfb, state, &ev);
            if (r < 0)
                break;
            r = vb_next_event(&ev, 0);
        }
        if (queue_pop(state, event))
            return true;
        if (timeout == 0)
            return false;
        if (timeout > 0 && purec_now_ms() >= deadline) {
            event->type = NSFB_EVENT_CONTROL;
            event->value.controlcode = NSFB_CONTROL_TIMEOUT;
            return true;
        }
    }
}

const nsfb_surface_rtns_t purec_rtns = {
    .defaults = purec_defaults,
    .initialise = purec_initialise,
    .finalise = purec_finalise,
    .geometry = purec_set_geometry,
    .input = purec_input,
    .update = purec_update,
};

NSFB_SURFACE_DEF(purec, NSFB_SURFACE_PUREC, &purec_rtns)
