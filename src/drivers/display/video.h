#pragma once
#include <stdbool.h>
#include <stdint.h>

/* video= from the kernel cmdline (boot_video_pref_get). */
#define VIDEO_PREF_AUTO 0
#define VIDEO_PREF_GOP 1
#define VIDEO_PREF_GPU 2
#define VIDEO_PREF_2D 3

struct video_surface {
  void *address;
  uint32_t width;
  uint32_t height;
  uint32_t pitch_pixels;
  uint8_t bpp;
  const char *label;
};

struct video_driver {
  const char *name;
  bool (*probe)(void);
  bool (*start)(int pref, struct video_surface *out);
  void (*update)(uint32_t x, uint32_t y, uint32_t w, uint32_t h);
  void (*log_status)(void);
};

void video_init(void);
bool video_has_driver(void);
void video_update(uint32_t x, uint32_t y, uint32_t w, uint32_t h);
void video_retarget_front(void *address, uint32_t pitch_pixels);
void video_log_status(void);
/* 0 или -KERR_*. Фактический размер потом спросить у gop. */
int32_t video_set_mode(uint32_t width, uint32_t height);
