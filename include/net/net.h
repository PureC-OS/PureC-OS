// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>

struct net_periodic {
  struct net_periodic *next;
  const char *name;
  void (*run)(uint64_t now_ms);
  uint32_t period_ms;
  uint64_t due_ms;
};

bool net_service_init(void);
bool net_service_start(void);
bool net_service_is_ready(void);
void net_service_thread(void *argument);
void net_register_periodic(struct net_periodic *periodic);
void net_run_periodic(uint64_t now_ms);
void net_wake_service(void);
uint64_t net_now_ms(void);
