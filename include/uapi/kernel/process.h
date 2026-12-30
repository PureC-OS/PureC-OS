// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 *
 * Запуск потоков и переменные окружения процесса.
 */
#pragma once
#include <stdint.h>

struct kernel_thread_args {
  uint64_t entry;
  uint64_t stack;
  uint64_t argument;
  uint64_t tls_base;
  uint64_t clear_tid;
};

#define PROCESS_ENVIRONMENT_LIMIT 16
#define PROCESS_ENVIRONMENT_NAME_LIMIT 32
#define PROCESS_ENVIRONMENT_VALUE_LIMIT 128

struct process_environment_variable {
  uint8_t used;
  char name[PROCESS_ENVIRONMENT_NAME_LIMIT];
  char value[PROCESS_ENVIRONMENT_VALUE_LIMIT];
};
