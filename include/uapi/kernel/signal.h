// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 *
 * Сигналы: флаги обработчиков, запасной стек, siginfo для sigaction и signalfd.
 */
#pragma once
#include <stdint.h>

#define SIGNAL_ACTION_DEFAULT 0ULL
#define SIGNAL_ACTION_IGNORE 1ULL
#define SIGNAL_FLAG_ONSTACK 0x08000000U
#define SIGNAL_FLAG_NODEFER 0x40000000U
#define SIGNAL_FLAG_RESETHAND 0x80000000U

#define KSS_ONSTACK 1
#define KSS_DISABLE 2

#define KMINSIGSTKSZ 2048

struct kernel_stack {
  uint64_t sp;
  int32_t flags;
  int32_t reserved;
  uint64_t size;
};

#define KSEGV_MAPERR 1
#define KSEGV_ACCERR 2

#define KBUS_ADRALN 1
#define KBUS_ADRERR 2

#define KFPE_INTDIV 1

#define KILL_ILLOPC 1

struct ksiginfo {
  int32_t signo;
  int32_t code;
  uint64_t address;
  int32_t pid;
  uint32_t uid;
  int32_t status;
  int32_t reserved;
};

struct ksignalfd_siginfo {
  uint32_t signo;
  uint32_t reserved[31];
};

struct ksigaction {
  uint64_t handler;
  uint64_t mask;
  uint64_t restorer;
  uint32_t flags;
  uint32_t reserved;
};
