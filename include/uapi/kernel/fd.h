// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 *
 * Дескрипторы: fcntl, memfd с печатями, flock, poll и что вообще сидит за номером fd.
 */
#pragma once
#include <stdint.h>

#define FD_CTL_GETFD 1
#define FD_CTL_SETFD 2
#define FD_CTL_DUPFD 3
#define FD_CTL_KIND 4
#define FD_CTL_DUPFD_CLOEXEC 5
#define FD_CTL_GETFL 6
#define FD_CTL_SETFL 7
#define FD_CTL_ADD_SEALS 8
#define FD_CTL_GET_SEALS 9

#define KMFD_CLOEXEC 1U
#define KMFD_ALLOW_SEALING 2U

#define KSEAL_SEAL 1U
#define KSEAL_SHRINK 2U
#define KSEAL_GROW 4U

#define KLOCK_SH 1
#define KLOCK_EX 2
#define KLOCK_NB 4
#define KLOCK_UN 8

#define FD_KIND_CONSOLE 0
#define FD_KIND_FILE 1
#define FD_KIND_PIPE 2
#define FD_KIND_SOCKET 3
#define FD_KIND_EVENT 4
#define FD_KIND_PTY 5
#define FD_KIND_INPUT 6
#define FD_KIND_DEVICE 7

#define KPOLLIN 0x001

#define KPOLLOUT 0x004

#define KPOLLERR 0x008

#define KPOLLHUP 0x010

#define KPOLLNVAL 0x020

struct kernel_pollfd {
  int32_t fd;
  int16_t events;
  int16_t revents;
};
