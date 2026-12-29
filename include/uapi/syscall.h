#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "audio.h"
#include "disk.h"
#include "display.h"
#include "errno.h"
#include "ext2.h"
#include "fd.h"
#include "gui.h"
#include "input.h"
#include "install.h"
#include "klog.h"
#include "mman.h"
#include "monitor.h"
#include "net.h"
#include "power.h"
#include "process.h"
#include "signal.h"
#include "socket.h"
#include "stat.h"
#include "syscall_nr.h"
#include "time.h"
#include "tty.h"
#include "user.h"
#include "wifi.h"

#define SYS_OPEN SYS_FILE_OPEN
#define SYS_READ SYS_FILE_READ
#define SYS_CLOSE SYS_FILE_CLOSE
#define SYS_UNLINK SYS_FILE_DELETE
#define SYS_RENAME SYS_FILE_RENAME
#define SYS_MKDIR SYS_DIR_CREATE
