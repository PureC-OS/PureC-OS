// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 *
 * VMware SVGA 3D: запуск.
 * Нужен VGPU10 (DX-контексты). VirtualBox даёт его с включённым 3D, QEMU не даёт
 * вообще. Не дали, работаем через FIFO.
 */
#include "svga3d.h"
#include "svga3d_internal.h"
#include "svga_internal.h"
#include "svga_reg.h"
#include <kernel/klog.h>

#define CAPS_NEEDED (SVGA_CAP_COMMAND_BUFFERS | SVGA_CAP_GBOBJECTS | SVGA_CAP_DX)

struct svga3d_state svga3d = {.front_mob = INVALID_ID,
                              .front_sid = INVALID_ID,
                              .status = "svga3d: off"};

const char *svga3d_status(void) { return svga3d.status; }
bool svga3d_active(void) { return svga3d.active; }
bool svga3d_gpu(void) { return svga3d.active && svga3d.dx; }

bool svga3d_dma_alloc(struct dma_buffer *buffer, uint64_t size) {
  return dma_alloc(&svga_card.pdev->dev, buffer, size);
}

void svga3d_dma_free(struct dma_buffer *buffer) {
  dma_free(&svga_card.pdev->dev, buffer);
}

static bool host_supports_dx(void) {
  uint32_t caps = svga_card.caps;
  if ((caps & CAPS_NEEDED) != CAPS_NEEDED) {
    svga3d.status = "svga3d: device has no DX support";
    klogf(KLOG_INFO, "svga3d: not available, caps=0x%x", caps);
    return false;
  }
  uint32_t caps2 = (caps & SVGA_CAP_CAP2) ? svga_reg_read(SVGA_REG_CAP2) : 0;
  svga_reg_write(SVGA_REG_DEV_CAP, SVGA_DEVCAP_DXCONTEXT);
  uint32_t dx = svga_reg_read(SVGA_REG_DEV_CAP);
  klogf(KLOG_INFO,
        "svga3d: caps=0x%x caps2=0x%x dxcontext=%u screentarget max %ux%u",
        caps, caps2, dx, svga_reg_read(SVGA_REG_SCREENTARGET_MAX_WIDTH),
        svga_reg_read(SVGA_REG_SCREENTARGET_MAX_HEIGHT));
  if (!dx)
    svga3d.status = "svga3d: DX contexts disabled on host";
  return dx != 0;
}

bool svga3d_start(void) {
  if (svga3d.started)
    return !svga3d.failed;
  if (!svga_card.ready || !host_supports_dx())
    return false;
  svga3d.started = true;
  if (!svga3d_cmdbuf_start() || !svga3d_objects_init())
    return false;
  svga3d.status = "svga3d: ready";
  klog(KLOG_OK, "svga3d: command buffers and object tables ready");
  svga3d.dx = svga3d_context_init();
  if (svga3d.dx)
    klog(KLOG_OK, "svga3d: DX pipeline ready (shaders, states, vertex buffer)");
  else
    klog(KLOG_WARN, "svga3d: DX pipeline unavailable, screen target only");
  return true;
}
