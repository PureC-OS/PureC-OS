#include <arch/arch.h>
#include <net/netdev.h>
#include "../../lib/string.h"
#include "../../lib/format.h"
#include "../../mm/kmalloc.h"

/* RX-очередь без потолка: раньше было кольцо на 16 кадров при бюджете опроса 32,
 * драйвер за проход вталкивал больше, чем влезало, и лишнее тихо улетало в
 * rx_dropped (вместе с ARP-ответами шлюза, сука). Теперь каждый кадр — свой
 * узел из kmalloc ровно по длине, разбирает их тот же поток сразу после опроса. */
struct net_rx_node {
    struct net_rx_node *next;
    uint16_t length;
    uint8_t data[];
};

struct net_rx_queue {
    struct net_rx_node *head;
    struct net_rx_node *tail;
    volatile bool locked;
};

static struct net_device *devices[NET_DEVICE_MAX_COUNT];
static struct net_rx_queue rx_queues[NET_DEVICE_MAX_COUNT];
static uint32_t device_count;
static uint32_t ethernet_count;

static void queue_lock(struct net_rx_queue *queue){
    while(__atomic_test_and_set(&queue->locked,__ATOMIC_ACQUIRE))
        arch_cpu_relax();
}

static void queue_unlock(struct net_rx_queue *queue){
    __atomic_clear(&queue->locked,__ATOMIC_RELEASE);
}

static int32_t device_index(const struct net_device *device){
    for(uint32_t index=0;index<device_count;index++){
        if(devices[index]==device) return (int32_t)index;
    }
    return -1;
}

void net_device_registry_init(void){
    memset(devices,0,sizeof(devices));
    memset(rx_queues,0,sizeof(rx_queues));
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
    device->serialize_tx=true;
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

bool net_device_transmit(struct net_device *device,
                         const uint8_t *frame, uint16_t length){
    if(!device || !device->registered || !frame || length<14
       || length>NET_ETHERNET_MAX_FRAME_SIZE){
        if(device) device->stats.tx_dropped++;
        return false;
    }
    bool sent;
    if(device->serialize_tx){
        uint64_t flags=spin_lock_irqsave(&device->tx_lock);
        sent=device->ops->transmit(device->driver_context,frame,length);
        spin_unlock_irqrestore(&device->tx_lock,flags);
    } else {
        sent=device->ops->transmit(device->driver_context,frame,length);
    }
    if(!sent){
        device->stats.tx_dropped++;
        return false;
    }
    device->stats.tx_packets++;
    device->stats.tx_bytes+=length;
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

bool net_device_receive(struct net_device *device,
                        const uint8_t *frame, uint16_t length){
    int32_t index=device_index(device);
    if(index<0 || !frame || length<14 || length>NET_ETHERNET_MAX_FRAME_SIZE){
        if(device) device->stats.rx_errors++;
        return false;
    }
    struct net_rx_node *node=kmalloc(sizeof(*node)+length);
    if(!node){
        device->stats.rx_dropped++;
        return false;
    }
    node->next=0;
    node->length=length;
    memcpy(node->data,frame,length);
    struct net_rx_queue *queue=&rx_queues[index];
    queue_lock(queue);
    if(queue->tail) queue->tail->next=node;
    else queue->head=node;
    queue->tail=node;
    queue_unlock(queue);
    device->stats.rx_packets++;
    device->stats.rx_bytes+=length;
    return true;
}

bool net_device_dequeue(struct net_device *device, struct net_frame *frame){
    int32_t index=device_index(device);
    if(index<0 || !frame) return false;
    struct net_rx_queue *queue=&rx_queues[index];
    queue_lock(queue);
    struct net_rx_node *node=queue->head;
    if(node){
        queue->head=node->next;
        if(!queue->head) queue->tail=0;
    }
    queue_unlock(queue);
    if(!node) return false;
    frame->length=node->length;
    memcpy(frame->data,node->data,node->length);
    kfree(node);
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
