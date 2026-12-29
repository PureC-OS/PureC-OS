// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 *
 * sendmsg/recvmsg и передача fd через unix-сокет.
 */
#pragma once
#include <stdint.h>

struct kernel_msghdr {
  uint64_t name;
  uint32_t name_length;
  uint32_t reserved0;
  uint64_t iov;
  uint64_t iov_count;
  uint64_t control;
  uint64_t control_length;
  int32_t flags;
  int32_t reserved1;
};

struct kernel_cmsghdr {
  uint64_t length;
  int32_t level;
  int32_t type;
};

#define KMSG_CTRUNC 0x8
#define KMSG_CMSG_CLOEXEC 0x40000000

#define KSCM_RIGHTS 1

#define KSOL_SOCKET 1

#define KSO_PEERCRED 17
