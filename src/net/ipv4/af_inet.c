// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 */
#include <kernel/process/process.h>
#include <lib/string.h>
#include <net/arp.h>
#include <net/icmp.h>
#include <net/inet.h>
#include <net/inetdevice.h>
#include <net/ip.h>
#include <net/ping.h>
#include <net/raw.h>
#include <net/route.h>
#include <net/socket.h>
#include <net/tcp.h>
#include <net/udp.h>
#include <uapi/kernel/errno.h>

#define SIOCINQ 0x541BU

void ip_input_init(void);
void ipv4_proc_init(void);
void ipconfig_init(void);
void ipconfig_start_all(void);

static const struct inet_protosw protosw[] = {
    {SOCK_STREAM, IPPROTO_TCP, &tcp_prot, &inet_stream_ops, false},
    {SOCK_DGRAM, IPPROTO_UDP, &udp_prot, &inet_dgram_ops, false},
    {SOCK_DGRAM, IPPROTO_ICMP, &ping_prot, &inet_dgram_ops, false},
    {SOCK_RAW, -1, &raw_prot, &inet_sockraw_ops, true},
};

int32_t inet_address_read(const void *address, uint32_t length, uint32_t *host,
                          uint16_t *port) {
  if (!address || length < 8U)
    return -KERR_INVAL;
  struct sockaddr_in in;
  memset(&in, 0, sizeof(in));
  memcpy(&in, address, length < sizeof(in) ? length : sizeof(in));
  if (in.sin_family != AF_INET && !(in.sin_family == AF_UNSPEC && !in.sin_addr))
    return -KERR_AFNOSUPPORT;
  *host = inet_ntohl(in.sin_addr);
  *port = inet_ntohs(in.sin_port);
  return 0;
}

void inet_address_write(void *address, uint32_t *length, uint32_t host, uint16_t port) {
  struct sockaddr_in in = {.sin_family = AF_INET,
                           .sin_port = inet_htons(port),
                           .sin_addr = inet_htonl(host)};
  uint32_t n = *length < sizeof(in) ? *length : (uint32_t)sizeof(in);
  if (address && n)
    memcpy(address, &in, n);
  *length = sizeof(in);
}

bool inet_parse_address(const char *text, uint32_t *address) {
  if (!text || !address)
    return false;
  uint32_t value = 0;
  for (uint32_t part = 0; part < 4; part++) {
    if (*text < '0' || *text > '9')
      return false;
    uint32_t octet = 0, digits = 0;
    while (*text >= '0' && *text <= '9') {
      octet = octet * 10U + (uint32_t)(*text - '0');
      if (octet > 255 || ++digits > 3)
        return false;
      text++;
    }
    value = (value << 8) | octet;
    if (part < 3) {
      if (*text != '.')
        return false;
      text++;
    }
  }
  if (*text)
    return false;
  *address = value;
  return true;
}

int32_t inet_bind_check(struct sock *sk, uint32_t address, uint16_t port) {
  if (!net_capable_bind(port))
    return -KERR_ACCES;
  if (!address || inet_sk(sk)->freebind)
    return 0;
  enum inet_address_type type = inet_addr_type(address);
  if (type == RTN_LOCAL || ipv4_is_loopback(address))
    return 0;
  if ((type == RTN_BROADCAST || type == RTN_MULTICAST) && sk->type != SOCK_STREAM)
    return 0;
  return -KERR_ADDRNOTAVAIL;
}

int32_t ip4_datagram_connect(struct sock *sk, const void *address, uint32_t length,
                             bool nonblock) {
  (void)nonblock;
  struct inet_sock *inet = inet_sk(sk);
  if (address && length >= 2U) {
    uint16_t family;
    memcpy(&family, address, sizeof(family));
    if (family == AF_UNSPEC) {
      mutex_lock(&sk->lock);
      inet->daddr = 0;
      inet->dport = 0;
      if (sk->socket)
        sk->socket->state = SS_UNCONNECTED;
      mutex_unlock(&sk->lock);
      return 0;
    }
  }
  uint32_t host;
  uint16_t port;
  int32_t status = inet_address_read(address, length, &host, &port);
  if (status)
    return status;
  struct rtable route;
  status = ip_route_output(host, inet->saddr, sk->bound_dev_if, &route);
  if (status)
    return status;
  if (route.type == RTN_BROADCAST && !sock_flag(sk, SOCK_BROADCAST_FLAG))
    return -KERR_ACCES;
  mutex_lock(&sk->lock);
  if (!inet->saddr)
    inet->saddr = route.source;
  if (!inet->rcv_saddr)
    inet->rcv_saddr = inet->saddr;
  inet->daddr = route.destination;
  inet->dport = port;
  if (sk->socket)
    sk->socket->state = SS_CONNECTED;
  mutex_unlock(&sk->lock);
  return 0;
}

static int32_t inet_create(struct socket *sock, int32_t protocol, bool kernel) {
  const struct inet_protosw *match = 0;
  bool type_known = false;
  for (uint32_t i = 0; i < sizeof(protosw) / sizeof(protosw[0]); i++) {
    if (protosw[i].type != sock->type)
      continue;
    type_known = true;
    if (protosw[i].protocol == -1 || protosw[i].protocol == protocol ||
        (protocol == 0 && sock->type != SOCK_RAW)) {
      match = &protosw[i];
      break;
    }
  }
  if (!type_known)
    return -KERR_PROTOTYPE;
  if (!match || (sock->type == SOCK_RAW && (protocol <= 0 || protocol > 255)))
    return -KERR_PROTONOSUPPORT;
  if (match->needs_raw && !kernel && !net_capable_raw())
    return -KERR_PERM;
  struct sock *sk = sk_alloc(AF_INET, match->prot);
  if (!sk)
    return -KERR_NOMEM;
  sk->protocol = (uint16_t)(match->protocol == -1 ? protocol : match->protocol);
  sock->ops = match->ops;
  sock_init_data(sock, sk);
  int32_t status = sk->prot->init ? sk->prot->init(sk) : 0;
  if (status) {
    sock->sk = 0;
    sock->ops = 0;
    sock_put(sk);
  }
  return status;
}

static int32_t inet_release(struct socket *sock) {
  struct sock *sk = sock->sk;
  if (!sk)
    return 0;
  sock->sk = 0;
  sk->socket = 0;
  if (sk->prot->close)
    sk->prot->close(sk);
  sock_put(sk);
  return 0;
}

static int32_t inet_bind(struct socket *sock, const void *address, uint32_t length) {
  struct sock *sk = sock->sk;
  if (sk->prot->bind)
    return sk->prot->bind(sk, address, length);
  uint32_t host;
  uint16_t port;
  int32_t status = inet_address_read(address, length, &host, &port);
  if (status)
    return status;
  status = inet_bind_check(sk, host, port);
  if (status)
    return status;
  struct inet_sock *inet = inet_sk(sk);
  mutex_lock(&sk->lock);
  if (sk->state != TCP_CLOSE || tcp_sk(sk)->bound) {
    mutex_unlock(&sk->lock);
    return -KERR_INVAL;
  }
  inet->rcv_saddr = inet->saddr = host;
  status = tcp_bind_port(sk, port);
  if (status)
    inet->rcv_saddr = inet->saddr = 0;
  mutex_unlock(&sk->lock);
  return status;
}

static int32_t inet_dgram_connect(struct socket *sock, const void *address,
                                  uint32_t length, bool nonblock) {
  struct sock *sk = sock->sk;
  return sk->prot->connect ? sk->prot->connect(sk, address, length, nonblock)
                           : -KERR_OPNOTSUPP;
}

static bool connect_done(struct sock *sk, void *argument) {
  (void)argument;
  return sk->state != TCP_SYN_SENT && sk->state != TCP_SYN_RECV;
}

static int32_t inet_stream_connect(struct socket *sock, const void *address,
                                   uint32_t length, bool nonblock) {
  struct sock *sk = sock->sk;
  int32_t status;
  switch (sock->state) {
  case SS_CONNECTED:
    return -KERR_ISCONN;
  case SS_CONNECTING:
    status = -KERR_ALREADY;
    break;
  default:
    if (address && length >= 2U) {
      uint16_t family;
      memcpy(&family, address, sizeof(family));
      if (family == AF_UNSPEC)
        return -KERR_INVAL;
    }
    if (sk->state != TCP_CLOSE)
      return sk->state == TCP_LISTEN ? -KERR_INVAL : -KERR_ISCONN;
    status = sk->prot->connect(sk, address, length, nonblock);
    if (status)
      return status;
    sock->state = SS_CONNECTING;
    status = -KERR_INPROGRESS;
    break;
  }
  mutex_lock(&sk->lock);
  if (!connect_done(sk, 0)) {
    uint64_t deadline = sock_snd_deadline(sk, nonblock);
    int32_t waited = sk_wait(sk, deadline, connect_done, 0);
    if (waited) {
      mutex_unlock(&sk->lock);
      return waited == -KERR_INTR ? -KERR_INTR : status;
    }
  }
  if (sk->state == TCP_CLOSE) {
    int32_t error = sock_error(sk);
    mutex_unlock(&sk->lock);
    sock->state = SS_UNCONNECTED;
    return error ? error : -KERR_CONNABORTED;
  }
  mutex_unlock(&sk->lock);
  sock->state = SS_CONNECTED;
  return 0;
}

static int32_t inet_accept(struct socket *sock, struct socket *fresh, bool nonblock) {
  struct sock *sk = sock->sk;
  int32_t error = 0;
  struct sock *child = sk->prot->accept(sk, nonblock, &error);
  if (!child)
    return error ? error : -KERR_AGAIN;
  child->owner_pid = (uint32_t)process_current_pid();
  child->owner_uid = process_current_uid();
  sock_init_data(fresh, child);
  fresh->state = SS_CONNECTED;
  return 0;
}

static int32_t inet_getname(struct socket *sock, void *address, uint32_t *length,
                            bool peer) {
  struct sock *sk = sock->sk;
  struct inet_sock *inet = inet_sk(sk);
  if (peer) {
    bool stream = sk->type == SOCK_STREAM;
    if (!inet->dport ||
        (stream && (sk->state == TCP_CLOSE || sk->state == TCP_SYN_SENT ||
                    sk->state == TCP_LISTEN)))
      return -KERR_NOTCONN;
    inet_address_write(address, length, inet->daddr, inet->dport);
    return 0;
  }
  inet_address_write(address, length, inet->rcv_saddr ? inet->rcv_saddr : inet->saddr,
                     inet->sport);
  return 0;
}

static uint32_t inet_poll(struct socket *sock) {
  struct sock *sk = sock->sk;
  return sk->prot->poll ? sk->prot->poll(sk) : datagram_poll(sk);
}

static int32_t inet_listen(struct socket *sock, int32_t backlog) {
  struct sock *sk = sock->sk;
  if (sock->state != SS_UNCONNECTED || !sk->prot->listen)
    return -KERR_INVAL;
  return sk->prot->listen(sk, backlog);
}

static int32_t inet_shutdown(struct socket *sock, int32_t how) {
  struct sock *sk = sock->sk;
  if (sk->prot->shutdown)
    return sk->prot->shutdown(sk, how);
  mutex_lock(&sk->lock);
  bool connected = inet_sk(sk)->daddr != 0;
  if (how == SHUT_RD || how == SHUT_RDWR)
    sk->shutdown |= RCV_SHUTDOWN;
  if (how == SHUT_WR || how == SHUT_RDWR)
    sk->shutdown |= SEND_SHUTDOWN;
  mutex_unlock(&sk->lock);
  sk_wake(sk);
  return connected ? 0 : -KERR_NOTCONN;
}

static int32_t inet_setsockopt(struct socket *sock, int32_t level, int32_t name,
                               const void *value, uint32_t length) {
  struct sock *sk = sock->sk;
  if (level == SOL_SOCKET) {
    int32_t status = sock_setsockopt(sk, name, value, length);
    if (!status && sk->prot->setsockopt && sk->type == SOCK_STREAM)
      (void)sk->prot->setsockopt(sk, level, name, value, length);
    return status;
  }
  if (level == SOL_IP)
    return ip_setsockopt(sk, name, value, length);
  return sk->prot->setsockopt ? sk->prot->setsockopt(sk, level, name, value, length)
                              : -KERR_NOPROTOOPT;
}

static int32_t inet_getsockopt(struct socket *sock, int32_t level, int32_t name,
                               void *value, uint32_t *length) {
  struct sock *sk = sock->sk;
  if (level == SOL_SOCKET)
    return sock_getsockopt(sk, name, value, length);
  if (level == SOL_IP)
    return ip_getsockopt(sk, name, value, length);
  return sk->prot->getsockopt ? sk->prot->getsockopt(sk, level, name, value, length)
                              : -KERR_NOPROTOOPT;
}

static int64_t inet_sendmsg(struct socket *sock, struct net_msghdr *msg, uint64_t length,
                            uint32_t flags, bool nonblock) {
  struct sock *sk = sock->sk;
  return sk->prot->sendmsg(sk, msg, length, flags, nonblock);
}

static int64_t inet_recvmsg(struct socket *sock, struct net_msghdr *msg, uint64_t length,
                            uint32_t flags, bool nonblock) {
  struct sock *sk = sock->sk;
  if (sk->type == SOCK_STREAM) {
    msg->namelen = 0;
    msg->controllen = 0;
    msg->flags = 0;
  }
  return sk->prot->recvmsg(sk, msg, length, flags, nonblock);
}

static int32_t inet_pending(struct socket *sock) {
  struct sock *sk = sock->sk;
  return sk->prot->pending ? sk->prot->pending(sk) : 0;
}

static int32_t inet_ioctl(struct socket *sock, uint32_t command, uint64_t argument) {
  struct sock *sk = sock->sk;
  if (command == SIOCINQ) {
    int32_t value = inet_pending(sock);
    if (value < 0)
      return value;
    memcpy((void *)(uintptr_t)argument, &value, sizeof(value));
    return 0;
  }
  return sk->prot->ioctl ? sk->prot->ioctl(sk, command, argument) : -KERR_NOTTY;
}

const struct proto_ops inet_stream_ops = {
    .family = AF_INET,
    .release = inet_release,
    .bind = inet_bind,
    .connect = inet_stream_connect,
    .accept = inet_accept,
    .getname = inet_getname,
    .poll = inet_poll,
    .ioctl = inet_ioctl,
    .listen = inet_listen,
    .shutdown = inet_shutdown,
    .setsockopt = inet_setsockopt,
    .getsockopt = inet_getsockopt,
    .sendmsg = inet_sendmsg,
    .recvmsg = inet_recvmsg,
    .pending = inet_pending,
};

const struct proto_ops inet_dgram_ops = {
    .family = AF_INET,
    .release = inet_release,
    .bind = inet_bind,
    .connect = inet_dgram_connect,
    .getname = inet_getname,
    .poll = inet_poll,
    .ioctl = inet_ioctl,
    .shutdown = inet_shutdown,
    .setsockopt = inet_setsockopt,
    .getsockopt = inet_getsockopt,
    .sendmsg = inet_sendmsg,
    .recvmsg = inet_recvmsg,
    .pending = inet_pending,
};

const struct proto_ops inet_sockraw_ops = {
    .family = AF_INET,
    .release = inet_release,
    .bind = inet_bind,
    .connect = inet_dgram_connect,
    .getname = inet_getname,
    .poll = inet_poll,
    .ioctl = inet_ioctl,
    .shutdown = inet_shutdown,
    .setsockopt = inet_setsockopt,
    .getsockopt = inet_getsockopt,
    .sendmsg = inet_sendmsg,
    .recvmsg = inet_recvmsg,
    .pending = inet_pending,
};

static const struct net_proto_family inet_family = {.family = AF_INET,
                                                    .create = inet_create};

bool inet_init(void) {
  devinet_init();
  arp_init();
  ip_route_init();
  ip_input_init();
  ip_frag_init();
  icmp_init();
  udp_init();
  tcp_init();
  raw_init();
  ping_init();
  ipv4_proc_init();
  ipconfig_init();
  sock_register(&inet_family);
  return true;
}

void inet_start(void) { ipconfig_start_all(); }
