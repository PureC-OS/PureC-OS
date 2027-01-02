// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 */
#include <lib/string.h>
#include <net/arp.h>
#include <net/checksum.h>
#include <net/debug.h>
#include <net/ethernet.h>
#include <net/icmp.h>
#include <net/inetdevice.h>
#include <net/ip.h>
#include <net/protocol.h>
#include <net/raw.h>
#include <net/route.h>

struct ip_mib ip_statistics;

static const struct net_protocol *protocols[256];

bool inet_add_protocol(const struct net_protocol *protocol, uint8_t number) {
  const struct net_protocol *expected = 0;
  return __atomic_compare_exchange_n(&protocols[number], &expected, protocol,
                                     false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
}

const struct net_protocol *inet_protocol(uint8_t number) {
  return __atomic_load_n(&protocols[number], __ATOMIC_ACQUIRE);
}

static void ip_local_deliver(struct net_buffer *buffer) {
  struct ip_cb *cb = IPCB(buffer);
  if (!net_buffer_pull(buffer, cb->header_length)) {
    NET_INC(ip_statistics, InHdrErrors);
    return;
  }
  buffer->transport_header = buffer->data;
  bool raw = raw_local_deliver(buffer, cb->protocol);
  const struct net_protocol *protocol = inet_protocol(cb->protocol);
  if (protocol) {
    NET_INC(ip_statistics, InDelivers);
    protocol->handler(buffer);
    return;
  }
  if (raw) {
    NET_INC(ip_statistics, InDelivers);
    return;
  }
  NET_INC(ip_statistics, InUnknownProtos);
  if (cb->route_type == RTN_LOCAL)
    icmp_send(buffer, ICMP_DEST_UNREACH, ICMP_PROT_UNREACH, 0);
}

static void ip_rcv(struct net_buffer *buffer, struct net_device *device,
                   struct packet_type *type) {
  (void)type;
  NET_INC(ip_statistics, InReceives);
  if (buffer->pkt_type == PACKET_OTHERHOST)
    return;
  const uint8_t *header = buffer->data;
  if (buffer->length < IP_HEADER_MIN || (header[0] >> 4) != 4) {
    NET_INC(ip_statistics, InHdrErrors);
    return;
  }
  uint16_t header_length = (uint16_t)((header[0] & 0x0FU) * 4U);
  uint16_t total = net_read_be16(header + 2);
  if (header_length < IP_HEADER_MIN || header_length > total) {
    NET_INC(ip_statistics, InHdrErrors);
    return;
  }
  if (total > buffer->length) {
    NET_INC(ip_statistics, InTruncatedPkts);
    return;
  }
  if (ip_compute_csum(header, header_length)) {
    NET_INC(ip_statistics, InCsumErrors);
    return;
  }
  net_buffer_trim(buffer, total);
  buffer->network_header = buffer->data;
  struct ip_cb *cb = IPCB(buffer);
  memset(cb, 0, sizeof(*cb));
  cb->source = net_read_be32(header + 12);
  cb->destination = net_read_be32(header + 16);
  cb->iif = device->ifindex;
  cb->header_length = header_length;
  cb->total_length = total;
  cb->protocol = header[9];
  cb->ttl = header[8];
  cb->tos = header[1];
  if (ipv4_is_multicast(cb->source) || ipv4_is_lbcast(cb->source) ||
      (ipv4_is_loopback(cb->source) && !netif_is_loopback(device))) {
    NET_INC(ip_statistics, InAddrErrors);
    return;
  }
  enum inet_address_type route_type = ip_route_input_type(cb->destination, device);
  if (ipv4_is_loopback(cb->destination) && !netif_is_loopback(device))
    route_type = RTN_UNICAST;
  if (route_type == RTN_UNICAST) {
    NET_INC(ip_statistics, InAddrErrors);
    return;
  }
  cb->route_type = (uint8_t)route_type;
  if (route_type == RTN_LOCAL && !netif_is_loopback(device) &&
      buffer->pkt_type == PACKET_HOST && inet_dev_has_address(device))
    arp_confirm(device, cb->source);
  uint16_t fragment = net_read_be16(header + 6);
  if (fragment & (IP_MF | IP_OFFSET)) {
    NET_INC(ip_statistics, ReasmReqds);
    net_buffer_hold(buffer);
    struct net_buffer *whole = ip_defrag(buffer);
    if (!whole)
      return;
    ip_local_deliver(whole);
    net_buffer_release(whole);
    return;
  }
  ip_local_deliver(buffer);
}

static struct packet_type ip_packet_type = {.type = ETH_P_IP, .func = ip_rcv};

void ip_input_init(void) { dev_add_pack(&ip_packet_type); }
