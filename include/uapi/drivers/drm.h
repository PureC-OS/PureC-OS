// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 *
 * DRM/KMS: буферы, режимы экрана и показ кадра через /dev/dri/card0.
 * Номера и раскладка структур как в Linux, чтобы libdrm, Mesa и композиторы
 * собирались без правок. Менять тут поля нельзя, даже если очень чешется.
 */
#pragma once
#include <stdint.h>

#define DRM_IOCTL_TYPE 0x64U /* 'd' */
#define DRM_IOC_WRITE 1U
#define DRM_IOC_READ 2U
#define DRM_IOC(direction, number, size)                                       \
  (((uint32_t)(direction) << 30) | ((uint32_t)(size) << 16) |                  \
   (DRM_IOCTL_TYPE << 8) | (uint32_t)(number))
#define DRM_IOC_NUMBER(request) ((request) & 0xFFU)
#define DRM_IOC_GROUP(request) (((request) >> 8) & 0xFFU)
#define DRM_IOC_SIZE(request) (((request) >> 16) & 0x3FFFU)
#define DRM_IOC_DIRECTION(request) ((request) >> 30)

#define DRM_NR_VERSION 0x00
#define DRM_NR_GET_UNIQUE 0x01
#define DRM_NR_GET_MAGIC 0x02
#define DRM_NR_SET_VERSION 0x07
#define DRM_NR_GEM_CLOSE 0x09
#define DRM_NR_GET_CAP 0x0C
#define DRM_NR_SET_CLIENT_CAP 0x0D
#define DRM_NR_AUTH_MAGIC 0x11
#define DRM_NR_SET_MASTER 0x1E
#define DRM_NR_DROP_MASTER 0x1F
#define DRM_NR_PRIME_HANDLE_TO_FD 0x2D
#define DRM_NR_PRIME_FD_TO_HANDLE 0x2E
#define DRM_NR_WAIT_VBLANK 0x3A
#define DRM_NR_MODE_GETRESOURCES 0xA0
#define DRM_NR_MODE_GETCRTC 0xA1
#define DRM_NR_MODE_SETCRTC 0xA2
#define DRM_NR_MODE_GETENCODER 0xA6
#define DRM_NR_MODE_GETCONNECTOR 0xA7
#define DRM_NR_MODE_ADDFB 0xAE
#define DRM_NR_MODE_RMFB 0xAF
#define DRM_NR_MODE_PAGE_FLIP 0xB0
#define DRM_NR_MODE_DIRTYFB 0xB1
#define DRM_NR_MODE_CREATE_DUMB 0xB2
#define DRM_NR_MODE_MAP_DUMB 0xB3
#define DRM_NR_MODE_DESTROY_DUMB 0xB4
#define DRM_NR_MODE_ADDFB2 0xB8

#define DRM_CAP_DUMB_BUFFER 0x1
#define DRM_CAP_VBLANK_HIGH_CRTC 0x2
#define DRM_CAP_DUMB_PREFERRED_DEPTH 0x3
#define DRM_CAP_DUMB_PREFER_SHADOW 0x4
#define DRM_CAP_PRIME 0x5
#define DRM_CAP_TIMESTAMP_MONOTONIC 0x6
#define DRM_CAP_ASYNC_PAGE_FLIP 0x7
#define DRM_CAP_CURSOR_WIDTH 0x8
#define DRM_CAP_CURSOR_HEIGHT 0x9
#define DRM_CAP_ADDFB2_MODIFIERS 0x10
#define DRM_PRIME_CAP_IMPORT 0x1
#define DRM_PRIME_CAP_EXPORT 0x2

#define DRM_CLOEXEC 02000000
#define DRM_RDWR 02

#define DRM_MODE_CONNECTED 1
#define DRM_MODE_CONNECTOR_VIRTUAL 15
#define DRM_MODE_ENCODER_VIRTUAL 5
#define DRM_MODE_SUBPIXEL_UNKNOWN 1
#define DRM_MODE_TYPE_PREFERRED (1U << 3)
#define DRM_MODE_TYPE_DRIVER (1U << 6)
#define DRM_MODE_PAGE_FLIP_EVENT 0x01
#define DRM_EVENT_FLIP_COMPLETE 0x02

#define DRM_VBLANK_ABSOLUTE 0x0U
#define DRM_VBLANK_RELATIVE 0x1U
#define DRM_VBLANK_TYPES_MASK 0xFU

#define DRM_FORMAT_XRGB8888 0x34325258U /* XR24 */
#define DRM_FORMAT_ARGB8888 0x34325241U /* AR24 */

struct drm_version {
  int32_t major;
  int32_t minor;
  int32_t patch;
  int32_t reserved;
  uint64_t name_length;
  uint64_t name;
  uint64_t date_length;
  uint64_t date;
  uint64_t description_length;
  uint64_t description;
};

struct drm_unique {
  uint64_t length;
  uint64_t unique;
};

struct drm_auth {
  uint32_t magic;
};

struct drm_set_version {
  int32_t interface_major;
  int32_t interface_minor;
  int32_t driver_major;
  int32_t driver_minor;
};

struct drm_get_cap {
  uint64_t capability;
  uint64_t value;
};

struct drm_gem_close {
  uint32_t handle;
  uint32_t reserved;
};

struct drm_prime_handle {
  uint32_t handle;
  uint32_t flags;
  int32_t fd;
};

struct drm_wait_vblank {
  uint32_t type;
  uint32_t sequence;
  int64_t seconds; /* в запросе здесь лежит signal */
  int64_t microseconds;
};

struct drm_mode_modeinfo {
  uint32_t clock;
  uint16_t hdisplay;
  uint16_t hsync_start;
  uint16_t hsync_end;
  uint16_t htotal;
  uint16_t hskew;
  uint16_t vdisplay;
  uint16_t vsync_start;
  uint16_t vsync_end;
  uint16_t vtotal;
  uint16_t vscan;
  uint32_t vrefresh;
  uint32_t flags;
  uint32_t type;
  char name[32];
};

struct drm_mode_card_res {
  uint64_t framebuffers;
  uint64_t crtcs;
  uint64_t connectors;
  uint64_t encoders;
  uint32_t framebuffer_count;
  uint32_t crtc_count;
  uint32_t connector_count;
  uint32_t encoder_count;
  uint32_t min_width;
  uint32_t max_width;
  uint32_t min_height;
  uint32_t max_height;
};

struct drm_mode_crtc {
  uint64_t connectors;
  uint32_t connector_count;
  uint32_t crtc_id;
  uint32_t framebuffer_id;
  uint32_t x;
  uint32_t y;
  uint32_t gamma_size;
  uint32_t mode_valid;
  struct drm_mode_modeinfo mode;
};

struct drm_mode_get_encoder {
  uint32_t encoder_id;
  uint32_t encoder_type;
  uint32_t crtc_id;
  uint32_t possible_crtcs;
  uint32_t possible_clones;
};

struct drm_mode_get_connector {
  uint64_t encoders;
  uint64_t modes;
  uint64_t properties;
  uint64_t property_values;
  uint32_t mode_count;
  uint32_t property_count;
  uint32_t encoder_count;
  uint32_t encoder_id;
  uint32_t connector_id;
  uint32_t connector_type;
  uint32_t connector_type_id;
  uint32_t connection;
  uint32_t width_mm;
  uint32_t height_mm;
  uint32_t subpixel;
  uint32_t reserved;
};

struct drm_mode_fb_cmd {
  uint32_t framebuffer_id;
  uint32_t width;
  uint32_t height;
  uint32_t pitch;
  uint32_t bpp;
  uint32_t depth;
  uint32_t handle;
};

struct drm_mode_fb_cmd2 {
  uint32_t framebuffer_id;
  uint32_t width;
  uint32_t height;
  uint32_t format;
  uint32_t flags;
  uint32_t handles[4];
  uint32_t pitches[4];
  uint32_t offsets[4];
  uint64_t modifiers[4];
};

struct drm_mode_crtc_page_flip {
  uint32_t crtc_id;
  uint32_t framebuffer_id;
  uint32_t flags;
  uint32_t reserved;
  uint64_t user_data;
};

struct drm_mode_fb_dirty_cmd {
  uint32_t framebuffer_id;
  uint32_t flags;
  uint32_t color;
  uint32_t clip_count;
  uint64_t clips;
};

struct drm_clip_rect {
  uint16_t x1;
  uint16_t y1;
  uint16_t x2;
  uint16_t y2;
};

struct drm_mode_create_dumb {
  uint32_t height;
  uint32_t width;
  uint32_t bpp;
  uint32_t flags;
  uint32_t handle;
  uint32_t pitch;
  uint64_t size;
};

struct drm_mode_map_dumb {
  uint32_t handle;
  uint32_t reserved;
  uint64_t offset;
};

struct drm_mode_destroy_dumb {
  uint32_t handle;
};

struct drm_event {
  uint32_t type;
  uint32_t length;
};

struct drm_event_vblank {
  struct drm_event base;
  uint64_t user_data;
  uint32_t seconds;
  uint32_t microseconds;
  uint32_t sequence;
  uint32_t crtc_id;
};
