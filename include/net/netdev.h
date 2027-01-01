// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 *
 * Сетевой интерфейс, каким его видит стек.
 * От драйвера нужны три функции: отправить пакет, забрать принятое, сказать про
 * кабель. Имена, статистика, очередь приёма и блокировки живут в ядре.
 */
#pragma once
#include <drivers/device.h>
#include <kernel/sync/spinlock.h>
#include <net/buffer.h>
#include <stdbool.h>
#include <stdint.h>

#define NET_DEVICE_NAME_CAPACITY 16
#define NET_DEVICE_MAX_COUNT 8
#define NET_ETHERNET_MTU 1500
#define NET_ETHERNET_MAX_FRAME_SIZE 1522

struct net_device;

struct net_device_ops {
    /* true: пакет теперь твой, освободить его тоже тебе. false: не взял, его
     * освободит ядро. Зовётся под tx_lock с выключенными прерываниями. */
    bool (*transmit)(void *context, struct net_buffer *buffer);
    void (*poll)(void *context, uint32_t budget);
    bool (*link_up)(void *context);
};

struct net_device_stats {
    uint64_t rx_packets;
    uint64_t rx_bytes;
    uint64_t rx_dropped;
    uint64_t rx_errors;
    uint64_t tx_packets;
    uint64_t tx_bytes;
    uint64_t tx_dropped;
    uint64_t tx_errors;
};

struct net_device {
    char name[NET_DEVICE_NAME_CAPACITY];
    uint8_t mac[6];
    uint16_t mtu;
    const struct net_device_ops *ops;
    void *driver_context;
    struct net_device_stats stats;
    bool registered;
    spinlock_t tx_lock; /* отправку по одной сторожит ядро, а не драйвер */
    struct net_buffer_queue rx_queue;
    bool cached_link_up;
    bool loopback;
};

void net_device_registry_init(void);

/* Для драйверов. Проверит MAC, даст имя ethN, зарегистрирует
 * и напишет в лог. До вызова нужны mac, ops, driver_context. */
bool netdev_register(struct device *parent, struct net_device *device);

/* Голая регистрация без имени и проверок: lo и Wi-Fi. */
bool net_device_register(struct net_device *device);
uint32_t net_device_count(void);
struct net_device *net_device_get(uint32_t index);

/* Обе забирают пакет себе в любом случае, даже если вернули false. */
bool net_device_transmit(struct net_device *device, struct net_buffer *buffer);
bool net_device_receive(struct net_device *device, struct net_buffer *buffer);
void net_device_poll_all(uint32_t budget_per_device);
struct net_device *net_device_default(void);
