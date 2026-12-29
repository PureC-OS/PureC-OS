#pragma once

#include <stdbool.h>

#ifdef CONFIG_I2C_HID_TOUCHPAD
bool purec_i2c_hid_touchpad_start(void);
#else
static inline bool purec_i2c_hid_touchpad_start(void) { return false; }
#endif
