// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 *
 * Весь ABI одним файлом, для программ: подключил и не паришься.
 * В самом ядре так не делать, там берём только нужное: <uapi/kernel/errno.h> и т.д.
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "drivers/audio.h"
#include "drivers/disk.h"
#include "drivers/display.h"
#include "drivers/input.h"
#include "drivers/key_event.h"
#include "drivers/keyboard.h"
#include "drivers/mouse.h"
#include "drivers/power.h"
#include "drivers/storage_types.h"
#include "fs/ext2.h"
#include "fs/fs_types.h"
#include "fs/stat.h"
#include "kernel/errno.h"
#include "kernel/fd.h"
#include "kernel/install.h"
#include "kernel/klog.h"
#include "kernel/monitor.h"
#include "kernel/process.h"
#include "kernel/signal.h"
#include "kernel/syscall_nr.h"
#include "kernel/time.h"
#include "kernel/trace.h"
#include "kernel/tty.h"
#include "kernel/user.h"
#include "mm/mman.h"
#include "mm/swap.h"
#include "net/net.h"
#include "net/socket.h"
#include "net/wifi.h"

#define SYS_OPEN SYS_FILE_OPEN
#define SYS_READ SYS_FILE_READ
#define SYS_CLOSE SYS_FILE_CLOSE
#define SYS_UNLINK SYS_FILE_DELETE
#define SYS_RENAME SYS_FILE_RENAME
#define SYS_MKDIR SYS_DIR_CREATE
