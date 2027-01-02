// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 */
#include <kernel/random/krandom.h>
#include <kernel/sync/spinlock.h>
#include <lib/string.h>
#include <mm/kmalloc.h>
#include <net/checksum.h>
#include <net/debug.h>
#include <net/icmp.h>
#include <net/inet.h>
#include <net/inetdevice.h>
#include <net/ip.h>
#include <net/proc.h>
#include <net/protocol.h>
#include <net/route.h>
#include <net/udp.h>
#include <uapi/kernel/errno.h>

#define UDP_HASH_SIZE 256U
#define EPHEMERAL_FIRST 32768U
#define EPHEMERAL_LAST 60999U

struct udp_mib udp_statistics;

struct kernel_port {
  struct kernel_port *next;
  uint16_t port;
  udp_kernel_handler handler;
};

static spinlock_t udp_lock = SPINLOCK_INIT;
static struct sock *udp_hash[UDP_HASH_SIZE];
static uint32_t udp_count;
static struct kernel_port *kernel_ports;

static struct udp_sock *udp_sk(struct sock *sk) { return (struct udp_sock *)sk; }

static uint32_t bucket_of(uint16_t port) { return port % UDP_HASH_SIZE; }

static bool kernel_port_locked(uint16_t port) {
  for (struct kernel_port *k = kernel_ports; k; k = k->next)
    if (k->port == port)
      return true;
  return false;
}

static bool conflicts_locked(struct sock *self, uint16_t port) {
  if (kernel_port_locked(port))
    return true;
  struct inet_sock *mine = inet_sk(self);
  for (struct sock *sk = udp_hash[bucket_of(port)]; sk; sk = sk->hash_next) {
    struct inet_sock *other = inet_sk(sk);
    if (sk == self || other->sport != port)
      continue;
    if (mine->rcv_saddr && other->rcv_saddr && mine->rcv_saddr != other->rcv_saddr)
      continue;
    if (self->bound_dev_if && sk->bound_dev_if && self->bound_dev_if != sk->bound_dev_if)
      continue;
    bool reuse = (sock_flag(self, SOCK_REUSEADDR_FLAG) && sock_flag(sk, SOCK_REUSEADDR_FLAG)) ||
                 (sock_flag(self, SOCK_REUSEPORT_FLAG) && sock_flag(sk, SOCK_REUSEPORT_FLAG) &&
                  self->owner_uid == sk->owner_uid);
    if (!reuse)
      return true;
  }
  return false;
}

static void hash_locked(struct sock *sk) {
  uint32_t bucket = bucket_of(inet_sk(sk)->sport);
  sk->hash_next = udp_hash[bucket];
  udp_hash[bucket] = sk;
  udp_count++;
  sock_hold(sk);
}

static int32_t udp_get_port(struct sock *sk, uint16_t port) {
  struct inet_sock *inet = inet_sk(sk);
  uint64_t irq = spin_lock_irqsave(&udp_lock);
  if (inet->sport) {
    spin_unlock_irqrestore(&udp_lock, irq);
    return port && port != inet->sport ? -KERR_INVAL : 0;
  }
  if (port) {
    if (conflicts_locked(sk, port)) {
      spin_unlock_irqrestore(&udp_lock, irq);
      return -KERR_ADDRINUSE;
    }
  } else {
    uint32_t range = EPHEMERAL_LAST - EPHEMERAL_FIRST + 1U;
    uint32_t offset;
    krandom_fill(&offset, sizeof(offset));
    for (uint32_t i = 0; i < range; i++) {
      uint16_t candidate = (uint16_t)(EPHEMERAL_FIRST + (offset + i) % range);
      if (!conflicts_locked(sk, candidate)) {
        port = candidate;
        break;
      }
    }
    if (!port) {
      spin_unlock_irqrestore(&udp_lock, irq);
      return -KERR_ADDRINUSE;
    }
  }
  inet->sport = port;
  hash_locked(sk);
  spin_unlock_irqrestore(&udp_lock, irq);
  return 0;
}

static void udp_unhash(struct sock *sk) {
  bool found = false;
  uint64_t irq = spin_lock_irqsave(&udp_lock);
  uint16_t port = inet_sk(sk)->sport;
  if (port)
    for (struct sock **link = &udp_hash[bucket_of(port)]; *link;
         link = &(*link)->hash_next)
      if (*link == sk) {
        *link = sk->hash_next;
        sk->hash_next = 0;
        udp_count--;
        found = true;
        break;
      }
  spin_unlock_irqrestore(&udp_lock, irq);
  if (found)
    sock_put(sk);
}

static int32_t score(struct sock *sk, uint32_t source, uint16_t source_port,
                     uint32_t destination, uint16_t destination_port, int32_t iif) {
  struct inet_sock *inet = inet_sk(sk);
  if (inet->sport != destination_port || (sk->flags & SOCK_DEAD) ||
      (sk->shutdown & RCV_SHUTDOWN))
    return -1;
  int32_t points = 0;
  if (inet->rcv_saddr) {
    if (inet->rcv_saddr != destination)
      return -1;
    points += 4;
  }
  if (inet->daddr) {
    if (inet->daddr != source)
      return -1;
    points += 4;
  }
  if (inet->dport) {
    if (inet->dport != source_port)
      return -1;
    points += 4;
  }
  if (sk->bound_dev_if) {
    if (sk->bound_dev_if != iif)
      return -1;
    points += 4;
  }
  return points;
}

static void udp_deliver(struct sock *sk, struct net_buffer *buffer, bool copy) {
  struct net_buffer *item = buffer;
  if (copy) {
    item = net_buffer_copy(buffer);
    if (!item) {
      NET_INC(udp_statistics, RcvbufErrors);
      return;
    }
  } else {
    net_buffer_hold(buffer);
  }
  if (!sock_queue_rcv(sk, item)) {
    NET_INC(udp_statistics, RcvbufErrors);
    NET_INC(udp_statistics, InErrors);
    net_buffer_release(item);
    return;
  }
  NET_INC(udp_statistics, InDatagrams);
}

static void udp_rcv(struct net_buffer *buffer) {
  const struct ip_cb *cb = IPCB(buffer);
  if (buffer->length < UDP_HEADER_LENGTH) {
    NET_INC(udp_statistics, InErrors);
    return;
  }
  const uint8_t *header = buffer->data;
  uint16_t length = net_read_be16(header + 4);
  if (length < UDP_HEADER_LENGTH || length > buffer->length) {
    NET_INC(udp_statistics, InErrors);
    return;
  }
  net_buffer_trim(buffer, length);
  if (net_read_be16(header + 6) &&
      csum_tcpudp_magic(cb->source, cb->destination, length, IPPROTO_UDP,
                        csum_partial(header, length, 0))) {
    NET_INC(udp_statistics, InCsumErrors);
    NET_INC(udp_statistics, InErrors);
    return;
  }
  uint16_t source_port = net_read_be16(header);
  uint16_t destination_port = net_read_be16(header + 2);
  buffer->transport_header = buffer->data;
  (void)net_buffer_pull(buffer, UDP_HEADER_LENGTH);
  bool broadcast = cb->route_type == RTN_BROADCAST || cb->route_type == RTN_MULTICAST;
  udp_kernel_handler handler = 0;
  uint64_t irq = spin_lock_irqsave(&udp_lock);
  for (struct kernel_port *k = kernel_ports; k; k = k->next)
    if (k->port == destination_port)
      handler = k->handler;
  if (handler) {
    spin_unlock_irqrestore(&udp_lock, irq);
    struct udp_skb_cb info = {cb->source, cb->destination, source_port,
                              destination_port, cb->iif, cb->ttl, cb->tos};
    NET_INC(udp_statistics, InDatagrams);
    handler(buffer, &info);
    return;
  }
  struct sock *best = 0;
  int32_t best_score = -1;
  bool delivered = false;
  for (struct sock *sk = udp_hash[bucket_of(destination_port)]; sk; sk = sk->hash_next) {
    int32_t points = score(sk, cb->source, source_port, cb->destination,
                           destination_port, cb->iif);
    if (points < 0)
      continue;
    if (broadcast) {
      udp_deliver(sk, buffer, delivered);
      delivered = true;
      continue;
    }
    if (points > best_score) {
      best = sk;
      best_score = points;
    }
  }
  if (best)
    udp_deliver(best, buffer, false);
  spin_unlock_irqrestore(&udp_lock, irq);
  if (best || delivered)
    return;
  NET_INC(udp_statistics, NoPorts);
  if (!broadcast) {
    buffer->data = buffer->transport_header;
    buffer->length += UDP_HEADER_LENGTH;
    icmp_send(buffer, ICMP_DEST_UNREACH, ICMP_PORT_UNREACH, 0);
  }
}

static void udp_err(const struct icmp_error_info *error) {
  if (error->transport_length < 4U)
    return;
  uint16_t local_port = net_read_be16(error->transport);
  uint16_t remote_port = net_read_be16(error->transport + 2);
  uint64_t irq = spin_lock_irqsave(&udp_lock);
  for (struct sock *sk = udp_hash[bucket_of(local_port)]; sk; sk = sk->hash_next) {
    struct inet_sock *inet = inet_sk(sk);
    if (inet->sport != local_port)
      continue;
    if (inet->rcv_saddr && inet->rcv_saddr != error->source)
      continue;
    if (inet->daddr && (inet->daddr != error->destination || inet->dport != remote_port))
      continue;
    bool connected = inet->daddr != 0;
    if (error->error && (inet->recverr || (connected && (error->fatal || error->local))))
      sk_set_error(sk, error->error);
    break;
  }
  spin_unlock_irqrestore(&udp_lock, irq);
}

static int32_t udp_init_sock(struct sock *sk) {
  inet_sk(sk)->pmtudisc = IP_PMTUDISC_WANT;
  return 0;
}

static void udp_close(struct sock *sk) {
  sock_set_flag(sk, SOCK_DEAD, true);
  udp_unhash(sk);
}

static int32_t udp_bind(struct sock *sk, const void *address, uint32_t length) {
  uint32_t host;
  uint16_t port;
  int32_t status = inet_address_read(address, length, &host, &port);
  if (status)
    return status;
  status = inet_bind_check(sk, host, port);
  if (status)
    return status;
  mutex_lock(&sk->lock);
  struct inet_sock *inet = inet_sk(sk);
  if (inet->sport) {
    mutex_unlock(&sk->lock);
    return -KERR_INVAL;
  }
  inet->rcv_saddr = host;
  inet->saddr = (inet_addr_type(host) == RTN_BROADCAST || ipv4_is_multicast(host)) ? 0 : host;
  status = udp_get_port(sk, port);
  if (status)
    inet->rcv_saddr = inet->saddr = 0;
  mutex_unlock(&sk->lock);
  return status;
}

static int32_t udp_connect(struct sock *sk, const void *address, uint32_t length,
                           bool nonblock) {
  int32_t status = ip4_datagram_connect(sk, address, length, nonblock);
  if (status)
    return status;
  return udp_get_port(sk, 0);
}

static int32_t udp_disconnect(struct sock *sk) {
  struct inet_sock *inet = inet_sk(sk);
  inet->daddr = 0;
  inet->dport = 0;
  return 0;
}

static int64_t udp_sendmsg(struct sock *sk, struct net_msghdr *msg,
                           uint64_t length, uint32_t flags, bool nonblock) {
  (void)flags;
  (void)nonblock;
  struct inet_sock *inet = inet_sk(sk);
  if (length > UDP_PAYLOAD_MAX_LENGTH)
    return -KERR_MSGSIZE;
  if (sk->shutdown & SEND_SHUTDOWN)
    return -KERR_PIPE;
  uint32_t destination;
  uint16_t port;
  if (msg->name) {
    int32_t status = inet_address_read(msg->name, msg->namelen, &destination, &port);
    if (status)
      return status;
    if (!port)
      return -KERR_INVAL;
  } else {
    if (!inet->daddr)
      return -KERR_DESTADDRREQ;
    destination = inet->daddr;
    port = inet->dport;
  }
  int32_t status = udp_get_port(sk, 0);
  if (status)
    return status;
  struct rtable route;
  status = ip_route_output(destination, inet->saddr, sk->bound_dev_if, &route);
  if (status) {
    NET_INC(udp_statistics, SndbufErrors);
    return status;
  }
  if (route.type == RTN_BROADCAST && !sock_flag(sk, SOCK_BROADCAST_FLAG))
    return -KERR_ACCES;
  uint32_t total = (uint32_t)length + UDP_HEADER_LENGTH;
  struct net_buffer *buffer = net_buffer_alloc(total);
  if (!buffer) {
    NET_INC(udp_statistics, SndbufErrors);
    return -KERR_NOBUFS;
  }
  uint8_t *header = net_buffer_append(buffer, total);
  struct iov_iter iter;
  iov_iter_init(&iter, msg);
  if (copy_from_iter(header + UDP_HEADER_LENGTH, length, &iter) != length) {
    net_buffer_release(buffer);
    return -KERR_FAULT;
  }
  net_write_be16(header, inet->sport);
  net_write_be16(header + 2, port);
  net_write_be16(header + 4, (uint16_t)total);
  net_write_be16(header + 6, 0);
  uint16_t checksum = csum_tcpudp_magic(route.source, destination, total, IPPROTO_UDP,
                                        csum_partial(header, total, 0));
  net_write_be16(header + 6, checksum ? checksum : 0xFFFF);
  buffer->transport_header = header;
  status = ip_send_sk(sk, buffer, destination, IPPROTO_UDP, &route);
  if (status)
    return status;
  NET_INC(udp_statistics, OutDatagrams);
  return (int64_t)length;
}

static int64_t udp_recvmsg(struct sock *sk, struct net_msghdr *msg,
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
    inet_address_write(msg->name, &msg->namelen, IPCB(buffer)->source,
                       net_read_be16(buffer->transport_header));
  ip_cmsg_recv(msg, sk, buffer);
  int64_t result = (flags & MSG_TRUNC) ? (int64_t)buffer->length : (int64_t)copy;
  net_buffer_release(buffer);
  return result;
}

static int32_t udp_pending(struct sock *sk) {
  struct net_buffer *head = net_buffer_queue_peek(&sk->receive_queue);
  int32_t value = head ? (int32_t)head->length : 0;
  net_buffer_release(head);
  return value;
}

static int32_t udp_setsockopt(struct sock *sk, int32_t level, int32_t name,
                              const void *value, uint32_t length) {
  if (level != SOL_UDP)
    return -KERR_NOPROTOOPT;
  if (name == UDP_CORK) {
    int32_t on = 0;
    memcpy(&on, value, length < sizeof(on) ? length : sizeof(on));
    udp_sk(sk)->cork = on != 0;
    return 0;
  }
  return -KERR_NOPROTOOPT;
}

static int32_t udp_getsockopt(struct sock *sk, int32_t level, int32_t name,
                              void *value, uint32_t *length) {
  if (level != SOL_UDP || name != UDP_CORK || *length < sizeof(int32_t))
    return -KERR_NOPROTOOPT;
  int32_t on = udp_sk(sk)->cork;
  memcpy(value, &on, sizeof(on));
  *length = sizeof(on);
  return 0;
}

struct proto udp_prot = {
    .name = "UDP",
    .obj_size = sizeof(struct udp_sock),
    .init = udp_init_sock,
    .close = udp_close,
    .bind = udp_bind,
    .connect = udp_connect,
    .disconnect = udp_disconnect,
    .setsockopt = udp_setsockopt,
    .getsockopt = udp_getsockopt,
    .sendmsg = udp_sendmsg,
    .recvmsg = udp_recvmsg,
    .poll = datagram_poll,
    .pending = udp_pending,
    .unhash = udp_unhash,
};

bool udp_kernel_bind(uint16_t port, udp_kernel_handler handler) {
  if (!port || !handler)
    return false;
  struct kernel_port *fresh = kmalloc(sizeof(*fresh));
  if (!fresh)
    return false;
  fresh->port = port;
  fresh->handler = handler;
  uint64_t irq = spin_lock_irqsave(&udp_lock);
  bool taken = kernel_port_locked(port);
  for (struct sock *sk = udp_hash[bucket_of(port)]; sk && !taken; sk = sk->hash_next)
    taken = inet_sk(sk)->sport == port;
  if (!taken) {
    fresh->next = kernel_ports;
    kernel_ports = fresh;
  }
  spin_unlock_irqrestore(&udp_lock, irq);
  if (taken)
    kfree(fresh);
  return !taken;
}

bool udp_kernel_unbind(uint16_t port) {
  struct kernel_port *victim = 0;
  uint64_t irq = spin_lock_irqsave(&udp_lock);
  for (struct kernel_port **link = &kernel_ports; *link; link = &(*link)->next)
    if ((*link)->port == port) {
      victim = *link;
      *link = victim->next;
      break;
    }
  spin_unlock_irqrestore(&udp_lock, irq);
  kfree(victim);
  return victim != 0;
}

bool udp_kernel_port_bound(uint16_t port) {
  uint64_t irq = spin_lock_irqsave(&udp_lock);
  bool bound = kernel_port_locked(port);
  spin_unlock_irqrestore(&udp_lock, irq);
  return bound;
}

int32_t udp_kernel_send(struct net_device *device, uint32_t source,
                        uint32_t destination, uint16_t source_port,
                        uint16_t destination_port, const void *payload,
                        uint32_t length) {
  if (!source_port || !destination_port || length > UDP_PAYLOAD_MAX_LENGTH)
    return -KERR_INVAL;
  uint32_t total = length + UDP_HEADER_LENGTH;
  struct net_buffer *buffer = net_buffer_alloc(total);
  if (!buffer)
    return -KERR_NOBUFS;
  uint8_t *header = net_buffer_append(buffer, total);
  memcpy(header + UDP_HEADER_LENGTH, payload, length);
  net_write_be16(header, source_port);
  net_write_be16(header + 2, destination_port);
  net_write_be16(header + 4, (uint16_t)total);
  net_write_be16(header + 6, 0);
  uint16_t checksum = csum_tcpudp_magic(source, destination, total, IPPROTO_UDP,
                                        csum_partial(header, total, 0));
  net_write_be16(header + 6, checksum ? checksum : 0xFFFF);
  struct ip_send_args args = {.source = source,
                              .destination = destination,
                              .oif = device ? device->ifindex : 0,
                              .protocol = IPPROTO_UDP,
                              .pmtudisc = IP_PMTUDISC_DONT,
                              .broadcast_ok = true};
  NET_INC(udp_statistics, OutDatagrams);
  return ip_send(buffer, &args);
}

uint32_t udp_snapshot(struct udp_sock_info **out) {
  *out = 0;
  uint32_t kernel_total = 0;
  uint64_t irq = spin_lock_irqsave(&udp_lock);
  for (struct kernel_port *k = kernel_ports; k; k = k->next)
    kernel_total++;
  uint32_t capacity = udp_count + kernel_total + 8U;
  spin_unlock_irqrestore(&udp_lock, irq);
  struct udp_sock_info *list = kzalloc(capacity * sizeof(*list));
  if (!list)
    return 0;
  uint32_t total = 0;
  irq = spin_lock_irqsave(&udp_lock);
  for (uint32_t b = 0; b < UDP_HASH_SIZE; b++)
    for (struct sock *sk = udp_hash[b]; sk && total < capacity; sk = sk->hash_next) {
      struct inet_sock *inet = inet_sk(sk);
      struct udp_sock_info *i = &list[total++];
      i->local_address = inet->rcv_saddr;
      i->remote_address = inet->daddr;
      i->local_port = inet->sport;
      i->remote_port = inet->dport;
      i->queued_bytes = sk->receive_queue.bytes;
      i->drops = sk->drops;
      i->owner_pid = sk->owner_pid;
      i->owner_uid = sk->owner_uid;
      i->socket_id = sk->socket ? sk->socket->id : -1;
      i->connected = inet->daddr != 0;
      i->flags = sk->flags;
      i->bound_dev_if = sk->bound_dev_if;
    }
  for (struct kernel_port *k = kernel_ports; k && total < capacity; k = k->next) {
    struct udp_sock_info *i = &list[total++];
    i->local_port = k->port;
    i->socket_id = -1;
    i->kernel = true;
  }
  spin_unlock_irqrestore(&udp_lock, irq);
  *out = list;
  return total;
}

static void show_udp(struct seq_out *out) {
  struct udp_sock_info *list;
  uint32_t total = udp_snapshot(&list);
  seq_printf(out, "   sl  local_address rem_address   st tx_queue rx_queue tr tm->when retrnsmt   uid  timeout inode ref pointer drops\n");
  for (uint32_t i = 0; i < total; i++) {
    const struct udp_sock_info *s = &list[i];
    seq_printf(out, "%5u: %08X:%04X %08X:%04X %02X 00000000:%08X 00:00000000 00000000 %5u        0 0 2 0 %u\n",
               i, inet_htonl(s->local_address), s->local_port,
               inet_htonl(s->remote_address), s->remote_port, s->connected ? 1U : 7U,
               s->queued_bytes, s->owner_uid, s->drops);
  }
  kfree(list);
}

static const struct net_protocol udp_protocol = {.handler = udp_rcv,
                                                 .err_handler = udp_err};
static struct proc_net_entry udp_entry = {.name = "udp", .show = show_udp};

void udp_init(void) {
  (void)inet_add_protocol(&udp_protocol, IPPROTO_UDP);
  proc_net_register(&udp_entry);
}
