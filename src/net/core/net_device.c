// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 *
 * Список сетевых интерфейсов, отправка и очередь приёма.
 * Очередь без потолка: раньше было кольцо на 16 кадров при бюджете опроса 32,
 * драйвер за проход вталкивал больше, чем влезало, и лишнее тихо улетало в
 * rx_dropped (вместе с ARP-ответами шлюза, сука). Разбирает её тот же поток
 * сразу после опроса.
 */
#include <lib/format.h>
#include <lib/string.h>
#include <net/netdev.h>

#define FRAME_MIN 14U

static struct net_device *devices[NET_DEVICE_MAX_COUNT];
static uint32_t device_count;
static uint32_t ethernet_count;

static void count(uint64_t *counter, uint64_t amount){
    __atomic_fetch_add(counter,amount,__ATOMIC_RELAXED);
}

void net_device_registry_init(void){
    memset(devices,0,sizeof(devices));
    device_count=0;
    ethernet_count=0;
}

bool net_device_register(struct net_device *device){
    if(!device || !device->ops || !device->ops->transmit
       || !device->ops->poll || device->registered
       || device_count>=NET_DEVICE_MAX_COUNT) return false;
    if(!device->mtu || device->mtu>NET_ETHERNET_MTU)
        device->mtu=NET_ETHERNET_MTU;
    devices[device_count++]=device;
    device->registered=true;
    return true;
}

static bool mac_is_valid(const uint8_t mac[6]){
    uint8_t any=0, all=0xFF;
    for(uint32_t index=0;index<6;index++){
        any|=mac[index];
        all&=mac[index];
    }
    /* Младший бит первого байта значит "групповой", у живой карты его нет. */
    return any && all!=0xFF && !(mac[0]&1U);
}

bool netdev_register(struct device *parent, struct net_device *device){
    const uint8_t *mac=device->mac;
    if(!mac_is_valid(mac)){
        dev_err(parent,"invalid MAC address");
        return false;
    }
    kformat(device->name,sizeof(device->name),"eth%u",ethernet_count);
    device->cached_link_up=device->ops->link_up
        && device->ops->link_up(device->driver_context);
    if(!net_device_register(device)){
        dev_err(parent,"cannot register %s",device->name);
        return false;
    }
    ethernet_count++;
    klogf(KLOG_OK,"%s: %s %02x:%02x:%02x:%02x:%02x:%02x link=%s",
          parent->name,device->name,mac[0],mac[1],mac[2],mac[3],mac[4],mac[5],
          device->cached_link_up?"up":"down");
    return true;
}

uint32_t net_device_count(void){ return device_count; }

struct net_device *net_device_get(uint32_t index){
    return index<device_count ? devices[index] : 0;
}

static bool frame_is_sane(const struct net_device *device,
                          const struct net_buffer *buffer){
    return device && device->registered && buffer->length>=FRAME_MIN
        && buffer->length<=NET_ETHERNET_MAX_FRAME_SIZE;
}

bool net_device_transmit(struct net_device *device, struct net_buffer *buffer){
    if(!buffer) return false;
    /* Длину запоминаем сразу: после transmit пакет уже не наш. */
    uint32_t length=buffer->length;
    bool sent=false;
    if(frame_is_sane(device,buffer)){
        uint64_t flags=spin_lock_irqsave(&device->tx_lock);
        sent=device->ops->transmit(device->driver_context,buffer);
        spin_unlock_irqrestore(&device->tx_lock,flags);
    }
    if(!sent){
        net_buffer_release(buffer);
        if(device) count(&device->stats.tx_dropped,1);
        return false;
    }
    count(&device->stats.tx_packets,1);
    count(&device->stats.tx_bytes,length);
    return true;
}

void net_device_poll_all(uint32_t budget_per_device){
    if(!budget_per_device) return;
    for(uint32_t index=0;index<device_count;index++){
        struct net_device *device=devices[index];
        device->ops->poll(device->driver_context,budget_per_device);
        if(device->ops->link_up)
            device->cached_link_up=device->ops->link_up(device->driver_context);
    }
}

bool net_device_receive(struct net_device *device, struct net_buffer *buffer){
    if(!buffer) return false;
    if(!frame_is_sane(device,buffer)){
        net_buffer_release(buffer);
        if(device) count(&device->stats.rx_errors,1);
        return false;
    }
    buffer->device=device;
    count(&device->stats.rx_packets,1);
    count(&device->stats.rx_bytes,buffer->length);
    net_buffer_queue_push(&device->rx_queue,buffer);
    return true;
}

struct net_device *net_device_default(void){
    for(uint32_t index=0;index<net_device_count();index++){
        struct net_device *candidate=net_device_get(index);
        if(candidate && !candidate->loopback && candidate->cached_link_up) return candidate;
    }
    for(uint32_t index=0;index<net_device_count();index++){
        struct net_device *candidate=net_device_get(index);
        if(candidate && !candidate->loopback) return candidate;
    }
    return 0;
}
