// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 */
#include <fs/vfs/vfs_path.h>
#include <kernel/process/process.h>
#include <kernel/syscall/syscall.h>
#include <mm/swap.h>
#include <uapi/kernel/errno.h>
#include "../common.h"

static int64_t swap_path(uint64_t pointer, char *path, uint32_t capacity) {
  if (!privileged(PROCESS_CAP_STORAGE_ADMIN))
    return -KERR_PERM;
  const char *user = (const char *)(uintptr_t)pointer;
  if (!readable_string(user))
    return -KERR_FAULT;
  return process_resolve_path(user, path, capacity) < 0 ? -KERR_NAMETOOLONG : 0;
}

long sys_swapon(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5,
                uint64_t a6) {
  (void)a3;
  (void)a4;
  (void)a5;
  (void)a6;
  char path[VFS_PATH_MAX];
  int64_t status = swap_path(a1, path, sizeof(path));
  return status < 0 ? status : swap_on(path, (uint32_t)a2);
}

long sys_swapoff(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4,
                 uint64_t a5, uint64_t a6) {
  (void)a2;
  (void)a3;
  (void)a4;
  (void)a5;
  (void)a6;
  char path[VFS_PATH_MAX];
  int64_t status = swap_path(a1, path, sizeof(path));
  return status < 0 ? status : swap_off(path);
}
