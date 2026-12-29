// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 *
 * ioctl для устройств-файлов. Терминал пока живёт отдельно, в tty_ioctl.
 */
#include <drivers/chardev.h>
#include <kernel/process/fdtable.h>
#include <kernel/process/ofd.h>
#include <uapi/kernel/errno.h>

long sys_ioctl(uint64_t fd, uint64_t request, uint64_t argument, uint64_t a4,
               uint64_t a5, uint64_t a6) {
  (void)a4;
  (void)a5;
  (void)a6;
  int32_t object = fd_object((int32_t)fd);
  if (object < 0)
    return -KERR_BADF;
  /* Пока мы внутри, соседний поток может закрыть этот fd. Держим ссылку, чтобы
   * устройство не освободили прямо под нами. */
  ofd_ref(object);
  int32_t device = ofd_device_id(object);
  long result = device < 0 ? -KERR_NOTTY
                           : chardev_ioctl(device, (uint32_t)request, argument);
  ofd_release(object);
  return result;
}
