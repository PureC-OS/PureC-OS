#include "ipv4.h"
#include "../link/arp.h"
#include "../link/ethernet.h"
#include "../util/byteorder.h"
#include "../../lib/string.h"

#define IPV4_HANDLER_CAPACITY 8
#define IPV4_DEFAULT_TTL 64

struct ipv4_handler_entry {
    uint8_t protocol;
    ipv4_handler handler;
};

static struct ipv4_handler_entry handlers[IPV4_HANDLER_CAPACITY];
static struct ipv4_interface_config interfaces[NET_DEVICE_MAX_COUNT];
static uint16_t next_identification=1;

uint16_t ipv4_checksum(const uint8_t *data, uint16_t length){
    uint32_t sum=0;
    while(length>=2){
        sum+=net_read_be16(data);
        data+=2;
        length=(uint16_t)(length-2);
    }
    if(length) sum+=(uint16_t)data[0]<<8;
    while(sum>>16) sum=(sum&0xFFFFU)+(sum>>16);
    return (uint16_t)~sum;
}

static struct ipv4_interface_config *find_interface(
    struct net_device *device, bool allocate){
    struct ipv4_interface_config *free_slot=0;
    for(uint8_t index=0;index<NET_DEVICE_MAX_COUNT;index++){
        if(interfaces[index].device==device) return &interfaces[index];
        if(!interfaces[index].device && !free_slot) free_slot=&interfaces[index];
    }
    if(allocate && free_slot) free_slot->device=device;
    return allocate ? free_slot : 0;
}

static void receive_packet(struct net_buffer *buffer,
                           const struct ethernet_packet *frame){
    const uint8_t *data=buffer->data;
    if(buffer->length<IPV4_HEADER_MIN_LENGTH || (data[0]>>4)!=4){
        frame->device->stats.rx_errors++;
        return;
    }
    uint16_t header_length=(uint16_t)(data[0]&0x0FU)*4U;
    uint16_t total_length=net_read_be16(data+2);
    if(header_length<IPV4_HEADER_MIN_LENGTH || header_length>total_length
       || total_length>buffer->length || ipv4_checksum(data,header_length)){
        frame->device->stats.rx_errors++;
        return;
    }
    uint16_t fragment=net_read_be16(data+6);
    if(fragment&0x3FFFU) return;
    uint32_t destination=net_read_be32(data+16);
    struct ipv4_interface_config *interface=find_interface(frame->device,false);
    if(interface && interface->configured){
        uint32_t directed_broadcast=(interface->address&interface->netmask)
            |~interface->netmask;
        if(destination!=IPV4_BROADCAST && destination!=directed_broadcast
           && destination!=interface->address) return;
    }
    arp_confirm(frame->device,frame->source);
    struct ipv4_packet packet={
        .device=frame->device,
        .source=net_read_be32(data+12),
        .destination=destination,
        .protocol=data[9],
        .ttl=data[8]
    };
    /* Короткий кадр карта добила нулями до 60 байт, хвост это не данные. */
    net_buffer_trim(buffer,total_length);
    (void)net_buffer_pull(buffer,header_length);
    for(uint8_t index=0;index<IPV4_HANDLER_CAPACITY;index++){
        if(handlers[index].handler && handlers[index].protocol==packet.protocol){
            handlers[index].handler(buffer,&packet);
            return;
        }
    }
}

bool ipv4_init(void){
    memset(handlers,0,sizeof(handlers));
    memset(interfaces,0,sizeof(interfaces));
    next_identification=1;
    return ethernet_register_handler(ETHERNET_TYPE_IPV4,receive_packet);
}

bool ipv4_register_handler(uint8_t protocol, ipv4_handler handler){
    if(!protocol || !handler) return false;
    for(uint8_t index=0;index<IPV4_HANDLER_CAPACITY;index++){
        if(handlers[index].handler && handlers[index].protocol==protocol)
            return false;
    }
    for(uint8_t index=0;index<IPV4_HANDLER_CAPACITY;index++){
        if(handlers[index].handler) continue;
        handlers[index].protocol=protocol;
        handlers[index].handler=handler;
        return true;
    }
    return false;
}

bool ipv4_unconfigure(struct net_device *device){
    struct ipv4_interface_config *interface=find_interface(device,false);
    if(!interface) return false;
    __atomic_store_n(&interface->configured,false,__ATOMIC_RELEASE);
    interface->address=0;
    interface->gateway=0;
    return true;
}

bool ipv4_configure(struct net_device *device, uint32_t address,
                    uint32_t netmask, uint32_t gateway){
    if(!device || !device->registered || !address || !netmask) return false;
    struct ipv4_interface_config *interface=find_interface(device,true);
    if(!interface || !arp_set_local_ipv4(device,address)) return false;
    interface->address=address;
    interface->netmask=netmask;
    interface->gateway=gateway;
    __atomic_store_n(&interface->configured,true,__ATOMIC_RELEASE);
    return true;
}

bool ipv4_get_config(struct net_device *device,
                     struct ipv4_interface_config *config){
    if(!device || !config) return false;
    struct ipv4_interface_config *interface=find_interface(device,false);
    if(!interface || !__atomic_load_n(&interface->configured,__ATOMIC_ACQUIRE))
        return false;
    *config=*interface;
    return true;
}

/* На какой MAC слать. */
static enum ipv4_send_result resolve(struct net_device *device,
                                     uint32_t source, uint32_t destination,
                                     uint8_t mac[6]){
    struct ipv4_interface_config config;
    bool configured=ipv4_get_config(device,&config);
    if(source && (!configured || source!=config.address))
        return IPV4_SEND_ERROR;
    if(device->loopback){
        memcpy(mac,device->mac,6);
        return IPV4_SEND_OK;
    }
    if(destination==IPV4_BROADCAST){
        memset(mac,0xFF,6);
        return IPV4_SEND_OK;
    }
    if(!configured) return IPV4_SEND_ERROR;
    uint32_t next_hop=(destination&config.netmask)
            ==(config.address&config.netmask) ? destination : config.gateway;
    if(!next_hop) return IPV4_SEND_ERROR;
    return arp_resolve(device,next_hop,mac) ? IPV4_SEND_OK
                                            : IPV4_SEND_WAITING_ARP;
}

static bool push_header(struct net_buffer *buffer, uint32_t source,
                        uint32_t destination, uint8_t protocol){
    uint8_t *header=net_buffer_push(buffer,IPV4_HEADER_MIN_LENGTH);
    if(!header) return false;
    uint16_t identification=
        __atomic_fetch_add(&next_identification,1,__ATOMIC_RELAXED);
    header[0]=0x45;
    header[1]=0;
    net_write_be16(header+2,(uint16_t)buffer->length);
    net_write_be16(header+4,identification);
    net_write_be16(header+6,0x4000);
    header[8]=IPV4_DEFAULT_TTL;
    header[9]=protocol;
    net_write_be16(header+10,0);
    net_write_be32(header+12,source);
    net_write_be32(header+16,destination);
    net_write_be16(header+10,ipv4_checksum(header,IPV4_HEADER_MIN_LENGTH));
    return true;
}

enum ipv4_send_result ipv4_send_from(struct net_device *device,
                                     uint32_t source, uint32_t destination,
                                     uint8_t protocol,
                                     struct net_buffer *buffer){
    uint8_t mac[6];
    enum ipv4_send_result result=IPV4_SEND_ERROR;
    if(device && protocol && buffer && buffer->length<=IPV4_PAYLOAD_MAX_LENGTH)
        result=resolve(device,source,destination,mac);
    if(result!=IPV4_SEND_OK
       || !push_header(buffer,source,destination,protocol)){
        net_buffer_release(buffer);
        return result==IPV4_SEND_OK ? IPV4_SEND_ERROR : result;
    }
    return ethernet_send(device,mac,ETHERNET_TYPE_IPV4,buffer)
        ? IPV4_SEND_OK : IPV4_SEND_ERROR;
}

enum ipv4_send_result ipv4_send(struct net_device *device,
                                uint32_t destination, uint8_t protocol,
                                struct net_buffer *buffer){
    struct ipv4_interface_config config;
    if(!ipv4_get_config(device,&config)){
        net_buffer_release(buffer);
        return IPV4_SEND_ERROR;
    }
    return ipv4_send_from(device,config.address,destination,protocol,buffer);
}

bool ipv4_parse_address(const char *text, uint32_t *address){
    if(!text || !address) return false;
    uint32_t value=0;
    for(uint8_t part=0;part<4;part++){
        if(*text<'0' || *text>'9') return false;
        uint32_t octet=0;
        uint8_t digits=0;
        while(*text>='0' && *text<='9'){
            octet=octet*10U+(uint32_t)(*text-'0');
            if(octet>255 || ++digits>3) return false;
            text++;
        }
        value=(value<<8)|octet;
        if(part<3){
            if(*text!='.') return false;
            text++;
        }
    }
    if(*text) return false;
    *address=value;
    return true;
}
