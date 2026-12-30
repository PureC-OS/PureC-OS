// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 *
 * Сетевые интерфейсы, ping, список сокетов, состояние TCP.
 */
#pragma once
#include <stdint.h>

#define NETWORK_PING_TARGET_CAPACITY 128

struct network_ping_request {
  char target[NETWORK_PING_TARGET_CAPACITY];
  uint32_t timeout_ms;
  uint16_t sequence;
  uint16_t reserved;
};

struct network_ping_result {
  uint32_t address;
  uint32_t round_trip_ms;
  uint16_t sequence;
  uint8_t ttl;
  uint8_t reserved;
};

#define NET_IF_NAME_CAPACITY 16
#define NET_IF_MAX_COUNT 8
#define NET_CFG_SET_IPV4 1
#define NET_CFG_CLEAR_IPV4 2
#define NET_CFG_SET_DNS 3
#define NET_CFG_DHCP_START 4
#define NET_CFG_DHCP_STOP 5

struct net_if_config {
  char name[NET_IF_NAME_CAPACITY];
  uint32_t op;
  uint32_t address;
  uint32_t netmask;
  uint32_t gateway;
  uint32_t dns;
  uint32_t reserved;
};

#define NET_SOCK_TCP 6
#define NET_SOCK_UDP 17
#define NET_SOCK_STATE_UNCONN 0xFF
#define NET_SOCK_FLAG_KERNEL 1U
#define NET_SOCK_FLAG_ORPHAN 2U
#define NET_SOCK_FLAG_REUSE 4U
#define NET_SOCK_FLAG_BROADCAST 8U
#define NET_SOCKETS_MAX 512

struct net_socket_entry {
  uint8_t protocol;
  uint8_t state;
  uint16_t flags;
  uint32_t local_address;
  uint32_t remote_address;
  uint16_t local_port;
  uint16_t remote_port;
  uint32_t recv_queue;
  uint32_t send_queue;
  uint32_t pid;
  uint32_t uid;
  uint32_t fd;
  char process[32];
  char device[NET_IF_NAME_CAPACITY];
};

struct net_if_info {
  char name[NET_IF_NAME_CAPACITY];
  uint8_t mac[6];
  uint16_t mtu;
  uint32_t link_up;
  uint32_t has_ip;
  uint32_t ip_address;
  uint32_t netmask;
  uint32_t gateway;
  uint32_t dns_server;
  uint32_t dhcp_bound;
  uint64_t rx_packets;
  uint64_t tx_packets;
  uint64_t rx_bytes;
  uint64_t tx_bytes;
  uint64_t rx_dropped;
  uint64_t tx_dropped;
};

struct net_tcp_info {
  uint32_t state;
  uint32_t local_address;
  uint32_t remote_address;
  uint16_t local_port;
  uint16_t remote_port;
  uint32_t bytes_unread;
  uint32_t bytes_unsent;
  uint32_t cwnd;
  uint32_t rto_ms;
};
