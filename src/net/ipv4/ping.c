// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 */
#include <drivers/interrupts/timer.h>
#include <kernel/random/krandom.h>
#include <kernel/sync/spinlock.h>
#include <lib/string.h>
#include <net/checksum.h>
#include <net/icmp.h>
#include <net/inet.h>
#include <net/inetdevice.h>
#include <net/ip.h>
#include <net/ping.h>
#include <net/proc.h>
#include <net/route.h>
#include <net/socket.h>
#include <uapi/kernel/errno.h>

struct ping_sock {
  struct inet_sock inet;
  uint16_t ident;
  bool bound;
};

static spinlock_t ping_lock = SPINLOCK_INIT;
static struct sock *ping_list;

static struct ping_sock *ping_sk(struct sock *sk) { return (struct ping_sock *)sk; }

static bool ident_used_locked(uint16_t ident) {
  for (struct sock *sk = ping_list; sk; sk = sk->list_next)
    if (ping_sk(sk)->bound && ping_sk(sk)->ident == ident)
      return true;
  return false;
}

static int32_t ping_get_port(struct sock *sk, uint16_t wanted) {
  struct ping_sock *ping = ping_sk(sk);
  uint64_t irq = spin_lock_irqsave(&ping_lock);
  if (ping->bound) {
    spin_unlock_irqrestore(&ping_lock, irq);
    return wanted && wanted != ping->ident ? -KERR_INVAL : 0;
  }
  if (wanted) {
    if (ident_used_locked(wanted)) {
      spin_unlock_irqrestore(&ping_lock, irq);
      return -KERR_ADDRINUSE;
    }
    ping->ident = wanted;
  } else {
    uint16_t start;
    krandom_fill(&start, sizeof(start));
    uint32_t tries = 0;
    while (tries < 65536U && (!start || ident_used_locked(start))) {
      start++;
      tries++;
    }
    if (tries >= 65536U) {
      spin_unlock_irqrestore(&ping_lock, irq);
      return -KERR_ADDRINUSE;
    }
    ping->ident = start;
  }
  ping->bound = true;
  inet_sk(sk)->sport = ping->ident;
  spin_unlock_irqrestore(&ping_lock, irq);
  return 0;
}

static int32_t ping_init_sock(struct sock *sk) {
  uint64_t irq = spin_lock_irqsave(&ping_lock);
  sk->list_next = ping_list;
  sk->list_prev = 0;
  if (ping_list)
    ping_list->list_prev = sk;
  __atomic_store_n(&ping_list, sk, __ATOMIC_RELEASE);
  spin_unlock_irqrestore(&ping_lock, irq);
  sock_hold(sk);
  return 0;
}

static void ping_unhash(struct sock *sk) {
  bool linked = false;
  uint64_t irq = spin_lock_irqsave(&ping_lock);
  if (sk->list_prev || ping_list == sk) {
    if (sk->list_prev)
      sk->list_prev->list_next = sk->list_next;
    else
      ping_list = sk->list_next;
    if (sk->list_next)
      sk->list_next->list_prev = sk->list_prev;
    sk->list_next = sk->list_prev = 0;
    linked = true;
  }
  ping_sk(sk)->bound = false;
  spin_unlock_irqrestore(&ping_lock, irq);
  if (linked)
    sock_put(sk);
}

static void ping_close(struct sock *sk) {
  sock_set_flag(sk, SOCK_DEAD, true);
  ping_unhash(sk);
}

static struct sock *lookup_locked(uint16_t ident, uint32_t local, uint32_t remote,
                                  int32_t iif) {
  for (struct sock *sk = ping_list; sk; sk = sk->list_next) {
    struct inet_sock *inet = inet_sk(sk);
    if (!ping_sk(sk)->bound || ping_sk(sk)->ident != ident || (sk->flags & SOCK_DEAD))
      continue;
    if (inet->rcv_saddr && local && inet->rcv_saddr != local)
      continue;
    if (inet->daddr && remote && inet->daddr != remote)
      continue;
    if (sk->bound_dev_if && iif && sk->bound_dev_if != iif)
      continue;
    return sk;
  }
  return 0;
}

bool ping_rcv(struct net_buffer *buffer) {
  if (buffer->length < ICMP_HEADER_LENGTH)
    return false;
  const struct ip_cb *cb = IPCB(buffer);
  uint16_t ident = net_read_be16(buffer->data + 4);
  uint64_t irq = spin_lock_irqsave(&ping_lock);
  struct sock *sk = lookup_locked(ident, cb->destination, cb->source, cb->iif);
  if (sk)
    sock_hold(sk);
  spin_unlock_irqrestore(&ping_lock, irq);
  if (!sk)
    return false;
  net_buffer_hold(buffer);
  if (!sock_queue_rcv(sk, buffer))
    net_buffer_release(buffer);
  sock_put(sk);
  return true;
}

void ping_err(const struct icmp_error_info *error) {
  if (error->transport_length < ICMP_HEADER_LENGTH || error->transport[0] != ICMP_ECHO)
    return;
  uint16_t ident = net_read_be16(error->transport + 4);
  uint64_t irq = spin_lock_irqsave(&ping_lock);
  struct sock *sk = lookup_locked(ident, error->source, error->destination, 0);
  if (sk && error->error && (inet_sk(sk)->recverr || error->fatal || error->local))
    sk_set_error(sk, error->error);
  spin_unlock_irqrestore(&ping_lock, irq);
}

static int32_t ping_bind(struct sock *sk, const void *address, uint32_t length) {
  uint32_t host;
  uint16_t port;
  int32_t status = inet_address_read(address, length, &host, &port);
  if (status)
    return status;
  if (host && inet_addr_type(host) != RTN_LOCAL && !ipv4_is_loopback(host))
    return -KERR_ADDRNOTAVAIL;
  mutex_lock(&sk->lock);
  status = ping_get_port(sk, port);
  if (!status)
    inet_sk(sk)->rcv_saddr = inet_sk(sk)->saddr = host;
  mutex_unlock(&sk->lock);
  return status;
}

static int32_t ping_connect(struct sock *sk, const void *address, uint32_t length,
                            bool nonblock) {
  int32_t status = ip4_datagram_connect(sk, address, length, nonblock);
  if (status)
    return status;
  mutex_lock(&sk->lock);
  status = ping_get_port(sk, 0);
  mutex_unlock(&sk->lock);
  return status;
}

static int64_t ping_sendmsg(struct sock *sk, struct net_msghdr *msg,
                            uint64_t length, uint32_t flags, bool nonblock) {
  (void)flags;
  (void)nonblock;
  struct inet_sock *inet = inet_sk(sk);
  if (length < ICMP_HEADER_LENGTH || length > IP_MAX_PACKET - IP_HEADER_MIN)
    return length < ICMP_HEADER_LENGTH ? -KERR_INVAL : -KERR_MSGSIZE;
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
  mutex_lock(&sk->lock);
  int32_t status = ping_get_port(sk, 0);
  uint16_t ident = ping_sk(sk)->ident;
  mutex_unlock(&sk->lock);
  if (status)
    return status;
  struct net_buffer *buffer = net_buffer_alloc((uint32_t)length);
  if (!buffer)
    return -KERR_NOBUFS;
  uint8_t *data = net_buffer_append(buffer, (uint32_t)length);
  struct iov_iter iter;
  iov_iter_init(&iter, msg);
  if (copy_from_iter(data, length, &iter) != length) {
    net_buffer_release(buffer);
    return -KERR_FAULT;
  }
  if (data[0] != ICMP_ECHO || data[1] != 0) {
    net_buffer_release(buffer);
    return -KERR_INVAL;
  }
  net_write_be16(data + 4, ident);
  net_write_be16(data + 2, 0);
  net_write_be16(data + 2, ip_compute_csum(data, (uint32_t)length));
  struct rtable route;
  status = ip_route_output(destination, inet->saddr, sk->bound_dev_if, &route);
  if (status) {
    net_buffer_release(buffer);
    return status;
  }
  NET_INC(icmp_statistics, OutMsgs);
  NET_INC(icmp_statistics, OutEchos);
  status = ip_send_sk(sk, buffer, destination, IPPROTO_ICMP, &route);
  return status ? status : (int64_t)length;
}

static int64_t ping_recvmsg(struct sock *sk, struct net_msghdr *msg,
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

static int32_t ping_pending(struct sock *sk) {
  struct net_buffer *head = net_buffer_queue_peek(&sk->receive_queue);
  int32_t value = head ? (int32_t)head->length : 0;
  net_buffer_release(head);
  return value;
}

struct proto ping_prot = {
    .name = "PING",
    .obj_size = sizeof(struct ping_sock),
    .init = ping_init_sock,
    .close = ping_close,
    .bind = ping_bind,
    .connect = ping_connect,
    .sendmsg = ping_sendmsg,
    .recvmsg = ping_recvmsg,
    .poll = datagram_poll,
    .pending = ping_pending,
    .unhash = ping_unhash,
};

struct cmsg_header_k {
  uint64_t length;
  int32_t level;
  int32_t type;
};

enum net_ping_status net_ping_target(const char *target, uint16_t sequence,
                                     uint32_t timeout_ms,
                                     struct net_ping_reply *reply) {
  if (!reply || !target || timeout_ms < 100)
    return NET_PING_INVALID;
  const char *host_start = target;
  for (const char *c = target; *c; c++)
    if (c[0] == ':' && c[1] == '/' && c[2] == '/') {
      host_start = c + 3;
      break;
    }
  char host[64];
  uint32_t n = 0;
  while (host_start[n] && host_start[n] != '/' && host_start[n] != ':' &&
         host_start[n] != '?' && host_start[n] != '#' && host_start[n] != ' ' &&
         n + 1 < sizeof(host)) {
    host[n] = host_start[n];
    n++;
  }
  host[n] = '\0';
  uint32_t address;
  if (!n || !inet_parse_address(host, &address))
    return NET_PING_RESOLVE_FAILED;
  struct rtable route;
  if (ip_route_output(address, 0, 0, &route))
    return net_device_default() ? NET_PING_NOT_CONFIGURED : NET_PING_NO_INTERFACE;
  int32_t error;
  struct socket *sock = sock_create_kern(AF_INET, SOCK_DGRAM, IPPROTO_ICMP, &error);
  if (!sock)
    return NET_PING_NETWORK_ERROR;
  inet_sk(sock->sk)->recvttl = true;
  uint8_t echo[64];
  memset(echo, 0, sizeof(echo));
  echo[0] = ICMP_ECHO;
  net_write_be16(echo + 6, sequence);
  for (uint32_t i = ICMP_HEADER_LENGTH; i < sizeof(echo); i++)
    echo[i] = (uint8_t)(i - ICMP_HEADER_LENGTH);
  struct sockaddr_in to = {.sin_family = AF_INET, .sin_addr = inet_htonl(address)};
  uint64_t start = timer_ticks();
  enum net_ping_status status = NET_PING_TIMEOUT;
  if (kernel_sendmsg(sock, echo, sizeof(echo), &to, sizeof(to), 0) < 0) {
    sock_release_kern(sock);
    return NET_PING_NETWORK_ERROR;
  }
  for (;;) {
    uint64_t elapsed = timer_ticks() - start;
    if (elapsed >= timeout_ms)
      break;
    sock->sk->rcvtimeo_ms = (uint32_t)(timeout_ms - elapsed);
    uint8_t answer[128];
    uint8_t control[64];
    struct sockaddr_in from;
    struct net_iovec iov = {(uint64_t)(uintptr_t)answer, sizeof(answer)};
    struct net_msghdr msg = {.name = &from,
                             .namelen = sizeof(from),
                             .iov = &iov,
                             .iov_count = 1,
                             .control = control,
                             .controllen = sizeof(control)};
    int64_t got = sock->ops->recvmsg(sock, &msg, sizeof(answer), 0, false);
    if (got == -KERR_AGAIN)
      break;
    if (got < 0) {
      status = got == -KERR_INTR ? NET_PING_TIMEOUT : NET_PING_NETWORK_ERROR;
      break;
    }
    if (got < (int64_t)ICMP_HEADER_LENGTH || answer[0] != ICMP_ECHOREPLY ||
        net_read_be16(answer + 6) != sequence)
      continue;
    reply->address = address;
    uint64_t rtt = timer_ticks() - start;
    reply->round_trip_ms = rtt > UINT32_MAX ? UINT32_MAX : (uint32_t)rtt;
    reply->sequence = sequence;
    reply->ttl = 0;
    if (msg.controllen >= sizeof(struct cmsg_header_k) + sizeof(int32_t)) {
      struct cmsg_header_k header;
      memcpy(&header, control, sizeof(header));
      if (header.level == SOL_IP && header.type == IP_TTL) {
        int32_t ttl;
        memcpy(&ttl, control + sizeof(header), sizeof(ttl));
        reply->ttl = (uint8_t)ttl;
      }
    }
    status = NET_PING_OK;
    break;
  }
  sock_release_kern(sock);
  return status;
}

static void show_icmp(struct seq_out *out) {
  seq_printf(out, "  sl  local_address rem_address   st tx_queue rx_queue drops uid pid\n");
  uint32_t line = 0;
  uint64_t irq = spin_lock_irqsave(&ping_lock);
  for (struct sock *sk = ping_list; sk; sk = sk->list_next) {
    struct inet_sock *inet = inet_sk(sk);
    seq_printf(out, "%4u: %08X:%04X %08X:0000 07 00000000:%08X %u %u %u\n", line++,
               inet_htonl(inet->rcv_saddr), ping_sk(sk)->ident, inet_htonl(inet->daddr),
               sk->receive_queue.bytes, sk->drops, sk->owner_uid, sk->owner_pid);
  }
  spin_unlock_irqrestore(&ping_lock, irq);
}

static struct proc_dir_entry icmp_entry = {.name = "icmp", .show = show_icmp};

void ping_init(void) { proc_net_register(&icmp_entry); }
