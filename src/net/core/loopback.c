// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 *
 * lo: что отправили, то и приняли. Тот же самый буфер, без копий.
 */
#include "loopback.h"
#include "../network/ipv4.h"
#include <kernel/klog.h>
#include "../../lib/string.h"

static struct net_device loopback;

static bool loopback_transmit(void *context, struct net_buffer *buffer){
    (void)context;
    /* Приём забирает буфер в любом случае. Вернём false, и ядро освободит его
     * второй раз. */
    (void)net_device_receive(&loopback,buffer);
    return true;
}

static void loopback_poll(void *context, uint32_t budget){
    (void)context;
    (void)budget;
}

static bool loopback_link_up(void *context){
    (void)context;
    return true;
}

static const struct net_device_ops loopback_ops={
    .transmit=loopback_transmit,
    .poll=loopback_poll,
    .link_up=loopback_link_up
};

bool loopback_init(void){
    memset(&loopback,0,sizeof(loopback));
    strncpy(loopback.name,"lo",sizeof(loopback.name)-1);
    loopback.mac[0]=0x02;
    loopback.mac[5]=0x01;
    loopback.mtu=NET_ETHERNET_MTU;
    loopback.ops=&loopback_ops;
    loopback.loopback=true;
    if(!net_device_register(&loopback)){
        klog(KLOG_WARN,"net: cannot register loopback device");
        return false;
    }
    if(!ipv4_configure(&loopback,0x7F000001U,0xFF000000U,0)){
        klog(KLOG_WARN,"net: cannot configure 127.0.0.1 on lo");
        return false;
    }
    klog(KLOG_OK,"net: lo 127.0.0.1/8 up");
    return true;
}
