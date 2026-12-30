// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 *
 * Регистры и FIFO виртуальной карты VMware SVGA II.
 * Регистров в портах всего два: в SVGA_PORT_INDEX пишешь номер, через
 * SVGA_PORT_VALUE читаешь и пишешь значение. Логики тут нет, только номера.
 */
#pragma once

#define SVGA_PCI_VENDOR 0x15ADu
#define SVGA_PCI_DEVICE 0x0405u

#define SVGA_PORT_INDEX 0
#define SVGA_PORT_VALUE 1

#define SVGA_REG_ID 0
#define SVGA_REG_ENABLE 1
#define SVGA_REG_WIDTH 2
#define SVGA_REG_HEIGHT 3
#define SVGA_REG_MAX_WIDTH 4
#define SVGA_REG_MAX_HEIGHT 5
#define SVGA_REG_BPP 7
#define SVGA_REG_BYTES_PER_LINE 12
#define SVGA_REG_FB_OFFSET 14
#define SVGA_REG_VRAM_SIZE 15
#define SVGA_REG_FB_SIZE 16
#define SVGA_REG_CAPS 17
#define SVGA_REG_MEM_SIZE 19
#define SVGA_REG_CONFIG_DONE 20
#define SVGA_REG_SYNC 21
#define SVGA_REG_BUSY 22
#define SVGA_REG_MEM_REGS 30
#define SVGA_REG_COMMAND_LOW 48
#define SVGA_REG_COMMAND_HIGH 49
#define SVGA_REG_DEV_CAP 52
#define SVGA_REG_SCREENTARGET_MAX_WIDTH 55
#define SVGA_REG_SCREENTARGET_MAX_HEIGHT 56
#define SVGA_REG_CAP2 59

#define SVGA_ID_0 0x90000000u
#define SVGA_ID_2 0x90000002u
#define SVGA_ID_INVALID 0xFFFFFFFFu

#define SVGA_CAP_RECT_FILL (1u << 0)
#define SVGA_CAP_RECT_COPY (1u << 1)
#define SVGA_CAP_COMMAND_BUFFERS (1u << 24)
#define SVGA_CAP_GBOBJECTS (1u << 27)
#define SVGA_CAP_DX (1u << 28)
#define SVGA_CAP_CAP2 (1u << 31)

#define SVGA_DEVCAP_DXCONTEXT 95

/* Первые слова FIFO это её же управление, а не команды. */
#define SVGA_FIFO_MIN 0
#define SVGA_FIFO_MAX 1
#define SVGA_FIFO_NEXT_CMD 2
#define SVGA_FIFO_STOP 3
#define SVGA_FIFO_NUM_REGS_MIN 4
#define SVGA_FIFO_NUM_REGS 293

#define SVGA_CMD_UPDATE 1
#define SVGA_CMD_RECT_FILL 2
#define SVGA_CMD_RECT_COPY 3
