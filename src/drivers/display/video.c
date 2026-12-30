#include "video.h"
#include "gop/include/gop.h"
#include "../gpu/virtual/svga.h"
#include "../gpu/virtual/svga3d.h"
#include <uapi/kernel/errno.h>
#include "vbe.h"
#include "../mouse/ps2_mouse.h"
#include "../../kernel/diagnostics/klog.h"

extern int boot_video_pref_get(void);

static const struct video_driver *const drivers[] = {
#ifdef CONFIG_VMSVGA
    &svga_video_driver,
#endif
};

static const struct video_driver *active;
static uint16_t vbe_probe_id = 0xFFFFu;

static void log_vbe_probe(void) {
  vbe_probe_id = vbe_debug_id();
  bool alive = vbe_probe_id >= 0xB0C0 && vbe_probe_id <= 0xB0C5;
  klogf(alive ? KLOG_INFO : KLOG_WARN, "vbe: dispi probe id=0x%x %s",
        vbe_probe_id, alive ? "VBE_ALIVE" : "VBE_SILENT");
}

static bool try_driver(const struct video_driver *driver, int pref) {
  if (driver->probe && !driver->probe())
    return false;
  if (gop_is_available()) {
    gop_clear(0x1E1E2E);
    gop_present_forced();
  }
  struct video_surface surface = {0};
  if (!driver->start(pref, &surface))
    return false;
  active = driver;
  if (!gop_apply_live(surface.address, surface.width, surface.height,
                      surface.pitch_pixels, surface.bpp)) {
    active = 0;
    klogf(KLOG_WARN, "video: %s started but the screen switch failed, keep GOP",
          driver->name);
    return false;
  }
  klogf(KLOG_OK, "video: %s active", surface.label ? surface.label : driver->name);
  return true;
}

static void pick_driver(int pref) {
  if (pref == VIDEO_PREF_GOP) {
    klog(KLOG_INFO, "video: GOP forced by cmdline (video=gop)");
    return;
  }
  for (uint32_t i = 0; i < sizeof(drivers) / sizeof(drivers[0]); i++)
    if (try_driver(drivers[i], pref))
      return;
  if (pref == VIDEO_PREF_GPU)
    klog(KLOG_WARN, "video: GPU requested but no driver started, keep GOP (safe)");
  else
    klog(KLOG_INFO, "video: no GPU driver, GOP fallback");
}

void video_init(void) {
  log_vbe_probe();
  pick_driver(boot_video_pref_get());
  if (gop_is_available() && gop_get_width() && gop_get_height())
    mouse_set_bounds((int32_t)gop_get_width(), (int32_t)gop_get_height());
}

int32_t video_set_mode(uint32_t width, uint32_t height) {
  if (width < 640 || width > 7680 || height < 400 || height > 4320)
    return -KERR_INVAL;
  if (!svga_is_available())
    return -KERR_NODEV;
  uint32_t actual_w = 0, actual_h = 0;
  bool was3d = svga3d_active();
  svga3d_screen_teardown();
  if (!svga_set_mode(width, height, &actual_w, &actual_h))
    return -KERR_INVAL;
  void *front3d = was3d ? svga3d_screen_setup(actual_w, actual_h) : 0;
  bool applied = front3d ? gop_apply_live(front3d, actual_w, actual_h, actual_w, 32)
                         : gop_apply_live(svga_fb_virt(), actual_w, actual_h, svga_pitch_pixels(), 32);
  if (!applied)
    return -KERR_NODEV;
  mouse_set_bounds((int32_t)actual_w, (int32_t)actual_h);
  klogf(KLOG_OK, "display: mode %ux%u", actual_w, actual_h);
  return 0;
}

bool video_has_driver(void) { return active != 0; }

void video_update(uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
  if (active && active->update && w && h)
    active->update(x, y, w, h);
}

void video_retarget_front(void *address, uint32_t pitch_pixels) {
  gop_retarget_front(address, pitch_pixels);
}

void video_log_status(void) {
  klogf(KLOG_INFO, "video late: active=%s vbe=0x%x",
        active ? active->name : "gop", vbe_probe_id);
  for (uint32_t i = 0; i < sizeof(drivers) / sizeof(drivers[0]); i++)
    if (drivers[i]->log_status)
      drivers[i]->log_status();
}
