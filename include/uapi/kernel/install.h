// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 *
 * Установка системы на диск: запрос, прогресс, учётки.
 */
#pragma once
#include <stdint.h>

#define INSTALL_HOSTNAME_MAX 64
#define INSTALL_USER_MAX 32
#define INSTALL_GECOS_MAX 64
#define INSTALL_HASH_MAX 128
#define INSTALL_FIRST_UID 1000
#define INSTALL_USERS_MAX 8
#define INSTALL_WHEEL_GID 10
#define INSTALL_NETDEV_GID 11

struct install_user {
  char name[INSTALL_USER_MAX];
  char gecos[INSTALL_GECOS_MAX];
  char hash[INSTALL_HASH_MAX];
  uint32_t uid;
  uint32_t admin;
};

struct install_account_request {
  uint32_t present;
  uint32_t user_count;
  char hostname[INSTALL_HOSTNAME_MAX];
  char root_hash[INSTALL_HASH_MAX];
  struct install_user users[INSTALL_USERS_MAX];
  char timezone[32];
};

struct install_start_request {
  char device[32];
  char serial[32];
  uint8_t fs_type;
  uint8_t reserved[3];
  struct install_account_request accounts;
};

#define INSTALL_STAGE_CAPACITY 48
#define INSTALL_LOG_CAPACITY 16

struct install_status {
  uint32_t state;
  uint32_t progress;
  int32_t result;
  char stage[INSTALL_STAGE_CAPACITY];
};

struct install_log_entry {
  uint32_t progress;
  char stage[INSTALL_STAGE_CAPACITY];
};

struct install_log {
  uint32_t count;
  struct install_log_entry entries[INSTALL_LOG_CAPACITY];
};
