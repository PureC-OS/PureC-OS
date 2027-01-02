// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 */
#include <kernel/random/krandom.h>
#include <lib/string.h>
#include <net/arp.h>
#include <net/checksum.h>
#include <net/debug.h>
#include <net/ethernet.h>
#include <net/icmp.h>
#include <net/ip.h>
#include <net/protocol.h>
#include <uapi/kernel/errno.h>

static uint16_t next_id;
static bool id_seeded;

static uint16_t ip_new_id(void) {
  if (!__atomic_load_n(&id_seeded, __ATOMIC_ACQUIRE)) {
    uint16_t seed;
    krandom_fill(&seed, sizeof(seed));
    uint16_t expected = 0;
    (void)__atomic_compare_exchange_n(&next_id, &expected, seed, false,
                                      __ATOMIC_ACQ_REL, __ATOMIC_RELAXED);
    __atomic_store_n(&id_seeded, true, __ATOMIC_RELEASE);
  }
  return __atomic_fetch_add(&next_id, 1, __ATOMIC_RELAXED);
}

uint8_t ip_sock_ttl(const struct sock *sk, uint32_t destination) {
  const struct inet_sock *inet = (const struct inet_sock *)sk;
  if (ipv4_is_multicast(destination))
    return inet && inet->mc_ttl ? inet->mc_ttl : 1;
  return inet && inet->ttl ? inet->ttl : IP_DEFAULT_TTL;
}

uint32_t ip_sock_mtu(const struct sock *sk, const struct rtable *route) {
  (void)sk;
  return route->mtu ? route->mtu : (route->device ? route->device->mtu : 576U);
}

static void multicast_mac(uint32_t group, uint8_t out[6]) {
  out[0] = 0x01;
  out[1] = 0x00;
  out[2] = 0x5E;
  out[3] = (uint8_t)((group >> 16) & 0x7FU);
  out[4] = (uint8_t)(group >> 8);
  out[5] = (uint8_t)group;
}

static int32_t ip_finish_output(struct net_buffer *buffer, const struct rtable *route) {
  struct net_device *device = route->device;
  buffer->device = device;
  if (route->type == RTN_BROADCAST || route->type == RTN_MULTICAST) {
    uint8_t mac[6];
    if (route->type == RTN_BROADCAST)
      memcpy(mac, device->broadcast, 6);
    else
      multicast_mac(route->destination, mac);
    if (netif_is_loopback(device))
      memcpy(mac, device->mac, 6);
    if (!eth_header(buffer, device, ETH_P_IP, mac)) {
      net_buffer_release(buffer);
      return -KERR_NOBUFS;
    }
    return dev_queue_xmit(buffer) ? 0 : -KERR_NOBUFS;
  }
  return arp_output(device, ip_route_nexthop(route), buffer);
}

static void write_header(uint8_t *header, uint16_t total, uint16_t id,
                         uint16_t fragment, uint8_t ttl, uint8_t protocol,
                         uint8_t tos, uint32_t source, uint32_t destination) {
  header[0] = 0x45;
  header[1] = tos;
  net_write_be16(header + 2, total);
  net_write_be16(header + 4, id);
  net_write_be16(header + 6, fragment);
  header[8] = ttl;
  header[9] = protocol;
  net_write_be16(header + 10, 0);
  net_write_be32(header + 12, source);
  net_write_be32(header + 16, destination);
  net_write_be16(header + 10, ip_compute_csum(header, IP_HEADER_MIN));
}

static int32_t ip_fragment(struct net_buffer *buffer, const struct rtable *route,
                           uint32_t mtu) {
  const uint8_t *header = buffer->data;
  uint16_t header_length = (uint16_t)((header[0] & 0x0FU) * 4U);
  uint32_t payload = buffer->length - header_length;
  uint32_t chunk = ((mtu - header_length) / 8U) * 8U;
  if (chunk < 8U) {
    NET_INC(ip_statistics, FragFails);
    net_buffer_release(buffer);
    return -KERR_MSGSIZE;
  }
  uint16_t base_fragment = net_read_be16(header + 6);
  uint16_t base_offset = (uint16_t)((base_fragment & IP_OFFSET) * 8U);
  bool base_more = (base_fragment & IP_MF) != 0;
  int32_t status = 0;
  for (uint32_t offset = 0; offset < payload; offset += chunk) {
    uint32_t length = payload - offset < chunk ? payload - offset : chunk;
    bool last = offset + length >= payload;
    struct net_buffer *fragment = net_buffer_alloc(header_length + length);
    if (!fragment) {
      NET_INC(ip_statistics, FragFails);
      status = -KERR_NOBUFS;
      break;
    }
    uint8_t *out = net_buffer_append(fragment, header_length + length);
    memcpy(out, header, header_length);
    memcpy(out + header_length, header + header_length + offset, length);
    uint16_t value = (uint16_t)((base_offset + offset) / 8U);
    if (!last || base_more)
      value |= IP_MF;
    net_write_be16(out + 2, (uint16_t)(header_length + length));
    net_write_be16(out + 6, value);
    net_write_be16(out + 10, 0);
    net_write_be16(out + 10, ip_compute_csum(out, header_length));
    fragment->network_header = fragment->data;
    fragment->sk = buffer->sk;
    NET_INC(ip_statistics, FragCreates);
    int32_t sent = ip_finish_output(fragment, route);
    if (sent && !status)
      status = sent;
  }
  if (!status)
    NET_INC(ip_statistics, FragOKs);
  net_buffer_release(buffer);
  return status;
}

int32_t ip_send(struct net_buffer *buffer, const struct ip_send_args *args) {
  if (!buffer)
    return -KERR_INVAL;
  NET_INC(ip_statistics, OutRequests);
  struct rtable local_route;
  const struct rtable *route = args->route;
  if (!route) {
    int32_t status = ip_route_output(args->destination, args->source, args->oif,
                                     &local_route);
    if (status) {
      NET_INC(ip_statistics, OutNoRoutes);
      net_buffer_release(buffer);
      return status;
    }
    route = &local_route;
  }
  if (route->type == RTN_BROADCAST && !args->broadcast_ok) {
    net_buffer_release(buffer);
    return -KERR_ACCES;
  }
  uint32_t mtu = route->mtu ? route->mtu : route->device->mtu;
  uint8_t *header;
  if (args->hdrincl) {
    if (buffer->length < IP_HEADER_MIN) {
      net_buffer_release(buffer);
      return -KERR_INVAL;
    }
    header = buffer->data;
    uint16_t header_length = (uint16_t)((header[0] & 0x0FU) * 4U);
    if ((header[0] >> 4) != 4 || header_length < IP_HEADER_MIN ||
        header_length > buffer->length) {
      net_buffer_release(buffer);
      return -KERR_INVAL;
    }
    net_write_be16(header + 2, (uint16_t)buffer->length);
    if (!net_read_be16(header + 4))
      net_write_be16(header + 4, ip_new_id());
    if (!net_read_be32(header + 12))
      net_write_be32(header + 12, route->source);
    net_write_be16(header + 10, 0);
    net_write_be16(header + 10, ip_compute_csum(header, header_length));
    if (buffer->length > mtu && (net_read_be16(header + 6) & IP_DF)) {
      net_buffer_release(buffer);
      return -KERR_MSGSIZE;
    }
  } else {
    if (buffer->length + IP_HEADER_MIN > IP_MAX_PACKET) {
      net_buffer_release(buffer);
      return -KERR_MSGSIZE;
    }
    header = net_buffer_push(buffer, IP_HEADER_MIN);
    if (!header) {
      net_buffer_release(buffer);
      return -KERR_NOBUFS;
    }
    uint16_t total = (uint16_t)buffer->length;
    bool df = args->pmtudisc == IP_PMTUDISC_DO || args->pmtudisc == IP_PMTUDISC_PROBE ||
              (args->pmtudisc == IP_PMTUDISC_WANT && total <= mtu);
    if (df && total > mtu) {
      net_buffer_release(buffer);
      return -KERR_MSGSIZE;
    }
    uint8_t ttl = args->ttl ? args->ttl
                            : (ipv4_is_multicast(args->destination) ? 1 : IP_DEFAULT_TTL);
    write_header(header, total, ip_new_id(), df ? IP_DF : 0, ttl, args->protocol,
                 args->tos, route->source, route->destination);
  }
  buffer->network_header = buffer->data;
  if (buffer->length > mtu)
    return ip_fragment(buffer, route, mtu);
  int32_t status = ip_finish_output(buffer, route);
  if (status)
    NET_INC(ip_statistics, OutDiscards);
  return status;
}

int32_t ip_send_sk(struct sock *sk, struct net_buffer *buffer, uint32_t destination,
                   uint8_t protocol, const struct rtable *route) {
  struct inet_sock *inet = inet_sk(sk);
  struct ip_send_args args = {
      .source = route ? route->source : inet->saddr,
      .destination = destination,
      .oif = sk->bound_dev_if,
      .protocol = protocol,
      .ttl = ip_sock_ttl(sk, destination),
      .tos = inet->tos,
      .pmtudisc = inet->pmtudisc,
      .hdrincl = inet->hdrincl && sk->type == SOCK_RAW,
      .dontroute = sock_flag(sk, SOCK_DONTROUTE_FLAG),
      .broadcast_ok = sock_flag(sk, SOCK_BROADCAST_FLAG),
      .route = route,
  };
  return ip_send(buffer, &args);
}

void ip_local_error(struct net_buffer *buffer, int32_t error) {
  (void)error;
  const uint8_t *header = buffer->network_header;
  uint32_t available = (uint32_t)(buffer->data + buffer->length - header);
  if (available < IP_HEADER_MIN)
    return;
  uint16_t header_length = (uint16_t)((header[0] & 0x0FU) * 4U);
  if (header_length < IP_HEADER_MIN || header_length > available)
    return;
  struct icmp_error_info info = {.type = ICMP_DEST_UNREACH,
                                 .code = ICMP_HOST_UNREACH,
                                 .local = true,
                                 .device = buffer->device};
  icmp_deliver_error(&info, header, available);
}
