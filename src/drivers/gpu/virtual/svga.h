#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "../../display/video.h"

extern const struct video_driver svga_video_driver;

#ifdef CONFIG_VMSVGA
bool svga_probe_only(void);
bool svga_init(uint32_t want_w, uint32_t want_h, uint8_t want_bpp);
bool svga_is_available(void);
bool svga_mode_fits(uint32_t width, uint32_t height);
void *svga_fb_virt(void);
uint32_t svga_width(void);
uint32_t svga_height(void);
uint32_t svga_pitch_pixels(void);
uint8_t svga_bpp(void);
uint64_t svga_fb_size(void);
uint32_t svga_caps(void);
bool svga_set_mode(uint32_t want_w, uint32_t want_h,
                   uint32_t *actual_w, uint32_t *actual_h);
void svga_log_mode(void);
void svga_update(uint32_t x, uint32_t y, uint32_t w, uint32_t h);
bool svga_fill(uint32_t color, uint32_t x, uint32_t y, uint32_t w, uint32_t h);
bool svga_copy(uint32_t sx, uint32_t sy, uint32_t dx, uint32_t dy, uint32_t w, uint32_t h);
void svga_sync(void);
uint32_t svga_reg_get(uint32_t index);
void svga_reg_set(uint32_t index, uint32_t value);
bool svga_legacy_restore(uint32_t width, uint32_t height);
const char *svga_status_line(void);
#else
static inline bool svga_probe_only(void) { return false; }
static inline bool svga_init(uint32_t want_w, uint32_t want_h, uint8_t want_bpp) { return false; }
static inline bool svga_is_available(void) { return false; }
static inline bool svga_mode_fits(uint32_t width, uint32_t height) { return false; }
static inline void *svga_fb_virt(void) { return 0; }
static inline uint32_t svga_width(void) { return 0; }
static inline uint32_t svga_height(void) { return 0; }
static inline uint32_t svga_pitch_pixels(void) { return 0; }
static inline uint8_t svga_bpp(void) { return 0; }
static inline uint64_t svga_fb_size(void) { return 0; }
static inline uint32_t svga_caps(void) { return 0; }
static inline bool svga_set_mode(uint32_t want_w, uint32_t want_h, uint32_t *actual_w, uint32_t *actual_h) { return false; }
static inline void svga_log_mode(void) {}
static inline void svga_update(uint32_t x, uint32_t y, uint32_t w, uint32_t h) {}
static inline bool svga_fill(uint32_t color, uint32_t x, uint32_t y, uint32_t w, uint32_t h) { return false; }
static inline bool svga_copy(uint32_t sx, uint32_t sy, uint32_t dx, uint32_t dy, uint32_t w, uint32_t h) { return false; }
static inline void svga_sync(void) {}
static inline uint32_t svga_reg_get(uint32_t index) { return 0; }
static inline void svga_reg_set(uint32_t index, uint32_t value) {}
static inline bool svga_legacy_restore(uint32_t width, uint32_t height) { return false; }
static inline const char *svga_status_line(void) { return "disabled"; }
#endif
