// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 */
#pragma once
#include <kernel/sync/mutex.h>
#include <kernel/sync/waitqueue.h>
#include <net/buffer.h>
#include <stdbool.h>
#include <stdint.h>

#define AF_UNSPEC 0
#define AF_UNIX 1
#define AF_INET 2
#define AF_INET6 10
#define AF_NETLINK 16
#define AF_PACKET 17
#define AF_MAX 46

#define SOCK_STREAM 1
#define SOCK_DGRAM 2
#define SOCK_RAW 3
#define SOCK_SEQPACKET 5
#define SOCK_TYPE_MASK 0xFU
#define SOCK_NONBLOCK 04000U
#define SOCK_CLOEXEC 02000000U

#define SOL_SOCKET 1
#define SO_DEBUG 1
#define SO_REUSEADDR 2
#define SO_TYPE 3
#define SO_ERROR 4
#define SO_DONTROUTE 5
#define SO_BROADCAST 6
#define SO_SNDBUF 7
#define SO_RCVBUF 8
#define SO_KEEPALIVE 9
#define SO_OOBINLINE 10
#define SO_LINGER 13
#define SO_REUSEPORT 15
#define SO_RCVLOWAT 18
#define SO_SNDLOWAT 19
#define SO_RCVTIMEO 20
#define SO_SNDTIMEO 21
#define SO_BINDTODEVICE 25
#define SO_TIMESTAMP 29
#define SO_ACCEPTCONN 30
#define SO_SNDBUFFORCE 32
#define SO_RCVBUFFORCE 33
#define SO_PROTOCOL 38
#define SO_DOMAIN 39

#define MSG_OOB 0x1U
#define MSG_PEEK 0x2U
#define MSG_DONTROUTE 0x4U
#define MSG_CTRUNC 0x8U
#define MSG_TRUNC 0x20U
#define MSG_DONTWAIT 0x40U
#define MSG_EOR 0x80U
#define MSG_WAITALL 0x100U
#define MSG_ERRQUEUE 0x2000U
#define MSG_NOSIGNAL 0x4000U
#define MSG_MORE 0x8000U

#define SHUT_RD 0
#define SHUT_WR 1
#define SHUT_RDWR 2
#define RCV_SHUTDOWN 1U
#define SEND_SHUTDOWN 2U

#define SOCK_DEAD 0x1U
#define SOCK_BROADCAST_FLAG 0x2U
#define SOCK_REUSEADDR_FLAG 0x4U
#define SOCK_REUSEPORT_FLAG 0x8U
#define SOCK_KEEPALIVE_FLAG 0x10U
#define SOCK_DEBUG_FLAG 0x20U
#define SOCK_LINGER_FLAG 0x40U
#define SOCK_DONTROUTE_FLAG 0x80U
#define SOCK_TIMESTAMP_FLAG 0x100U
#define SOCK_KERNEL_FLAG 0x200U
#define SOCK_RCVBUF_LOCK 0x400U
#define SOCK_SNDBUF_LOCK 0x800U

#define SOCK_DEFAULT_RCVBUF (2U * 1024U * 1024U)
#define SOCK_DEFAULT_SNDBUF (208U * 1024U)
#define SOCK_MAX_BUF (32U * 1024U * 1024U)
#define SOCK_MIN_BUF 2304U

#define SOCK_STATE_LISTEN 10

#define SS_UNCONNECTED 1
#define SS_CONNECTING 2
#define SS_CONNECTED 3
#define SS_DISCONNECTING 4

struct net_iovec {
  uint64_t base;
  uint64_t length;
};

struct net_msghdr {
  void *name;
  uint32_t namelen;
  const struct net_iovec *iov;
  uint64_t iov_count;
  void *control;
  uint64_t controllen;
  uint32_t flags;
};

struct iov_iter {
  const struct net_iovec *iov;
  uint64_t count;
  uint64_t index;
  uint64_t offset;
  uint64_t remaining;
};

void iov_iter_init(struct iov_iter *iter, const struct net_msghdr *msg);
uint64_t copy_from_iter(void *destination, uint64_t length, struct iov_iter *iter);
uint64_t copy_to_iter(const void *source, uint64_t length, struct iov_iter *iter);
uint64_t msg_total_length(const struct net_msghdr *msg);

struct sock;
struct socket;

struct proto {
  const char *name;
  uint32_t obj_size;
  int32_t (*init)(struct sock *sk);
  void (*destroy)(struct sock *sk);
  void (*close)(struct sock *sk);
  int32_t (*bind)(struct sock *sk, const void *address, uint32_t length);
  int32_t (*connect)(struct sock *sk, const void *address, uint32_t length,
                     bool nonblock);
  int32_t (*disconnect)(struct sock *sk);
  struct sock *(*accept)(struct sock *sk, bool nonblock, int32_t *error);
  int32_t (*listen)(struct sock *sk, int32_t backlog);
  int32_t (*shutdown)(struct sock *sk, int32_t how);
  int32_t (*setsockopt)(struct sock *sk, int32_t level, int32_t name,
                        const void *value, uint32_t length);
  int32_t (*getsockopt)(struct sock *sk, int32_t level, int32_t name,
                        void *value, uint32_t *length);
  int64_t (*sendmsg)(struct sock *sk, struct net_msghdr *msg, uint64_t length,
                     uint32_t flags, bool nonblock);
  int64_t (*recvmsg)(struct sock *sk, struct net_msghdr *msg, uint64_t length,
                     uint32_t flags, bool nonblock);
  uint32_t (*poll)(struct sock *sk);
  int32_t (*pending)(struct sock *sk);
  int32_t (*ioctl)(struct sock *sk, uint32_t command, uint64_t argument);
  void (*unhash)(struct sock *sk);
};

struct proto_ops {
  int32_t family;
  int32_t (*release)(struct socket *sock);
  int32_t (*bind)(struct socket *sock, const void *address, uint32_t length);
  int32_t (*connect)(struct socket *sock, const void *address, uint32_t length,
                     bool nonblock);
  int32_t (*accept)(struct socket *sock, struct socket *fresh, bool nonblock);
  int32_t (*getname)(struct socket *sock, void *address, uint32_t *length,
                     bool peer);
  uint32_t (*poll)(struct socket *sock);
  int32_t (*ioctl)(struct socket *sock, uint32_t command, uint64_t argument);
  int32_t (*listen)(struct socket *sock, int32_t backlog);
  int32_t (*shutdown)(struct socket *sock, int32_t how);
  int32_t (*setsockopt)(struct socket *sock, int32_t level, int32_t name,
                        const void *value, uint32_t length);
  int32_t (*getsockopt)(struct socket *sock, int32_t level, int32_t name,
                        void *value, uint32_t *length);
  int64_t (*sendmsg)(struct socket *sock, struct net_msghdr *msg,
                     uint64_t length, uint32_t flags, bool nonblock);
  int64_t (*recvmsg)(struct socket *sock, struct net_msghdr *msg,
                     uint64_t length, uint32_t flags, bool nonblock);
  int32_t (*pending)(struct socket *sock);
};

struct net_proto_family {
  int32_t family;
  int32_t (*create)(struct socket *sock, int32_t protocol, bool kernel);
};

struct socket {
  int32_t id;
  uint32_t refs;
  int16_t type;
  uint8_t state;
  uint32_t owner_pid;
  const struct proto_ops *ops;
  struct sock *sk;
};

struct sock {
  uint16_t family;
  uint16_t type;
  uint16_t protocol;
  uint8_t state;
  uint8_t shutdown;
  uint32_t refcount;
  mutex_t lock;
  struct wait_queue wq;
  struct net_buffer_queue receive_queue;
  int32_t err;
  int32_t err_soft;
  uint32_t flags;
  uint32_t rcvbuf;
  uint32_t sndbuf;
  uint32_t rcvlowat;
  uint32_t rcvtimeo_ms;
  uint32_t sndtimeo_ms;
  uint32_t linger_seconds;
  int32_t bound_dev_if;
  uint32_t owner_uid;
  uint32_t owner_pid;
  uint32_t drops;
  struct socket *socket;
  struct proto *prot;
  struct sock *hash_next;
  struct sock *list_next;
  struct sock *list_prev;
};

void sock_core_init(void);
struct sock *sk_alloc(int32_t family, struct proto *prot);
void sock_init_data(struct socket *sock, struct sock *sk);
void sock_hold(struct sock *sk);
void sock_put(struct sock *sk);
void sock_orphan(struct sock *sk);
void sk_wake(struct sock *sk);
void sk_set_error(struct sock *sk, int32_t error);
int32_t sock_error(struct sock *sk);
bool sock_flag(const struct sock *sk, uint32_t flag);
void sock_set_flag(struct sock *sk, uint32_t flag, bool on);
uint64_t sock_rcv_deadline(const struct sock *sk, bool nonblock);
uint64_t sock_snd_deadline(const struct sock *sk, bool nonblock);
int32_t sk_wait(struct sock *sk, uint64_t deadline,
                bool (*ready)(struct sock *sk, void *argument), void *argument);
bool sock_queue_rcv(struct sock *sk, struct net_buffer *buffer);
struct net_buffer *skb_recv_datagram(struct sock *sk, uint32_t flags,
                                     bool nonblock, int32_t *error);
uint32_t datagram_poll(struct sock *sk);
int32_t sock_setsockopt(struct sock *sk, int32_t name, const void *value,
                        uint32_t length);
int32_t sock_getsockopt(struct sock *sk, int32_t name, void *value,
                        uint32_t *length);
bool net_capable_admin(void);
bool net_capable_raw(void);
bool net_capable_bind(uint16_t port);
