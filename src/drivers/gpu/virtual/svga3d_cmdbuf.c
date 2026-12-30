// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 *
 * VMware SVGA 3D: командные буферы.
 * Буферов несколько по кругу: пока карта жуёт один, пишем в следующий. Первая
 * страница буфера это заголовок, сами команды идут за ней.
 */
#include "svga3d_internal.h"
#include "svga_internal.h"
#include "svga_reg.h"
#include <arch/arch.h>
#include <kernel/klog.h>
#include <lib/string.h>

#define CB_COUNT 4u
#define CB_HEADER_BYTES 4096u
#define CB_DATA_BYTES (8u * 4096u)
#define CB_TIMEOUT_US 3000000ULL
#define COMMAND_HEAD_BYTES 8u

static struct {
  struct dma_buffer memory;
  bool sent;
} buffers[CB_COUNT];
static uint32_t current;
static uint32_t used;

static struct cb_header *header_of(uint32_t index) {
  return buffers[index].memory.cpu;
}

static uint8_t *data_of(uint32_t index) {
  return (uint8_t *)buffers[index].memory.cpu + CB_HEADER_BYTES;
}

static bool wait_buffer(uint32_t index) {
  if (!buffers[index].sent)
    return true;
  struct cb_header *header = header_of(index);
  uint64_t start = klog_uptime_us();
  while (header->status == CB_STATUS_NONE) {
    arch_cpu_relax();
    if (klog_uptime_us() - start > CB_TIMEOUT_US) {
      svga3d.failed = true;
      svga3d.status = "svga3d: command buffer timeout";
      return false;
    }
  }
  buffers[index].sent = false;
  if (header->status == CB_STATUS_COMPLETED)
    return true;
  /* Карта говорит, на каком байте споткнулась. Без номера команды отлаживать
   * это дерьмо невозможно. */
  uint32_t offset = header->error_offset;
  uint32_t command = offset + 4 <= CB_DATA_BYTES
                         ? *(uint32_t *)(data_of(index) + offset)
                         : 0;
  svga3d.failed = true;
  svga3d.status = "svga3d: command rejected";
  klogf(KLOG_ERROR, "svga3d: buffer status=%u offset=%u cmd=%u len=%u",
        header->status, offset, command, header->length);
  return false;
}

static void send_buffer(uint32_t index, uint32_t length, uint32_t context) {
  struct cb_header *header = header_of(index);
  uint64_t bus = buffers[index].memory.bus;
  memset(header, 0, sizeof(*header));
  header->flags = CB_FLAG_NO_IRQ;
  if (svga3d.dx_context && context == CB_CONTEXT_0)
    header->flags |= CB_FLAG_DX_CONTEXT;
  header->length = length;
  header->pa = bus + CB_HEADER_BYTES;
  buffers[index].sent = true;
  svga_reg_write(SVGA_REG_COMMAND_HIGH, (uint32_t)(bus >> 32));
  /* Запись младшей половины и запускает буфер, поэтому она последняя. */
  svga_reg_write(SVGA_REG_COMMAND_LOW, (uint32_t)bus | context);
}

bool svga3d_cmdbuf_flush(bool wait) {
  if (svga3d.failed)
    return false;
  if (!used)
    return wait ? wait_buffer((current + CB_COUNT - 1) % CB_COUNT) : true;
  uint32_t index = current;
  send_buffer(index, used, CB_CONTEXT_0);
  used = 0;
  if (wait && !wait_buffer(index))
    return false;
  current = (index + 1) % CB_COUNT;
  return wait_buffer(current);
}

void *svga3d_command(uint32_t id, uint32_t size) {
  static uint8_t sink[256];
  uint32_t total = size + COMMAND_HEAD_BYTES;
  if (svga3d.failed || total > CB_DATA_BYTES)
    return sink;
  if (used + total > CB_DATA_BYTES && !svga3d_cmdbuf_flush(false))
    return sink;
  uint32_t *head = (uint32_t *)(data_of(current) + used);
  head[0] = id;
  head[1] = size;
  used += total;
  memset(head + 2, 0, size);
  return head + 2;
}

/* Контекст 0 надо включить отдельной командой самому устройству, до этого
 * обычные буферы карта не принимает. */
bool svga3d_cmdbuf_start(void) {
  for (uint32_t i = 0; i < CB_COUNT; i++) {
    if (svga3d_dma_alloc(&buffers[i].memory, CB_HEADER_BYTES + CB_DATA_BYTES))
      continue;
    svga3d.failed = true;
    svga3d.status = "svga3d: no memory for command buffers";
    return false;
  }
  uint32_t *command = (uint32_t *)data_of(0);
  command[0] = DC_CMD_START_STOP_CONTEXT;
  command[1] = 1;
  command[2] = CB_CONTEXT_0;
  send_buffer(0, 3 * sizeof(uint32_t), CB_CONTEXT_DEVICE);
  if (wait_buffer(0))
    return true;
  klog(KLOG_WARN, "svga3d: cannot start command buffer context");
  return false;
}
