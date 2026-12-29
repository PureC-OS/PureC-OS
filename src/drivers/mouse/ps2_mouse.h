#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <uapi/drivers/mouse.h>

void ps2_mouse_init(void);
void ps2_mouse_handler(void);
void ps2_mouse_poll(void);
void mouse_set_debug_overlay(bool enabled);
bool mouse_get_debug_overlay(void);
struct mouse_state mouse_get_state(void);
struct mouse_debug_state mouse_get_debug_state(void);
void mouse_set_bounds(int32_t w, int32_t h);
void mouse_add_wheel(int32_t delta);
void mouse_handle_relative(uint8_t buttons, int8_t dx, int8_t dy);
void mouse_set_absolute_mode(bool enabled);
void mouse_handle_absolute(int32_t x16, int32_t y16);
