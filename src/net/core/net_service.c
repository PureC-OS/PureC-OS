#include "loopback.h"
#include "net_service.h"
#include <net/netdev.h>
#include "../link/ethernet.h"
#include "../link/arp.h"
#include "../network/ipv4.h"
#include "../transport/udp.h"
#include "../transport/tcp.h"
#include "../name/dns.h"
#include "../config/dhcp.h"
#include "../diagnostics/icmp.h"
#include "../wifi/wifi.h"
#include "../../drivers/interrupts/timer.h"
#include <kernel/klog.h>
#include "../../kernel/process/scheduler.h"

#define NET_POLL_BUDGET 64U
#define NET_POLL_INTERVAL_MS 1U

static bool ready;

bool net_service_init(void){
    net_device_registry_init();
    ethernet_init();
    wifi_system_init();
    if(!arp_init()){
        klog(KLOG_ERROR,"net: cannot register ARP Ethernet handler");
        ready=false;
        return false;
    }
    if(!ipv4_init() || !udp_init() || !tcp_init() || !dns_init() || !dhcp_init()
       || !icmp_init()){
        klog(KLOG_ERROR,"net: protocol handler table initialization failed");
        ready=false;
        return false;
    }
    return true;
}

/* Зовётся после drivers_init(): к этому моменту драйверы уже сами
 * зарегистрировали свои карты, а какие именно, сети знать не надо. */
bool net_service_start(void){
    ready=net_device_count()>0;
    (void)loopback_init();
    if(!ready) klog(KLOG_WARN,"net: no supported network adapter found");
    else {
        for(uint32_t index=0;index<net_device_count();index++){
            struct net_device *dev=net_device_get(index);
            if(!dev || dev->loopback) continue;
            if(dev->name[0]=='w' && dev->name[1]=='l' && dev->name[2]=='a' && dev->name[3]=='n')
                continue;
            (void)dhcp_start(dev);
        }
    }
    return ready;
}

bool net_service_is_ready(void){ return ready; }

void net_service_thread(void *argument){
    (void)argument;
    uint64_t last_housekeeping=timer_ticks();
    for(;;){
        uint32_t received=0;
        net_device_poll_all(NET_POLL_BUDGET);
        for(uint32_t device_index=0;device_index<net_device_count();device_index++){
            struct net_device *device=net_device_get(device_index);
            struct net_buffer *buffer;
            while((buffer=net_buffer_queue_pop(&device->rx_queue))){
                ethernet_receive(buffer);
                net_buffer_release(buffer);
                received++;
            }
        }
        uint64_t now=timer_ticks();
        dhcp_poll(now);
        tcp_poll(now);
        wifi_poll(now);
        if(now-last_housekeeping>=1000){
            arp_poll(now);
            last_housekeeping=now;
        }
        /* Выбрали весь бюджет, значит, в карте лежит ещё. Уснём сейчас, и кольцо
         * переполнится, пока мы дрыхнем. */
        if(received>=NET_POLL_BUDGET) scheduler_yield();
        else scheduler_sleep(NET_POLL_INTERVAL_MS);
    }
}
