// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 *
 * ioctl для устройств-файлов. Терминал пока живёт отдельно, в tty_ioctl.
 */
#include <drivers/chardev.h>
#include <kernel/process/fdtable.h>
#include <kernel/process/ofd.h>
#include <lib/string.h>
#include <net/socket.h>
#include <uapi/kernel/errno.h>
#include <uapi/kernel/fd.h>
#include <uapi/kernel/tty.h>
#include "../common.h"

long sys_ioctl(uint64_t fd, uint64_t request, uint64_t argument, uint64_t a4,
               uint64_t a5, uint64_t a6) {
  (void)a4;
  (void)a5;
  (void)a6;
  int32_t object = fd_object((int32_t)fd);
  if (object < 0)
    return -KERR_BADF;
  if ((uint32_t)request == TTY_FIONREAD && ofd_kind_of(object) != FD_KIND_DEVICE) {
    int32_t pending = ofd_pending(object);
    if (pending < 0)
      return pending;
    if (!writable((void *)(uintptr_t)argument, sizeof(pending)))
      return -KERR_FAULT;
    memcpy((void *)(uintptr_t)argument, &pending, sizeof(pending));
    return 0;
  }
  int32_t socket = ofd_socket_id(object);
  if (socket >= 0) {
    if (!writable((void *)(uintptr_t)argument, sizeof(int32_t)))
      return -KERR_FAULT;
    return sock_ioctl(socket, (uint32_t)request, argument);
  }
  int32_t device = ofd_device_hold(object);
  if (device < 0)
    return -KERR_NOTTY;
  long result = chardev_ioctl(device, (uint32_t)request, argument);
  ofd_release(object);
  return result;
}
