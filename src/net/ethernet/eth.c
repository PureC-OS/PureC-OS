// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 */
#include <lib/string.h>
#include <net/checksum.h>
#include <net/ethernet.h>

void ether_setup(struct net_device *device) {
  device->type = ARPHRD_ETHER;
  device->hard_header_len = ETH_HLEN;
  device->addr_len = ETH_ALEN;
  memset(device->broadcast, 0xFF, ETH_ALEN);
  device->flags |= IFF_BROADCAST | IFF_MULTICAST;
}

uint16_t eth_type_trans(struct net_buffer *buffer, struct net_device *device) {
  buffer->mac_header = buffer->data;
  if (!net_buffer_pull(buffer, ETH_HLEN))
    return 0;
  const uint8_t *header = buffer->mac_header;
  uint16_t type = net_read_be16(header + 12);
  if (type < ETH_P_802_3_MIN)
    return 0;
  if (is_multicast_ether_addr(header))
    buffer->pkt_type = is_broadcast_ether_addr(header) ? PACKET_BROADCAST
                                                       : PACKET_MULTICAST;
  else if (netif_is_loopback(device))
    buffer->pkt_type = PACKET_LOOPBACK;
  else if (memcmp(header, device->mac, ETH_ALEN) != 0)
    buffer->pkt_type = PACKET_OTHERHOST;
  else
    buffer->pkt_type = PACKET_HOST;
  buffer->protocol = type;
  buffer->network_header = buffer->data;
  return type;
}

bool eth_header(struct net_buffer *buffer, struct net_device *device,
                uint16_t type, const uint8_t *destination) {
  if (!destination || is_zero_ether_addr(destination))
    return false;
  uint8_t *header = net_buffer_push(buffer, ETH_HLEN);
  if (!header)
    return false;
  memcpy(header, destination, ETH_ALEN);
  memcpy(header + ETH_ALEN, device->mac, ETH_ALEN);
  net_write_be16(header + 12, type);
  buffer->mac_header = header;
  buffer->protocol = type;
  buffer->device = device;
  return true;
}

const uint8_t *eth_source(const struct net_buffer *buffer) {
  return buffer->mac_header + ETH_ALEN;
}
