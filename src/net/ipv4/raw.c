// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 */
#include <kernel/sync/spinlock.h>
#include <lib/string.h>
#include <mm/kmalloc.h>
#include <net/checksum.h>
#include <net/icmp.h>
#include <net/inet.h>
#include <net/ip.h>
#include <net/proc.h>
#include <net/raw.h>
#include <uapi/kernel/errno.h>

struct raw_sock {
  struct inet_sock inet;
  uint32_t icmp_filter;
};

static spinlock_t raw_lock = SPINLOCK_INIT;
static struct sock *raw_list;

static struct raw_sock *raw_sk(struct sock *sk) { return (struct raw_sock *)sk; }

static bool matches(struct sock *sk, uint8_t protocol, uint32_t source,
                    uint32_t destination, int32_t iif) {
  struct inet_sock *inet = inet_sk(sk);
  if (sk->protocol != protocol || (sk->flags & SOCK_DEAD))
    return false;
  if (inet->rcv_saddr && inet->rcv_saddr != destination)
    return false;
  if (inet->daddr && inet->daddr != source)
    return false;
  if (sk->bound_dev_if && iif && sk->bound_dev_if != iif)
    return false;
  return true;
}

static bool filtered(struct sock *sk, const struct net_buffer *buffer) {
  if (sk->protocol != IPPROTO_ICMP)
    return false;
  const uint8_t *icmp = buffer->transport_header;
  if ((uint32_t)(buffer->data + buffer->length - icmp) < 1U)
    return true;
  uint8_t type = icmp[0];
  return type < 32 && (raw_sk(sk)->icmp_filter & (1U << type));
}

bool raw_local_deliver(struct net_buffer *buffer, uint8_t protocol) {
  if (!__atomic_load_n(&raw_list, __ATOMIC_ACQUIRE))
    return false;
  const struct ip_cb *cb = IPCB(buffer);
  bool delivered = false;
  uint64_t irq = spin_lock_irqsave(&raw_lock);
  for (struct sock *sk = raw_list; sk; sk = sk->list_next) {
    if (!matches(sk, protocol, cb->source, cb->destination, cb->iif) ||
        filtered(sk, buffer))
      continue;
    delivered = true;
    struct net_buffer *copy = net_buffer_copy(buffer);
    if (!copy) {
      __atomic_fetch_add(&sk->drops, 1, __ATOMIC_RELAXED);
      continue;
    }
    uint32_t shift = (uint32_t)(copy->data - copy->network_header);
    copy->data = copy->network_header;
    copy->length += shift;
    if (!sock_queue_rcv(sk, copy))
      net_buffer_release(copy);
  }
  spin_unlock_irqrestore(&raw_lock, irq);
  return delivered;
}

void raw_icmp_error(const struct icmp_error_info *error) {
  if (!__atomic_load_n(&raw_list, __ATOMIC_ACQUIRE) || !error->error)
    return;
  uint64_t irq = spin_lock_irqsave(&raw_lock);
  for (struct sock *sk = raw_list; sk; sk = sk->list_next) {
    if (!matches(sk, error->protocol, error->destination, error->source, 0))
      continue;
    if (inet_sk(sk)->recverr || error->fatal)
      sk_set_error(sk, error->error);
  }
  spin_unlock_irqrestore(&raw_lock, irq);
}

static int32_t raw_init_sock(struct sock *sk) {
  if (sk->protocol == IPPROTO_RAW)
    inet_sk(sk)->hdrincl = true;
  uint64_t irq = spin_lock_irqsave(&raw_lock);
  sk->list_next = raw_list;
  sk->list_prev = 0;
  if (raw_list)
    raw_list->list_prev = sk;
  __atomic_store_n(&raw_list, sk, __ATOMIC_RELEASE);
  spin_unlock_irqrestore(&raw_lock, irq);
  sock_hold(sk);
  return 0;
}

static void raw_unhash(struct sock *sk) {
  bool linked = false;
  uint64_t irq = spin_lock_irqsave(&raw_lock);
  if (sk->list_prev || raw_list == sk) {
    if (sk->list_prev)
      sk->list_prev->list_next = sk->list_next;
    else
      raw_list = sk->list_next;
    if (sk->list_next)
      sk->list_next->list_prev = sk->list_prev;
    sk->list_next = sk->list_prev = 0;
    linked = true;
  }
  spin_unlock_irqrestore(&raw_lock, irq);
  if (linked)
    sock_put(sk);
}

static void raw_close(struct sock *sk) {
  sock_set_flag(sk, SOCK_DEAD, true);
  raw_unhash(sk);
}

static int32_t raw_bind(struct sock *sk, const void *address, uint32_t length) {
  uint32_t host;
  uint16_t port;
  int32_t status = inet_address_read(address, length, &host, &port);
  if (status)
    return status;
  if (host && inet_addr_type(host) != RTN_LOCAL && !ipv4_is_loopback(host) &&
      inet_addr_type(host) != RTN_BROADCAST && !ipv4_is_multicast(host))
    return -KERR_ADDRNOTAVAIL;
  mutex_lock(&sk->lock);
  inet_sk(sk)->rcv_saddr = inet_sk(sk)->saddr = host;
  mutex_unlock(&sk->lock);
  return 0;
}

static int64_t raw_sendmsg(struct sock *sk, struct net_msghdr *msg,
                           uint64_t length, uint32_t flags, bool nonblock) {
  (void)flags;
  (void)nonblock;
  struct inet_sock *inet = inet_sk(sk);
  if (length > IP_MAX_PACKET)
    return -KERR_MSGSIZE;
  uint32_t destination;
  if (msg->name) {
    uint16_t ignored;
    int32_t status = inet_address_read(msg->name, msg->namelen, &destination, &ignored);
    if (status)
      return status;
  } else {
    if (!inet->daddr)
      return -KERR_DESTADDRREQ;
    destination = inet->daddr;
  }
  bool hdrincl = inet->hdrincl;
  if (!hdrincl && length + IP_HEADER_MIN > IP_MAX_PACKET)
    return -KERR_MSGSIZE;
  struct net_buffer *buffer = net_buffer_alloc((uint32_t)length);
  if (!buffer)
    return -KERR_NOBUFS;
  struct iov_iter iter;
  iov_iter_init(&iter, msg);
  uint8_t *data = net_buffer_append(buffer, (uint32_t)length);
  if (copy_from_iter(data, length, &iter) != length) {
    net_buffer_release(buffer);
    return -KERR_FAULT;
  }
  if (sk->protocol == IPPROTO_ICMP && !hdrincl && length >= ICMP_HEADER_LENGTH &&
      data[0] == ICMP_ECHO)
    NET_INC(icmp_statistics, OutEchos);
  struct rtable route;
  int32_t status = ip_route_output(destination, inet->saddr, sk->bound_dev_if, &route);
  if (status) {
    net_buffer_release(buffer);
    return status;
  }
  status = ip_send_sk(sk, buffer, destination, (uint8_t)sk->protocol, &route);
  return status ? status : (int64_t)length;
}

static int64_t raw_recvmsg(struct sock *sk, struct net_msghdr *msg,
                           uint64_t length, uint32_t flags, bool nonblock) {
  int32_t error;
  mutex_lock(&sk->lock);
  struct net_buffer *buffer = skb_recv_datagram(sk, flags, nonblock, &error);
  mutex_unlock(&sk->lock);
  if (!buffer)
    return error;
  uint64_t copy = buffer->length < length ? buffer->length : length;
  struct iov_iter iter;
  iov_iter_init(&iter, msg);
  (void)copy_to_iter(buffer->data, copy, &iter);
  msg->flags = copy < buffer->length ? MSG_TRUNC : 0;
  if (msg->name)
    inet_address_write(msg->name, &msg->namelen, IPCB(buffer)->source, 0);
  ip_cmsg_recv(msg, sk, buffer);
  int64_t result = (flags & MSG_TRUNC) ? (int64_t)buffer->length : (int64_t)copy;
  net_buffer_release(buffer);
  return result;
}

static int32_t raw_setsockopt(struct sock *sk, int32_t level, int32_t name,
                              const void *value, uint32_t length) {
  if (level != SOL_RAW || name != ICMP_FILTER)
    return -KERR_NOPROTOOPT;
  if (sk->protocol != IPPROTO_ICMP)
    return -KERR_OPNOTSUPP;
  uint32_t filter = 0;
  memcpy(&filter, value, length < sizeof(filter) ? length : sizeof(filter));
  raw_sk(sk)->icmp_filter = filter;
  return 0;
}

static int32_t raw_getsockopt(struct sock *sk, int32_t level, int32_t name,
                              void *value, uint32_t *length) {
  if (level != SOL_RAW || name != ICMP_FILTER)
    return -KERR_NOPROTOOPT;
  if (sk->protocol != IPPROTO_ICMP)
    return -KERR_OPNOTSUPP;
  uint32_t n = *length < sizeof(uint32_t) ? *length : (uint32_t)sizeof(uint32_t);
  memcpy(value, &raw_sk(sk)->icmp_filter, n);
  *length = n;
  return 0;
}

static int32_t raw_connect(struct sock *sk, const void *address, uint32_t length,
                           bool nonblock) {
  return ip4_datagram_connect(sk, address, length, nonblock);
}

static int32_t raw_pending(struct sock *sk) {
  struct net_buffer *head = net_buffer_queue_peek(&sk->receive_queue);
  int32_t value = head ? (int32_t)head->length : 0;
  net_buffer_release(head);
  return value;
}

struct proto raw_prot = {
    .name = "RAW",
    .obj_size = sizeof(struct raw_sock),
    .init = raw_init_sock,
    .close = raw_close,
    .bind = raw_bind,
    .connect = raw_connect,
    .setsockopt = raw_setsockopt,
    .getsockopt = raw_getsockopt,
    .sendmsg = raw_sendmsg,
    .recvmsg = raw_recvmsg,
    .poll = datagram_poll,
    .pending = raw_pending,
    .unhash = raw_unhash,
};

static void show_raw(struct seq_out *out) {
  seq_printf(out, "  sl  local_address rem_address   st tx_queue rx_queue drops uid pid\n");
  uint32_t line = 0;
  uint64_t irq = spin_lock_irqsave(&raw_lock);
  for (struct sock *sk = raw_list; sk; sk = sk->list_next) {
    struct inet_sock *inet = inet_sk(sk);
    seq_printf(out, "%4u: %08X:%04X %08X:0000 07 00000000:%08X %u %u %u\n", line++,
               inet_htonl(inet->rcv_saddr), sk->protocol, inet_htonl(inet->daddr),
               sk->receive_queue.bytes, sk->drops, sk->owner_uid, sk->owner_pid);
  }
  spin_unlock_irqrestore(&raw_lock, irq);
}

static struct proc_dir_entry raw_entry = {.name = "raw", .show = show_raw};

void raw_init(void) { proc_net_register(&raw_entry); }
