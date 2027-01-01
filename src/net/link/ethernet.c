// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 *
 * Ethernet: отрезать заголовок на приёме, приклеить на отправке.
 * Общего замка тут больше нет, у каждого пакета свой буфер, а карту сторожит
 * net_device_transmit().
 */
#include "ethernet.h"
#include "../util/byteorder.h"
#include "../../lib/string.h"

#define ETHERNET_HANDLER_CAPACITY 8
#define ETHERNET_TYPE_MINIMUM 0x0600

struct ethernet_handler_entry {
    uint16_t ethertype;
    ethernet_handler handler;
};

static struct ethernet_handler_entry handlers[ETHERNET_HANDLER_CAPACITY];
static struct ethernet_stats counters;

static void count(uint64_t *counter){
    __atomic_fetch_add(counter,1,__ATOMIC_RELAXED);
}

static bool mac_is_valid_destination(const uint8_t mac[6]){
    bool all_zero=true;
    for(uint8_t index=0;index<6;index++){
        if(mac[index]){
            all_zero=false;
            break;
        }
    }
    return !all_zero;
}

void ethernet_init(void){
    memset(handlers,0,sizeof(handlers));
    memset(&counters,0,sizeof(counters));
}

bool ethernet_register_handler(uint16_t ethertype, ethernet_handler handler){
    if(ethertype<ETHERNET_TYPE_MINIMUM || !handler) return false;
    for(uint8_t index=0;index<ETHERNET_HANDLER_CAPACITY;index++){
        if(handlers[index].handler && handlers[index].ethertype==ethertype)
            return false;
    }
    for(uint8_t index=0;index<ETHERNET_HANDLER_CAPACITY;index++){
        if(handlers[index].handler) continue;
        handlers[index].ethertype=ethertype;
        handlers[index].handler=handler;
        return true;
    }
    return false;
}

void ethernet_receive(struct net_buffer *buffer){
    const uint8_t *header=buffer->data;
    if(!net_buffer_pull(buffer,ETHERNET_HEADER_LENGTH)){
        count(&counters.malformed);
        return;
    }
    struct ethernet_packet packet={
        .device=buffer->device,
        .ethertype=net_read_be16(header+12)
    };
    if(packet.ethertype<ETHERNET_TYPE_MINIMUM){
        count(&counters.malformed);
        return;
    }
    memcpy(packet.destination,header,6);
    memcpy(packet.source,header+6,6);
    count(&counters.received);
    for(uint8_t index=0;index<ETHERNET_HANDLER_CAPACITY;index++){
        if(handlers[index].handler
           && handlers[index].ethertype==packet.ethertype){
            handlers[index].handler(buffer,&packet);
            return;
        }
    }
    count(&counters.unsupported);
}

bool ethernet_send(struct net_device *device, const uint8_t destination[6],
                   uint16_t ethertype, struct net_buffer *buffer){
    uint8_t *header=0;
    if(device && destination && mac_is_valid_destination(destination)
       && ethertype>=ETHERNET_TYPE_MINIMUM && buffer
       && buffer->length<=device->mtu)
        header=net_buffer_push(buffer,ETHERNET_HEADER_LENGTH);
    if(!header){
        net_buffer_release(buffer);
        count(&counters.transmit_errors);
        return false;
    }
    memcpy(header,destination,6);
    memcpy(header+6,device->mac,6);
    net_write_be16(header+12,ethertype);
    bool sent=net_device_transmit(device,buffer);
    count(sent ? &counters.transmitted : &counters.transmit_errors);
    return sent;
}

void ethernet_get_stats(struct ethernet_stats *stats){
    if(stats) *stats=counters;
}
