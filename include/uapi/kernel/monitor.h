// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 *
 * Статистика для top и монитора: CPU, память, процессы, диски.
 */
#pragma once
#include <stdint.h>

#define CPU_MONITOR_NAME_CAPACITY 49

struct cpu_monitor_info {
  char name[CPU_MONITOR_NAME_CAPACITY];
  uint32_t logical_processors;
  uint32_t usage_percent;
  uint64_t frequency_hz;
  uint64_t uptime_ms;
};

struct memory_monitor_info {
  uint64_t total_bytes;
  uint64_t used_bytes;
  uint64_t available_bytes;
  uint64_t framebuffer_bytes;
};

#define CPU_CORE_MAX_COUNT 16

struct cpu_core_entry {
  uint32_t id;
  uint32_t online;
  uint64_t total_ticks;
  uint64_t idle_ticks;
};

struct cpu_core_info {
  uint32_t count;
  uint32_t reserved;
  struct cpu_core_entry cores[CPU_CORE_MAX_COUNT];
};

#define PROCESS_MONITOR_NAME_CAPACITY 32
#define PROCESS_MONITOR_STATE_READY 1
#define PROCESS_MONITOR_STATE_RUNNING 2
#define PROCESS_MONITOR_STATE_EXITED 3

struct process_monitor_info {
  uint32_t pid;
  uint32_t parent_pid;
  uint32_t state;
  int32_t exit_code;
  uint32_t cpu_percent;
  uint32_t reserved;
  uint64_t runtime_ms;
  uint64_t resident_bytes;
  char name[PROCESS_MONITOR_NAME_CAPACITY];
};

struct disk_monitor_info {
  uint32_t device_count;
  uint32_t operational_count;
  uint64_t total_bytes;
};
