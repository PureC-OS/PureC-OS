#pragma once
#include <stdbool.h>

#ifdef CONFIG_VBOX_MOUSE
bool vbox_mouse_init(void);
void vbox_mouse_poll(void);
bool vbox_mouse_available(void);
#else
static inline bool vbox_mouse_init(void) { return false; }
static inline void vbox_mouse_poll(void) {}
static inline bool vbox_mouse_available(void) { return false; }
#endif
