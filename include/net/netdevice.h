// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 */
#pragma once
#include <drivers/device.h>
#include <kernel/sync/spinlock.h>
#include <net/buffer.h>
#include <stdbool.h>
#include <stdint.h>

#define IFNAMSIZ 16
#define NET_DEVICE_NAME_CAPACITY IFNAMSIZ
#define NET_ETHERNET_MTU 1500
#define NET_ETHERNET_MAX_FRAME_SIZE 1522
#define NET_DEVICE_TX_QUEUE_LEN 1000U

#define IFF_UP 0x1U
#define IFF_BROADCAST 0x2U
#define IFF_DEBUG 0x4U
#define IFF_LOOPBACK 0x8U
#define IFF_POINTOPOINT 0x10U
#define IFF_RUNNING 0x40U
#define IFF_NOARP 0x80U
#define IFF_PROMISC 0x100U
#define IFF_MULTICAST 0x1000U
#define IFF_LOWER_UP 0x10000U

#define ARPHRD_ETHER 1
#define ARPHRD_LOOPBACK 772
#define ARPHRD_IEEE80211 801

struct net_device_ops {
  bool (*transmit)(void *context, struct net_buffer *buffer);
  void (*poll)(void *context, uint32_t budget);
  bool (*link_up)(void *context);
};

struct net_device_stats {
  uint64_t rx_packets;
  uint64_t rx_bytes;
  uint64_t rx_dropped;
  uint64_t rx_errors;
  uint64_t rx_nohandler;
  uint64_t multicast;
  uint64_t tx_packets;
  uint64_t tx_bytes;
  uint64_t tx_dropped;
  uint64_t tx_errors;
  uint64_t tx_requeued;
};

struct in_device;

struct net_device {
  struct net_device *next;
  char name[IFNAMSIZ];
  int32_t ifindex;
  uint32_t flags;
  uint16_t type;
  uint16_t mtu;
  uint16_t hard_header_len;
  uint8_t addr_len;
  uint8_t mac[6];
  uint8_t broadcast[6];
  const struct net_device_ops *ops;
  void *driver_context;
  struct net_device_stats stats;
  bool registered;
  bool cached_link_up;
  spinlock_t tx_lock;
  struct net_buffer_queue rx_queue;
  struct net_buffer_queue tx_backlog;
  uint32_t tx_queue_len;
  struct in_device *ip_ptr;
};

enum netdev_event {
  NETDEV_REGISTER = 1,
  NETDEV_UP = 2,
  NETDEV_DOWN = 3,
  NETDEV_CHANGE = 4,
};

struct netdev_notifier {
  struct netdev_notifier *next;
  void (*notify)(struct net_device *device, enum netdev_event event);
};

struct packet_type {
  struct packet_type *next;
  uint16_t type;
  struct net_device *device;
  void (*func)(struct net_buffer *buffer, struct net_device *device,
               struct packet_type *type);
};

#define ETH_P_ALL 0x0003

bool netdev_register(struct device *parent, struct net_device *device);
bool net_device_register(struct net_device *device);
void register_netdevice_notifier(struct netdev_notifier *notifier);

struct net_device *net_device_first(void);
struct net_device *net_device_next(const struct net_device *device);
uint32_t net_device_count(void);
struct net_device *net_device_get(uint32_t index);
struct net_device *dev_get_by_name(const char *name);
struct net_device *dev_get_by_index(int32_t ifindex);
struct net_device *net_device_default(void);

static inline bool netif_running(const struct net_device *device) {
  return (device->flags & IFF_UP) != 0;
}
static inline bool netif_carrier_ok(const struct net_device *device) {
  return device->cached_link_up;
}
static inline bool netif_is_loopback(const struct net_device *device) {
  return (device->flags & IFF_LOOPBACK) != 0;
}

int32_t dev_change_flags(struct net_device *device, uint32_t flags);
void netif_carrier_changed(struct net_device *device, bool up);

void dev_add_pack(struct packet_type *type);
bool dev_queue_xmit(struct net_buffer *buffer);
bool net_device_transmit(struct net_device *device, struct net_buffer *buffer);
bool net_device_receive(struct net_device *device, struct net_buffer *buffer);
void net_device_poll_all(uint32_t budget_per_device);
uint32_t net_rx_action(uint32_t budget);
void net_tx_action(void);
