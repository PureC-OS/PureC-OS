// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 */
#include <lib/kconfig.h>
#include <lib/string.h>
#include <uapi/kernel/errno.h>
#include <uapi/kernel/fd.h>
#include <uapi/net/net.h>
#include <uapi/net/socket.h>
#include <net/inetdevice.h>
#include <net/ipconfig.h>
#include <net/netdevice.h>
#include <net/ping.h>
#include <net/socket.h>
#include <net/sockstat.h>
#include <kernel/ipc/unix.h>
#include <kernel/process/process.h>
#include <kernel/process/fdtable.h>
#include <kernel/process/ofd.h>
#include <mm/kmalloc.h>
#include "../common.h"

#define SOCKADDR_MAX 128U
#define OPTION_INLINE 128U

static int32_t socket_of_fd(int32_t fd)
{
  int32_t id = fd_socket_id(fd);
  if (id >= 0)
    return id;
  return fd_ctl(fd, FD_CTL_KIND, 0) < 0 ? -KERR_BADF : -KERR_NOTSOCK;
}

static int64_t socket_copy_address(uint64_t address_pointer,
                                   uint64_t length_pointer,
                                   const void *address, uint32_t length)
{
  if (!address_pointer || !length_pointer)
    return 0;
  if (!writable((void *)(uintptr_t)length_pointer, sizeof(uint32_t)))
    return -KERR_FAULT;
  uint32_t capacity = *(uint32_t *)(uintptr_t)length_pointer;
  uint32_t copy = capacity < length ? capacity : length;
  if (copy && !writable((void *)(uintptr_t)address_pointer, copy))
    return -KERR_FAULT;
  if (copy)
    memcpy((void *)(uintptr_t)address_pointer, address, copy);
  *(uint32_t *)(uintptr_t)length_pointer = length;
  return 0;
}

static int64_t socket_read_address(uint64_t pointer, uint64_t length,
                                   uint8_t *out, uint32_t *out_length)
{
  if (!pointer || length < 2 || length > SOCKADDR_MAX)
    return -KERR_INVAL;
  if (!readable((const void *)(uintptr_t)pointer, length))
    return -KERR_FAULT;
  memset(out, 0, SOCKADDR_MAX);
  memcpy(out, (const void *)(uintptr_t)pointer, length);
  *out_length = (uint32_t)length;
  return 0;
}

#define MSG_IOV_MAX 1024
#define MSG_IOV_INLINE 16
#define UNIX_ADDRESS_FAMILY 1

static int32_t unix_of_fd(int32_t fd)
{
  int32_t object = fd_object(fd);
  return object < 0 ? -1 : ofd_unix_id(object);
}

static int64_t unix_copy_address(uint64_t address_pointer,
                                 uint64_t length_pointer, const uint8_t *name,
                                 uint32_t length)
{
  if (!address_pointer || !length_pointer)
    return 0;
  if (!writable((void *)(uintptr_t)length_pointer, sizeof(uint32_t)))
    return -KERR_FAULT;
  uint32_t capacity = *(uint32_t *)(uintptr_t)length_pointer;
  uint8_t buffer[2 + UNIX_PATH_MAX + 1] = {UNIX_ADDRESS_FAMILY, 0};
  if (length > UNIX_PATH_MAX + 1)
    length = UNIX_PATH_MAX + 1;
  memcpy(buffer + 2, name, length);
  uint32_t total = 2 + length;
  uint32_t copy = capacity < total ? capacity : total;
  if (copy && !writable((void *)(uintptr_t)address_pointer, copy))
    return -KERR_FAULT;
  if (copy)
    memcpy((void *)(uintptr_t)address_pointer, buffer, copy);
  *(uint32_t *)(uintptr_t)length_pointer = total;
  return 0;
}

static int64_t unix_read_address(uint64_t pointer, uint64_t length,
                                 uint8_t *name, uint32_t *name_length)
{
  if (length < 2 || length > 2 + UNIX_PATH_MAX)
    return -KERR_INVAL;
  if (!readable((const void *)(uintptr_t)pointer, length))
    return -KERR_FAULT;
  const uint8_t *source = (const uint8_t *)(uintptr_t)pointer;
  if (source[0] != UNIX_ADDRESS_FAMILY || source[1] != 0)
    return -KERR_AFNOSUPPORT;
  *name_length = (uint32_t)(length - 2);
  memcpy(name, source + 2, *name_length);
  return 0;
}

static int64_t unix_sock_listen(int32_t fd, int32_t id, uint64_t a2, uint64_t a3, uint64_t a4)
{
  bool nonblock = fd_nonblocking(fd);
  (void)nonblock;
  (void)a2;
  (void)a3;
  (void)a4;
  return unix_listen(id, (int32_t)a2);
}

static int64_t unix_sock_accept(int32_t fd, int32_t id, uint64_t a2, uint64_t a3, uint64_t a4)
{
  bool nonblock = fd_nonblocking(fd);
  (void)nonblock;
  (void)a2;
  (void)a3;
  (void)a4;
  int32_t child;
  int32_t result = unix_accept(id, nonblock, &child);
  if (result < 0)
    return result;
  uint8_t name[UNIX_PATH_MAX + 1];
  int32_t length = unix_name(child, true, name, sizeof(name));
  int32_t opened = fd_install_unix(
      child, (uint32_t)a4 & (SOCK_NONBLOCK | SOCK_CLOEXEC));
  if (opened < 0)
    return opened;
  (void)unix_copy_address(a2, a3, name, length < 0 ? 0 : (uint32_t)length);
  return opened;
}

static int64_t unix_sock_shutdown(int32_t fd, int32_t id, uint64_t a2, uint64_t a3, uint64_t a4)
{
  bool nonblock = fd_nonblocking(fd);
  (void)nonblock;
  (void)a2;
  (void)a3;
  (void)a4;
  return unix_shutdown(id, (int32_t)a2);
}

static int64_t unix_sock_sockname(int32_t fd, int32_t id, uint64_t a2, uint64_t a3, uint64_t a4)
{
  bool nonblock = fd_nonblocking(fd);
  (void)nonblock;
  (void)a2;
  (void)a3;
  (void)a4;
  uint8_t name[UNIX_PATH_MAX + 1];
  int32_t length = unix_name(id, a4 != 0, name, sizeof(name));
  if (length < 0)
    return length;
  return unix_copy_address(a2, a3, name, (uint32_t)length);
}

static int64_t unix_sock_setsockopt(int32_t fd, int32_t id, uint64_t a2, uint64_t a3, uint64_t a4)
{
  bool nonblock = fd_nonblocking(fd);
  (void)nonblock;
  (void)a2;
  (void)a3;
  (void)a4;
  return 0;
}

static int64_t unix_sock_getsockopt(int32_t fd, int32_t id, uint64_t a2, uint64_t a3, uint64_t a4)
{
  bool nonblock = fd_nonblocking(fd);
  (void)nonblock;
  (void)a2;
  (void)a3;
  (void)a4;
  if (!writable((void *)(uintptr_t)a4, sizeof(uint32_t)))
    return -KERR_FAULT;
  uint32_t length = *(uint32_t *)(uintptr_t)a4;
  if (length > 64 || (length && !writable((void *)(uintptr_t)a3, length)))
    return -KERR_FAULT;
  uint8_t value[64] = {0};
  uint32_t value_length = sizeof(int32_t);
  int32_t level = (int32_t)(a2 >> 32);
  int32_t name = (int32_t)(uint32_t)a2;
  if (level != KSOL_SOCKET)
    return -KERR_NOPROTOOPT;
  if (name == SO_TYPE)
    *(int32_t *)value = UNIX_TYPE_STREAM;
  else if (name == SO_ERROR)
    *(int32_t *)value = 0;
  else if (name == SO_SNDBUF || name == SO_RCVBUF)
    *(int32_t *)value = 16384;
  else if (name == KSO_PEERCRED)
  {
    struct unix_cred cred;
    int32_t status = unix_peer_cred(id, &cred);
    if (status < 0)
      return status;
    memcpy(value, &cred, sizeof(cred));
    value_length = sizeof(cred);
  }
  else
    return -KERR_NOPROTOOPT;
  if (value_length < length)
    length = value_length;
  memcpy((void *)(uintptr_t)a3, value, length);
  *(uint32_t *)(uintptr_t)a4 = length;
  return 0;
}

static int64_t unix_bind_socket(int32_t fd, int32_t id, uint64_t a2, uint64_t a3, uint64_t a4)
{
  (void)fd;
  (void)a4;
  uint8_t name[UNIX_PATH_MAX + 1];
  uint32_t length = 0;
  int64_t status = unix_read_address(a2, a3, name, &length);
  if (status < 0)
    return status;
  return unix_bind(id, name, length);
}

static int64_t unix_connect_socket(int32_t fd, int32_t id, uint64_t a2, uint64_t a3, uint64_t a4)
{
  (void)a4;
  bool nonblock = fd_nonblocking(fd);
  uint8_t name[UNIX_PATH_MAX + 1];
  uint32_t length = 0;
  int64_t status = unix_read_address(a2, a3, name, &length);
  if (status < 0)
    return status;
  return unix_connect(id, name, length, nonblock);
}

static int64_t unix_send_socket(int32_t fd, int32_t id, uint64_t a2, uint64_t a3, uint64_t a4)
{
  bool nonblock = fd_nonblocking(fd);
  if (a3 > 0x7FFFFFFFULL)
    return -KERR_INVAL;
  struct unix_iov iov = {a2, a3};
  if (!readable((const void *)(uintptr_t)a2, a3))
    return -KERR_FAULT;
  return unix_send(id, &iov, 1, 0, 0, nonblock, (uint32_t)a4);
}

static int64_t unix_recv_socket(int32_t fd, int32_t id, uint64_t a2, uint64_t a3, uint64_t a4)
{
  bool nonblock = fd_nonblocking(fd);
  if (a3 > 0x7FFFFFFFULL)
    return -KERR_INVAL;
  struct unix_iov iov = {a2, a3};
  if (!writable((void *)(uintptr_t)a2, a3))
    return -KERR_FAULT;
  return unix_recv(id, &iov, 1, 0, 0, 0, 0, nonblock, (uint32_t)a4);
}

static int64_t message_header_load(uint64_t pointer, struct kernel_msghdr *msg,
                                   struct unix_iov *inline_iov,
                                   struct unix_iov **iov, bool for_write)
{
  bool ok = for_write ? writable((void *)(uintptr_t)pointer, sizeof(*msg))
                      : readable((const void *)(uintptr_t)pointer, sizeof(*msg));
  if (!ok)
    return -KERR_FAULT;
  memcpy(msg, (const void *)(uintptr_t)pointer, sizeof(*msg));
  if (msg->iov_count > MSG_IOV_MAX)
    return -KERR_MSGSIZE;
  *iov = inline_iov;
  if (msg->iov_count > MSG_IOV_INLINE)
    *iov = kmalloc(msg->iov_count * sizeof(**iov));
  return *iov ? 0 : -KERR_NOMEM;
}

static int64_t message_iov_load(const struct kernel_msghdr *msg,
                                struct unix_iov *iov, bool for_write)
{
  if (msg->iov_count &&
      !readable((const void *)(uintptr_t)msg->iov, msg->iov_count * sizeof(*iov)))
    return -KERR_FAULT;
  if (msg->iov_count)
    memcpy(iov, (const void *)(uintptr_t)msg->iov, msg->iov_count * sizeof(*iov));
  uint64_t total = 0;
  for (uint64_t i = 0; i < msg->iov_count; i++)
  {
    if (iov[i].length > 0x7FFFFFFFULL)
      return -KERR_INVAL;
    total += iov[i].length;
    if (total > 0x7FFFFFFFULL)
      return -KERR_INVAL;
    if (!iov[i].length)
      continue;
    bool ok = for_write ? writable((void *)(uintptr_t)iov[i].base, iov[i].length)
                        : readable((const void *)(uintptr_t)iov[i].base, iov[i].length);
    if (!ok)
      return -KERR_FAULT;
  }
  return 0;
}

static int64_t inet_sendmsg_loaded(int32_t socket_id, const struct kernel_msghdr *msg,
                                   const struct unix_iov *iov, bool nonblock,
                                   uint32_t flags)
{
  uint8_t name[SOCKADDR_MAX];
  uint32_t name_length = 0;
  if (msg->name && msg->name_length)
  {
    int64_t status = socket_read_address(msg->name, msg->name_length, name, &name_length);
    if (status < 0)
      return status;
  }
  struct net_msghdr kmsg = {.name = name_length ? name : 0,
                            .namelen = name_length,
                            .iov = (const struct net_iovec *)iov,
                            .iov_count = msg->iov_count,
                            .control = (void *)(uintptr_t)msg->control,
                            .controllen = msg->control_length};
  return sock_sendmsg(socket_id, &kmsg, flags, nonblock);
}

static int64_t inet_recvmsg_loaded(int32_t socket_id, struct kernel_msghdr *msg,
                                   const struct unix_iov *iov, bool nonblock,
                                   uint32_t flags)
{
  uint8_t name[SOCKADDR_MAX];
  memset(name, 0, sizeof(name));
  uint32_t room = msg->name ? msg->name_length : 0;
  if (room > SOCKADDR_MAX)
    room = SOCKADDR_MAX;
  if (room && !writable((void *)(uintptr_t)msg->name, room))
    return -KERR_FAULT;
  struct net_msghdr kmsg = {.name = msg->name ? name : 0,
                            .namelen = SOCKADDR_MAX,
                            .iov = (const struct net_iovec *)iov,
                            .iov_count = msg->iov_count,
                            .control = (void *)(uintptr_t)msg->control,
                            .controllen = msg->control_length};
  int64_t received = sock_recvmsg(socket_id, &kmsg, flags, nonblock);
  if (received < 0)
    return received;
  uint32_t used = msg->name ? kmsg.namelen : 0;
  if (room && used)
    memcpy((void *)(uintptr_t)msg->name, name, used < room ? used : room);
  msg->name_length = used;
  msg->control_length = msg->control ? kmsg.controllen : 0;
  msg->flags = (int32_t)kmsg.flags;
  return received;
}

static int64_t sendmsg_loaded(int32_t fd, uint64_t message_pointer,
                              struct kernel_msghdr msg, struct unix_iov *iov,
                              uint32_t flags)
{
  (void)message_pointer;
  int64_t loaded = message_iov_load(&msg, iov, false);
  if (loaded < 0)
    return loaded;
  bool nonblock = fd_nonblocking(fd);
  int32_t object = fd_object(fd);
  if (object < 0)
    return -KERR_BADF;
  int32_t unix_id = ofd_unix_id(object);
  if (unix_id >= 0)
  {
    int32_t ofds[UNIX_FDS_PER_MESSAGE];
    uint32_t ofd_count = 0;
    if (msg.control && msg.control_length >= sizeof(struct kernel_cmsghdr))
    {
      if (!readable((const void *)(uintptr_t)msg.control, msg.control_length))
        return -KERR_FAULT;
      const uint8_t *control = (const uint8_t *)(uintptr_t)msg.control;
      uint64_t offset = 0;
      int64_t failure = 0;
      while (!failure && offset + sizeof(struct kernel_cmsghdr) <= msg.control_length)
      {
        struct kernel_cmsghdr header;
        memcpy(&header, control + offset, sizeof(header));
        if (header.length < sizeof(header) ||
            offset + header.length > msg.control_length)
        {
          failure = -KERR_INVAL;
          break;
        }
        if (header.level == KSOL_SOCKET && header.type == KSCM_RIGHTS)
        {
          uint64_t count = (header.length - sizeof(header)) / sizeof(int32_t);
          for (uint64_t i = 0; i < count; i++)
          {
            int32_t passed;
            memcpy(&passed, control + offset + sizeof(header) + i * sizeof(int32_t),
                   sizeof(passed));
            int32_t passed_object = fd_object(passed);
            if (passed_object < 0)
            {
              failure = -KERR_BADF;
              break;
            }
            if (ofd_count >= UNIX_FDS_PER_MESSAGE)
            {
              failure = -KERR_INVAL;
              break;
            }
            ofd_ref(passed_object);
            ofds[ofd_count++] = passed_object;
          }
        }
        offset += (header.length + 7) & ~7ULL;
      }
      if (failure)
      {
        for (uint32_t i = 0; i < ofd_count; i++)
          ofd_release(ofds[i]);
        return failure;
      }
    }
    int64_t sent = unix_send(unix_id, iov, (uint32_t)msg.iov_count, ofds,
                             ofd_count, nonblock, flags);
    if (sent <= 0)
      for (uint32_t i = 0; i < ofd_count; i++)
        ofd_release(ofds[i]);
    return sent;
  }
  int32_t socket_id = ofd_socket_id(object);
  if (socket_id < 0)
    return -KERR_NOTSOCK;
  return inet_sendmsg_loaded(socket_id, &msg, iov, nonblock, flags);
}

static int64_t sendmsg_syscall(int32_t fd, uint64_t message_pointer,
                               uint32_t flags)
{
  struct kernel_msghdr msg;
  struct unix_iov inline_iov[MSG_IOV_INLINE];
  struct unix_iov *iov = 0;
  int64_t result = message_header_load(message_pointer, &msg, inline_iov, &iov, false);
  if (!result)
    result = sendmsg_loaded(fd, message_pointer, msg, iov, flags);
  if (iov != inline_iov)
    kfree(iov);
  return result;
}

static int64_t recvmsg_loaded(int32_t fd, uint64_t message_pointer,
                              struct kernel_msghdr msg, struct unix_iov *iov,
                              uint32_t flags)
{
  int64_t loaded = message_iov_load(&msg, iov, true);
  if (loaded < 0)
    return loaded;
  if (msg.control && msg.control_length &&
      !writable((void *)(uintptr_t)msg.control, msg.control_length))
    return -KERR_FAULT;
  bool nonblock = fd_nonblocking(fd);
  int32_t object = fd_object(fd);
  if (object < 0)
    return -KERR_BADF;
  int32_t unix_id = ofd_unix_id(object);
  int64_t received;
  int32_t out_flags = 0;
  uint64_t control_used = 0;
  uint32_t name_used = 0;
  if (unix_id >= 0)
  {
    int32_t ofds[UNIX_FDS_PER_MESSAGE];
    uint32_t ofd_count = 0;
    bool truncated = false;
    uint32_t capacity = 0;
    if (msg.control && msg.control_length > sizeof(struct kernel_cmsghdr))
    {
      capacity = (uint32_t)((msg.control_length - sizeof(struct kernel_cmsghdr)) /
                            sizeof(int32_t));
      if (capacity > UNIX_FDS_PER_MESSAGE)
        capacity = UNIX_FDS_PER_MESSAGE;
    }
    received = unix_recv(unix_id, iov, (uint32_t)msg.iov_count, ofds,
                         &ofd_count, &truncated, capacity, nonblock, flags);
    if (received < 0)
      return received;
    if (ofd_count)
    {
      uint32_t installed = 0;
      int32_t fds[UNIX_FDS_PER_MESSAGE];
      uint32_t install_flags =
          (flags & KMSG_CMSG_CLOEXEC) ? SOCK_CLOEXEC : 0;
      for (uint32_t i = 0; i < ofd_count; i++)
      {
        int32_t installed_fd = fd_install_ofd(ofds[i], install_flags);
        if (installed_fd < 0)
          truncated = true;
        else
          fds[installed++] = installed_fd;
      }
      if (installed)
      {
        struct kernel_cmsghdr header = {
            sizeof(header) + installed * sizeof(int32_t), KSOL_SOCKET,
            KSCM_RIGHTS};
        uint8_t *control = (uint8_t *)(uintptr_t)msg.control;
        memcpy(control, &header, sizeof(header));
        memcpy(control + sizeof(header), fds, installed * sizeof(int32_t));
        control_used = (header.length + 7) & ~7ULL;
      }
    }
    if (truncated)
      out_flags |= KMSG_CTRUNC;
  }
  else
  {
    int32_t socket_id = ofd_socket_id(object);
    if (socket_id < 0)
      return -KERR_NOTSOCK;
    received = inet_recvmsg_loaded(socket_id, &msg, iov, nonblock, flags);
    if (received < 0)
      return received;
    memcpy((void *)(uintptr_t)message_pointer, &msg, sizeof(msg));
    return received;
  }
  msg.name_length = name_used;
  msg.control_length = control_used;
  msg.flags = out_flags;
  memcpy((void *)(uintptr_t)message_pointer, &msg, sizeof(msg));
  return received;
}

static int64_t recvmsg_syscall(int32_t fd, uint64_t message_pointer,
                               uint32_t flags)
{
  struct kernel_msghdr msg;
  struct unix_iov inline_iov[MSG_IOV_INLINE];
  struct unix_iov *iov = 0;
  int64_t result = message_header_load(message_pointer, &msg, inline_iov, &iov, true);
  if (!result)
    result = recvmsg_loaded(fd, message_pointer, msg, iov, flags);
  if (iov != inline_iov)
    kfree(iov);
  return result;
}

static int64_t socketpair_syscall(uint64_t domain, uint64_t type_flags,
                                  uint64_t protocol, uint64_t pair_pointer)
{
  (void)protocol;
  if (domain != UNIX_ADDRESS_FAMILY)
    return -KERR_AFNOSUPPORT;
  if (!writable((void *)(uintptr_t)pair_pointer, 2 * sizeof(int32_t)))
    return -KERR_FAULT;
  int32_t ids[2];
  int32_t status = unix_pair((int32_t)(type_flags & SOCK_TYPE_MASK), ids);
  if (status < 0)
    return status;
  uint32_t flags = (uint32_t)type_flags & (SOCK_NONBLOCK | SOCK_CLOEXEC);
  int32_t first = fd_install_unix(ids[0], flags);
  if (first < 0)
  {
    unix_release(ids[1]);
    return first;
  }
  int32_t second = fd_install_unix(ids[1], flags);
  if (second < 0)
  {
    (void)fd_close(first);
    return second;
  }
  int32_t *out = (int32_t *)(uintptr_t)pair_pointer;
  out[0] = first;
  out[1] = second;
  return 0;
}

long sys_socket(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4,
         uint64_t a5, uint64_t a6)
{
  (void)a4;
  (void)a5;
  (void)a6;
  uint32_t type_flags = (uint32_t)a2;
  uint32_t fd_flags = type_flags & (SOCK_NONBLOCK | SOCK_CLOEXEC);
  if (a1 == UNIX_ADDRESS_FAMILY)
  {
    int32_t unix_id = unix_create((int32_t)(type_flags & SOCK_TYPE_MASK));
    if (unix_id < 0)
      return unix_id;
    return fd_install_unix(unix_id, fd_flags);
  }
  int32_t id = sock_create((int32_t)a1, (int32_t)(type_flags & SOCK_TYPE_MASK),
                           (int32_t)a3);
  if (id < 0)
    return id;
  int32_t opened = fd_install_socket(id, fd_flags);
  if (opened < 0)
    sock_release(id);
  return opened;
}

long sys_socketpair(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4,
         uint64_t a5, uint64_t a6)
{
  (void)a5;
  (void)a6;
  return socketpair_syscall(a1, a2, a3, a4);
}

long sys_bind(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4,
         uint64_t a5, uint64_t a6)
{
  (void)a5;
  (void)a6;
  int32_t fd = (int32_t)a1;
  int32_t unix_id = unix_of_fd(fd);
  if (unix_id >= 0)
    return unix_bind_socket(fd, unix_id, a2, a3, a4);
  int32_t id = socket_of_fd(fd);
  if (id < 0)
    return id;
  uint8_t address[SOCKADDR_MAX];
  uint32_t length;
  int64_t copied = socket_read_address(a2, a3, address, &length);
  if (copied < 0)
    return copied;
  return sock_bind(id, address, length);
}

long sys_connect(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4,
         uint64_t a5, uint64_t a6)
{
  (void)a5;
  (void)a6;
  int32_t fd = (int32_t)a1;
  int32_t unix_id = unix_of_fd(fd);
  if (unix_id >= 0)
    return unix_connect_socket(fd, unix_id, a2, a3, a4);
  int32_t id = socket_of_fd(fd);
  if (id < 0)
    return id;
  uint8_t address[SOCKADDR_MAX];
  uint32_t length;
  int64_t copied = socket_read_address(a2, a3, address, &length);
  if (copied < 0)
    return copied;
  return sock_connect(id, address, length, fd_nonblocking(fd));
}

long sys_listen(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4,
         uint64_t a5, uint64_t a6)
{
  (void)a5;
  (void)a6;
  int32_t fd = (int32_t)a1;
  int32_t unix_id = unix_of_fd(fd);
  if (unix_id >= 0)
    return unix_sock_listen(fd, unix_id, a2, a3, a4);
  int32_t id = socket_of_fd(fd);
  return id < 0 ? id : sock_listen(id, (int32_t)a2);
}

long sys_accept(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4,
         uint64_t a5, uint64_t a6)
{
  (void)a5;
  (void)a6;
  int32_t fd = (int32_t)a1;
  int32_t unix_id = unix_of_fd(fd);
  if (unix_id >= 0)
    return unix_sock_accept(fd, unix_id, a2, a3, a4);
  int32_t id = socket_of_fd(fd);
  if (id < 0)
    return id;
  uint8_t address[SOCKADDR_MAX];
  uint32_t length = sizeof(address);
  int32_t child;
  int32_t result = sock_accept(id, fd_nonblocking(fd), &child, address, &length);
  if (result < 0)
    return result;
  int32_t opened = fd_install_socket(child, (uint32_t)a4 & (SOCK_NONBLOCK | SOCK_CLOEXEC));
  if (opened < 0)
  {
    sock_release(child);
    return opened;
  }
  (void)socket_copy_address(a2, a3, address, length);
  return opened;
}

long sys_sock_shutdown(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4,
         uint64_t a5, uint64_t a6)
{
  (void)a5;
  (void)a6;
  int32_t fd = (int32_t)a1;
  int32_t unix_id = unix_of_fd(fd);
  if (unix_id >= 0)
    return unix_sock_shutdown(fd, unix_id, a2, a3, a4);
  int32_t id = socket_of_fd(fd);
  return id < 0 ? id : sock_shutdown(id, (int32_t)a2);
}

long sys_sockname(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4,
         uint64_t a5, uint64_t a6)
{
  (void)a5;
  (void)a6;
  int32_t fd = (int32_t)a1;
  int32_t unix_id = unix_of_fd(fd);
  if (unix_id >= 0)
    return unix_sock_sockname(fd, unix_id, a2, a3, a4);
  int32_t id = socket_of_fd(fd);
  if (id < 0)
    return id;
  uint8_t address[SOCKADDR_MAX];
  uint32_t length = sizeof(address);
  int32_t result = sock_getname(id, address, &length, a4 != 0);
  if (result < 0)
    return result;
  return socket_copy_address(a2, a3, address, length);
}

long sys_setsockopt(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4,
         uint64_t a5, uint64_t a6)
{
  (void)a5;
  (void)a6;
  int32_t fd = (int32_t)a1;
  int32_t unix_id = unix_of_fd(fd);
  if (unix_id >= 0)
    return unix_sock_setsockopt(fd, unix_id, a2, a3, a4);
  int32_t id = socket_of_fd(fd);
  if (id < 0)
    return id;
  if (a4 > 0x10000ULL || (a4 && !readable((const void *)(uintptr_t)a3, a4)))
    return -KERR_FAULT;
  uint8_t inline_value[OPTION_INLINE];
  uint8_t *value = a4 > sizeof(inline_value) ? kmalloc(a4) : inline_value;
  if (!value)
    return -KERR_NOMEM;
  if (a4)
    memcpy(value, (const void *)(uintptr_t)a3, a4);
  int32_t result = sock_setopt(id, (int32_t)(a2 >> 32), (int32_t)(uint32_t)a2, value,
                               (uint32_t)a4);
  if (value != inline_value)
    kfree(value);
  return result;
}

long sys_getsockopt(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4,
         uint64_t a5, uint64_t a6)
{
  (void)a5;
  (void)a6;
  int32_t fd = (int32_t)a1;
  int32_t unix_id = unix_of_fd(fd);
  if (unix_id >= 0)
    return unix_sock_getsockopt(fd, unix_id, a2, a3, a4);
  int32_t id = socket_of_fd(fd);
  if (id < 0)
    return id;
  if (!writable((void *)(uintptr_t)a4, sizeof(uint32_t)))
    return -KERR_FAULT;
  uint32_t length = *(uint32_t *)(uintptr_t)a4;
  if (length > 0x10000U || (length && !writable((void *)(uintptr_t)a3, length)))
    return -KERR_FAULT;
  uint8_t inline_value[OPTION_INLINE];
  uint8_t *value = length > sizeof(inline_value) ? kzalloc(length) : inline_value;
  if (!value)
    return -KERR_NOMEM;
  if (value == inline_value)
    memset(inline_value, 0, sizeof(inline_value));
  int32_t result = sock_getopt(id, (int32_t)(a2 >> 32), (int32_t)(uint32_t)a2, value,
                               &length);
  if (result >= 0)
  {
    memcpy((void *)(uintptr_t)a3, value, length);
    *(uint32_t *)(uintptr_t)a4 = length;
  }
  if (value != inline_value)
    kfree(value);
  return result < 0 ? result : 0;
}

static int64_t inet_send_plain(int32_t fd, int32_t id, uint64_t data, uint64_t length,
                               uint32_t flags, uint64_t address_pointer,
                               uint64_t address_length)
{
  if (length > 0x7FFFFFFFULL)
    return -KERR_INVAL;
  if (length && !readable((const void *)(uintptr_t)data, length))
    return -KERR_FAULT;
  uint8_t address[SOCKADDR_MAX];
  uint32_t name_length = 0;
  if (address_pointer)
  {
    int64_t status = socket_read_address(address_pointer,
                                         address_length ? address_length : 16,
                                         address, &name_length);
    if (status < 0)
      return status;
  }
  struct net_iovec iov = {data, length};
  struct net_msghdr msg = {.name = name_length ? address : 0,
                           .namelen = name_length,
                           .iov = &iov,
                           .iov_count = 1};
  return sock_sendmsg(id, &msg, flags, fd_nonblocking(fd));
}

static int64_t inet_recv_plain(int32_t fd, int32_t id, uint64_t data, uint64_t length,
                               uint32_t flags, uint64_t address_pointer,
                               uint64_t length_pointer)
{
  if (length > 0x7FFFFFFFULL)
    return -KERR_INVAL;
  if (length && !writable((void *)(uintptr_t)data, length))
    return -KERR_FAULT;
  uint8_t address[SOCKADDR_MAX];
  memset(address, 0, sizeof(address));
  struct net_iovec iov = {data, length};
  struct net_msghdr msg = {.name = address_pointer ? address : 0,
                           .namelen = sizeof(address),
                           .iov = &iov,
                           .iov_count = 1};
  int64_t received = sock_recvmsg(id, &msg, flags, fd_nonblocking(fd));
  if (received < 0 || !address_pointer)
    return received;
  if (length_pointer)
  {
    int64_t status = socket_copy_address(address_pointer, length_pointer, address,
                                         msg.namelen);
    if (status < 0)
      return status;
  }
  else if (msg.namelen && writable((void *)(uintptr_t)address_pointer, 16))
  {
    memcpy((void *)(uintptr_t)address_pointer, address, msg.namelen < 16 ? msg.namelen : 16);
  }
  return received;
}

long sys_sendto(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4,
         uint64_t a5, uint64_t a6)
{
  int32_t fd = (int32_t)a1;
  int32_t unix_id = unix_of_fd(fd);
  if (unix_id >= 0)
    return unix_send_socket(fd, unix_id, a2, a3, a4);
  int32_t id = socket_of_fd(fd);
  if (id < 0)
    return id;
  return inet_send_plain(fd, id, a2, a3, (uint32_t)a4, a5, a6);
}

long sys_recvfrom(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4,
         uint64_t a5, uint64_t a6)
{
  int32_t fd = (int32_t)a1;
  int32_t unix_id = unix_of_fd(fd);
  if (unix_id >= 0)
    return unix_recv_socket(fd, unix_id, a2, a3, a4);
  int32_t id = socket_of_fd(fd);
  if (id < 0)
    return id;
  return inet_recv_plain(fd, id, a2, a3, (uint32_t)a4, a5, a6);
}

long sys_sock_send(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4,
         uint64_t a5, uint64_t a6)
{
  (void)a5;
  (void)a6;
  int32_t fd = (int32_t)a1;
  int32_t unix_id = unix_of_fd(fd);
  if (unix_id >= 0)
    return unix_send_socket(fd, unix_id, a2, a3, a4);
  int32_t id = socket_of_fd(fd);
  if (id < 0)
    return id;
  return inet_send_plain(fd, id, a2, a3, (uint32_t)a4, 0, 0);
}

long sys_sock_recv(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4,
         uint64_t a5, uint64_t a6)
{
  (void)a5;
  (void)a6;
  int32_t fd = (int32_t)a1;
  int32_t unix_id = unix_of_fd(fd);
  if (unix_id >= 0)
    return unix_recv_socket(fd, unix_id, a2, a3, a4);
  int32_t id = socket_of_fd(fd);
  if (id < 0)
    return id;
  return inet_recv_plain(fd, id, a2, a3, (uint32_t)a4, 0, 0);
}

long sys_sendmsg(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4,
         uint64_t a5, uint64_t a6)
{
  (void)a4;
  (void)a5;
  (void)a6;
  return sendmsg_syscall((int32_t)a1, a2, (uint32_t)a3);
}

long sys_recvmsg(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4,
         uint64_t a5, uint64_t a6)
{
  (void)a4;
  (void)a5;
  (void)a6;
  return recvmsg_syscall((int32_t)a1, a2, (uint32_t)a3);
}

#define LEGACY_TCP_SYSCALL(name)                                               \
  long name(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5,   \
            uint64_t a6)                                                       \
  {                                                                            \
    (void)a1;                                                                  \
    (void)a2;                                                                  \
    (void)a3;                                                                  \
    (void)a4;                                                                  \
    (void)a5;                                                                  \
    (void)a6;                                                                  \
    return -KERR_NOSYS;                                                        \
  }

LEGACY_TCP_SYSCALL(sys_tcp_socket)
LEGACY_TCP_SYSCALL(sys_tcp_connect)
LEGACY_TCP_SYSCALL(sys_tcp_listen)
LEGACY_TCP_SYSCALL(sys_tcp_accept)
LEGACY_TCP_SYSCALL(sys_tcp_send)
LEGACY_TCP_SYSCALL(sys_tcp_recv)
LEGACY_TCP_SYSCALL(sys_tcp_close)
LEGACY_TCP_SYSCALL(sys_tcp_abort)
LEGACY_TCP_SYSCALL(sys_tcp_info)
LEGACY_TCP_SYSCALL(sys_dns_resolve)

long sys_net_ping(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4,
         uint64_t a5, uint64_t a6)
{
  (void)a3;
  (void)a4;
  (void)a5;
  (void)a6;
  const struct network_ping_request *user_request =
      (const struct network_ping_request *)(uintptr_t)a1;
  struct network_ping_result *user_result =
      (struct network_ping_result *)(uintptr_t)a2;
  if (!readable(user_request, sizeof(*user_request)) ||
      !writable(user_result, sizeof(*user_result)))
    return -1;
  struct network_ping_request request = *user_request;
  request.target[sizeof(request.target) - 1] = '\0';
  if (!request.target[0] || request.timeout_ms > 30000)
    return NET_PING_INVALID;
  struct net_ping_reply reply;
  enum net_ping_status status = net_ping_target(
      request.target, request.sequence, request.timeout_ms, &reply);
  if (status != NET_PING_OK)
    return status;
  user_result->address = reply.address;
  user_result->round_trip_ms = reply.round_trip_ms;
  user_result->sequence = reply.sequence;
  user_result->ttl = reply.ttl;
  user_result->reserved = 0;
  return NET_PING_OK;
}

long sys_net_if_list(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4,
         uint64_t a5, uint64_t a6)
{
  (void)a3;
  (void)a4;
  (void)a5;
  (void)a6;
  struct net_if_info *buffer = (struct net_if_info *)(uintptr_t)a1;
  uint32_t capacity = (uint32_t)a2;
  if (capacity > NET_IF_MAX_COUNT)
    return -1;
  if (capacity && !writable(buffer, capacity * sizeof(*buffer)))
    return -1;
  uint32_t total = net_device_count();
  if (total > NET_IF_MAX_COUNT)
    total = NET_IF_MAX_COUNT;
  if (capacity == 0)
    return (int64_t)total;
  uint32_t copy = total < capacity ? total : capacity;
  struct net_device *dev = net_device_first();
  for (uint32_t i = 0; i < copy && dev; i++, dev = net_device_next(dev))
  {
    struct net_if_info info;
    memset(&info, 0, sizeof(info));
    strncpy(info.name, dev->name, sizeof(info.name) - 1);
    memcpy(info.mac, dev->mac, 6);
    info.mtu = dev->mtu;
    info.link_up = netif_carrier_ok(dev) ? 1 : 0;
    struct ipv4_interface_config cfg;
    if (ipv4_get_config(dev, &cfg))
    {
      info.has_ip = 1;
      info.ip_address = cfg.address;
      info.netmask = cfg.netmask;
      info.gateway = cfg.gateway;
    }
    info.dns_server = inet_get_dns(dev);
    info.dhcp_bound = dhcp_is_bound(dev) ? 1 : 0;
    info.rx_packets = dev->stats.rx_packets;
    info.tx_packets = dev->stats.tx_packets;
    info.rx_bytes = dev->stats.rx_bytes;
    info.tx_bytes = dev->stats.tx_bytes;
    info.rx_dropped = dev->stats.rx_dropped + dev->stats.rx_errors;
    info.tx_dropped = dev->stats.tx_dropped + dev->stats.tx_errors;
    buffer[i] = info;
  }
  return (int64_t)copy;
}

long sys_net_configure(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4,
         uint64_t a5, uint64_t a6)
{
  (void)a2;
  (void)a3;
  (void)a4;
  (void)a5;
  (void)a6;
  if (!net_capable_admin())
    return -KERR_PERM;
  const struct net_if_config *user = (const struct net_if_config *)(uintptr_t)a1;
  if (!readable(user, sizeof(*user)))
    return -KERR_FAULT;
  struct net_if_config cfg = *user;
  cfg.name[sizeof(cfg.name) - 1] = '\0';
  struct net_device *dev = dev_get_by_name(cfg.name);
  if (!dev)
    return -KERR_NODEV;
  switch (cfg.op)
  {
  case NET_CFG_SET_IPV4:
    if (!cfg.address || !cfg.netmask)
      return -KERR_INVAL;
    return ipv4_configure(dev, cfg.address, cfg.netmask, cfg.gateway) ? 0 : -KERR_INVAL;
  case NET_CFG_CLEAR_IPV4:
    if (netif_is_loopback(dev))
      return -KERR_PERM;
    return ipv4_unconfigure(dev) ? 0 : -KERR_INVAL;
  case NET_CFG_SET_DNS:
    return inet_set_dns(dev, cfg.dns) ? 0 : -KERR_INVAL;
  case NET_CFG_DHCP_START:
    if (!IS_ENABLED(CONFIG_IP_PNP_DHCP))
      return -KERR_NOSYS;
    if (netif_is_loopback(dev))
      return -KERR_INVAL;
    return dhcp_start(dev) ? 0 : -KERR_BUSY;
  case NET_CFG_DHCP_STOP:
    if (!IS_ENABLED(CONFIG_IP_PNP_DHCP))
      return -KERR_NOSYS;
    return dhcp_stop(dev) ? 0 : -KERR_INVAL;
  default:
    return -KERR_INVAL;
  }
}

long sys_net_sockets(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4,
         uint64_t a5, uint64_t a6)
{
  (void)a4;
  (void)a5;
  (void)a6;
  struct net_socket_entry *out = (struct net_socket_entry *)(uintptr_t)a1;
  uint32_t capacity = (uint32_t)a2;
  if (capacity == 0 || capacity > NET_SOCKETS_MAX)
    return -KERR_INVAL;
  if (!writable(out, capacity * sizeof(*out)))
    return -KERR_FAULT;
  int32_t count = net_socket_list(out, capacity, (uint32_t)a3);
  uint32_t self_uid = process_current_uid();
  if (self_uid != 0)
    for (int32_t i = 0; i < count; i++)
      if (!(out[i].flags & NET_SOCK_FLAG_KERNEL) && out[i].pid && out[i].uid != self_uid)
      {
        out[i].pid = 0;
        out[i].fd = 0;
        memset(out[i].process, 0, sizeof(out[i].process));
      }
  return count;
}
