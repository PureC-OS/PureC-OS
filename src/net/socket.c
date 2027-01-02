// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 */
#include <kernel/process/process.h>
#include <kernel/sync/mutex.h>
#include <kernel/sync/spinlock.h>
#include <lib/string.h>
#include <mm/kmalloc.h>
#include <net/socket.h>
#include <uapi/kernel/errno.h>
#include <uapi/kernel/fd.h>

static const struct net_proto_family *families[AF_MAX];
static spinlock_t table_lock = SPINLOCK_INIT;
static struct socket **table;
static uint32_t table_capacity;
static uint32_t table_hint;

void sock_init(void) { sock_core_init(); }

void sock_register(const struct net_proto_family *family) {
  if (family->family >= 0 && family->family < AF_MAX)
    __atomic_store_n(&families[family->family], family, __ATOMIC_RELEASE);
}

static struct socket *socket_alloc(int32_t type) {
  struct socket *sock = kzalloc(sizeof(*sock));
  if (!sock)
    return 0;
  sock->id = -1;
  sock->refs = 1;
  sock->type = (int16_t)type;
  sock->state = SS_UNCONNECTED;
  sock->owner_pid = (uint32_t)process_current_pid();
  return sock;
}

static void socket_free(struct socket *sock) {
  if (sock->ops && sock->ops->release)
    (void)sock->ops->release(sock);
  kfree(sock);
}

static int32_t install(struct socket *sock) {
  uint64_t flags = spin_lock_irqsave(&table_lock);
  for (uint32_t pass = 0; pass < 2; pass++) {
    for (uint32_t i = pass ? 0 : table_hint; i < table_capacity; i++) {
      if (table[i])
        continue;
      table[i] = sock;
      sock->id = (int32_t)i;
      table_hint = i + 1;
      spin_unlock_irqrestore(&table_lock, flags);
      return (int32_t)i;
    }
  }
  spin_unlock_irqrestore(&table_lock, flags);
  uint32_t fresh_capacity = table_capacity ? table_capacity * 2U : 64U;
  if (fresh_capacity > 0x7FFFFFFFU)
    return -KERR_NFILE;
  struct socket **fresh = kzalloc(fresh_capacity * sizeof(*fresh));
  if (!fresh)
    return -KERR_NOMEM;
  flags = spin_lock_irqsave(&table_lock);
  if (table_capacity < fresh_capacity) {
    if (table_capacity)
      memcpy(fresh, table, table_capacity * sizeof(*fresh));
    struct socket **old = table;
    table = fresh;
    table_capacity = fresh_capacity;
    fresh = old;
  }
  spin_unlock_irqrestore(&table_lock, flags);
  kfree(fresh);
  return install(sock);
}

struct socket *sockfd_lookup(int32_t id) {
  struct socket *sock = 0;
  uint64_t flags = spin_lock_irqsave(&table_lock);
  if (id >= 0 && (uint32_t)id < table_capacity && table[id]) {
    sock = table[id];
    sock->refs++;
  }
  spin_unlock_irqrestore(&table_lock, flags);
  return sock;
}

void sockfd_put(struct socket *sock) {
  if (!sock)
    return;
  uint64_t flags = spin_lock_irqsave(&table_lock);
  bool last = --sock->refs == 0;
  spin_unlock_irqrestore(&table_lock, flags);
  if (last)
    socket_free(sock);
}

static int32_t create_socket(struct socket *sock, int32_t family,
                             int32_t protocol, bool kernel) {
  if (family < 0 || family >= AF_MAX)
    return -KERR_AFNOSUPPORT;
  const struct net_proto_family *pf =
      __atomic_load_n(&families[family], __ATOMIC_ACQUIRE);
  if (!pf)
    return -KERR_AFNOSUPPORT;
  return pf->create(sock, protocol, kernel);
}

struct socket *sock_create_kern(int32_t family, int32_t type, int32_t protocol,
                                int32_t *error) {
  struct socket *sock = socket_alloc(type & (int32_t)SOCK_TYPE_MASK);
  if (!sock) {
    *error = -KERR_NOMEM;
    return 0;
  }
  *error = create_socket(sock, family, protocol, true);
  if (*error) {
    kfree(sock);
    return 0;
  }
  if (sock->sk)
    sock_set_flag(sock->sk, SOCK_KERNEL_FLAG, true);
  return sock;
}

void sock_release_kern(struct socket *sock) { sockfd_put(sock); }

int32_t sock_create(int32_t family, int32_t type, int32_t protocol) {
  struct socket *sock = socket_alloc(type & (int32_t)SOCK_TYPE_MASK);
  if (!sock)
    return -KERR_NOMEM;
  int32_t status = create_socket(sock, family, protocol, false);
  if (status) {
    kfree(sock);
    return status;
  }
  int32_t id = install(sock);
  if (id < 0)
    socket_free(sock);
  return id;
}

void sock_release(int32_t id) {
  struct socket *sock = 0;
  uint64_t flags = spin_lock_irqsave(&table_lock);
  if (id >= 0 && (uint32_t)id < table_capacity && table[id]) {
    sock = table[id];
    table[id] = 0;
    if ((uint32_t)id < table_hint)
      table_hint = (uint32_t)id;
  }
  spin_unlock_irqrestore(&table_lock, flags);
  sockfd_put(sock);
}

int32_t sock_family(int32_t id) {
  struct socket *sock = sockfd_lookup(id);
  int32_t family = sock ? sock->ops->family : -KERR_NOTSOCK;
  sockfd_put(sock);
  return family;
}

int32_t sock_type(int32_t id) {
  struct socket *sock = sockfd_lookup(id);
  int32_t type = sock ? sock->type : -KERR_NOTSOCK;
  sockfd_put(sock);
  return type;
}

#define WITH_SOCKET(id, expression)                                            \
  do {                                                                         \
    struct socket *sock = sockfd_lookup(id);                                   \
    if (!sock)                                                                 \
      return -KERR_BADF;                                                       \
    int64_t result_ = (expression);                                            \
    sockfd_put(sock);                                                          \
    return result_;                                                            \
  } while (0)

int32_t sock_bind(int32_t id, const void *address, uint32_t length) {
  WITH_SOCKET(id, sock->ops->bind ? sock->ops->bind(sock, address, length)
                                  : -KERR_OPNOTSUPP);
}

int32_t sock_connect(int32_t id, const void *address, uint32_t length,
                     bool nonblock) {
  WITH_SOCKET(id, sock->ops->connect
                      ? sock->ops->connect(sock, address, length, nonblock)
                      : -KERR_OPNOTSUPP);
}

int32_t sock_listen(int32_t id, int32_t backlog) {
  WITH_SOCKET(id, sock->ops->listen ? sock->ops->listen(sock, backlog)
                                    : -KERR_OPNOTSUPP);
}

int32_t sock_accept(int32_t id, bool nonblock, int32_t *fresh_id, void *address,
                    uint32_t *length) {
  struct socket *sock = sockfd_lookup(id);
  if (!sock)
    return -KERR_BADF;
  int32_t status = -KERR_OPNOTSUPP;
  if (sock->ops->accept) {
    struct socket *fresh = socket_alloc(sock->type);
    status = fresh ? 0 : -KERR_NOMEM;
    if (!status) {
      fresh->ops = sock->ops;
      status = sock->ops->accept(sock, fresh, nonblock);
      if (status) {
        fresh->ops = 0;
        kfree(fresh);
      }
    }
    if (!status && address && length)
      (void)fresh->ops->getname(fresh, address, length, true);
    if (!status) {
      int32_t installed = install(fresh);
      if (installed < 0) {
        socket_free(fresh);
        status = installed;
      } else {
        *fresh_id = installed;
      }
    }
  }
  sockfd_put(sock);
  return status;
}

int32_t sock_getname(int32_t id, void *address, uint32_t *length, bool peer) {
  WITH_SOCKET(id, sock->ops->getname
                      ? sock->ops->getname(sock, address, length, peer)
                      : -KERR_OPNOTSUPP);
}

int32_t sock_shutdown(int32_t id, int32_t how) {
  if (how < SHUT_RD || how > SHUT_RDWR)
    return -KERR_INVAL;
  WITH_SOCKET(id, sock->ops->shutdown ? sock->ops->shutdown(sock, how)
                                      : -KERR_OPNOTSUPP);
}

int32_t sock_setopt(int32_t id, int32_t level, int32_t name, const void *value,
                    uint32_t length) {
  WITH_SOCKET(id, sock->ops->setsockopt
                      ? sock->ops->setsockopt(sock, level, name, value, length)
                      : -KERR_NOPROTOOPT);
}

int32_t sock_getopt(int32_t id, int32_t level, int32_t name, void *value,
                    uint32_t *length) {
  WITH_SOCKET(id, sock->ops->getsockopt
                      ? sock->ops->getsockopt(sock, level, name, value, length)
                      : -KERR_NOPROTOOPT);
}

int64_t sock_sendmsg(int32_t id, struct net_msghdr *msg, uint32_t flags,
                     bool nonblock) {
  WITH_SOCKET(id, sock->ops->sendmsg
                      ? sock->ops->sendmsg(sock, msg, msg_total_length(msg),
                                           flags, nonblock ||
                                                      (flags & MSG_DONTWAIT))
                      : -KERR_OPNOTSUPP);
}

int64_t sock_recvmsg(int32_t id, struct net_msghdr *msg, uint32_t flags,
                     bool nonblock) {
  WITH_SOCKET(id, sock->ops->recvmsg
                      ? sock->ops->recvmsg(sock, msg, msg_total_length(msg),
                                           flags, nonblock ||
                                                      (flags & MSG_DONTWAIT))
                      : -KERR_OPNOTSUPP);
}

int32_t sock_ioctl(int32_t id, uint32_t command, uint64_t argument) {
  WITH_SOCKET(id, sock->ops->ioctl ? sock->ops->ioctl(sock, command, argument)
                                   : -KERR_NOTTY);
}

int32_t sock_read(int32_t id, void *buffer, uint32_t count, bool nonblock,
                  uint32_t flags) {
  struct net_iovec iov = {(uint64_t)(uintptr_t)buffer, count};
  struct net_msghdr msg = {.iov = &iov, .iov_count = 1};
  return (int32_t)sock_recvmsg(id, &msg, flags, nonblock);
}

int32_t sock_write(int32_t id, const void *buffer, uint32_t count,
                   bool nonblock, uint32_t flags) {
  struct net_iovec iov = {(uint64_t)(uintptr_t)buffer, count};
  struct net_msghdr msg = {.iov = &iov, .iov_count = 1};
  return (int32_t)sock_sendmsg(id, &msg, flags, nonblock);
}

int32_t sock_poll(int32_t id) {
  struct socket *sock = sockfd_lookup(id);
  if (!sock)
    return KPOLLNVAL;
  int32_t mask = sock->ops->poll ? (int32_t)sock->ops->poll(sock) : 0;
  sockfd_put(sock);
  return mask;
}

int32_t sock_pending(int32_t id) {
  WITH_SOCKET(id, sock->ops->pending ? sock->ops->pending(sock) : 0);
}

void sock_poll_register(int32_t id, struct wait_set *set) {
  struct socket *sock = sockfd_lookup(id);
  if (!sock)
    return;
  if (sock->sk)
    wait_set_add(set, &sock->sk->wq);
  sockfd_put(sock);
}

uint64_t sock_poll_generation(int32_t id) {
  struct socket *sock = sockfd_lookup(id);
  uint64_t generation = sock && sock->sk ? wait_queue_wakes(&sock->sk->wq) : 0;
  sockfd_put(sock);
  return generation;
}

int64_t kernel_sendmsg(struct socket *sock, const void *data, uint64_t length,
                       const void *address, uint32_t address_length,
                       uint32_t flags) {
  struct net_iovec iov = {(uint64_t)(uintptr_t)data, length};
  struct net_msghdr msg = {.name = (void *)address,
                           .namelen = address_length,
                           .iov = &iov,
                           .iov_count = 1};
  return sock->ops->sendmsg(sock, &msg, length, flags, (flags & MSG_DONTWAIT) != 0);
}

int64_t kernel_recvmsg(struct socket *sock, void *data, uint64_t length,
                       void *address, uint32_t *address_length, uint32_t flags) {
  struct net_iovec iov = {(uint64_t)(uintptr_t)data, length};
  struct net_msghdr msg = {.name = address,
                           .namelen = address_length ? *address_length : 0,
                           .iov = &iov,
                           .iov_count = 1};
  int64_t result =
      sock->ops->recvmsg(sock, &msg, length, flags, (flags & MSG_DONTWAIT) != 0);
  if (address_length)
    *address_length = msg.namelen;
  return result;
}
