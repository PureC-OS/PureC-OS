#include "udp.h"
#include "udp_endpoint.h"
#include "../util/byteorder.h"
#include "../../lib/string.h"

#define UDP_BINDING_CAPACITY 8

struct udp_binding {
    uint16_t port;
    udp_handler handler;
};

static struct udp_binding bindings[UDP_BINDING_CAPACITY];

/* Сумма вместе с псевдозаголовком. У целой датаграммы выйдет 0xFFFF. */
static uint16_t datagram_sum(uint32_t source, uint32_t destination,
                             const uint8_t *datagram, uint16_t length){
    uint32_t sum=(source>>16)+(source&0xFFFF)
        +(destination>>16)+(destination&0xFFFF)+IPV4_PROTOCOL_UDP+length;
    for(uint32_t i=0;i+1<length;i+=2) sum+=net_read_be16(datagram+i);
    if(length&1) sum+=(uint32_t)datagram[length-1]<<8;
    while(sum>>16) sum=(sum&0xFFFF)+(sum>>16);
    return (uint16_t)sum;
}

static void receive_datagram(struct net_buffer *buffer,
                             const struct ipv4_packet *packet){
    if(buffer->length<UDP_HEADER_LENGTH) return;
    const uint8_t *data=buffer->data;
    uint16_t length=net_read_be16(data+4);
    if(length<UDP_HEADER_LENGTH || length>buffer->length) return;
    /* Ноль вместо суммы разрешён, отправитель просто не стал считать. */
    if(net_read_be16(data+6)
       && datagram_sum(packet->source,packet->destination,data,length)!=0xFFFF)
        return;
    net_buffer_trim(buffer,length);
    (void)net_buffer_pull(buffer,UDP_HEADER_LENGTH);
    struct udp_datagram datagram={
        .buffer=buffer,
        .device=packet->device,
        .source_address=packet->source,
        .destination_address=packet->destination,
        .source_port=net_read_be16(data),
        .destination_port=net_read_be16(data+2),
        .payload=buffer->data,
        .payload_length=(uint16_t)buffer->length
    };
    for(uint8_t index=0;index<UDP_BINDING_CAPACITY;index++){
        if(bindings[index].handler
           && bindings[index].port==datagram.destination_port){
            bindings[index].handler(&datagram);
            return;
        }
    }
    (void)udpe_deliver(&datagram);
}

bool udp_binding_port(uint32_t index, uint16_t *port){
    if(index>=UDP_BINDING_CAPACITY || !bindings[index].handler) return false;
    *port=bindings[index].port;
    return true;
}

bool udp_unbind(uint16_t port){
    for(uint8_t index=0;index<UDP_BINDING_CAPACITY;index++){
        if(bindings[index].handler && bindings[index].port==port){
            bindings[index].handler=0;
            bindings[index].port=0;
            return true;
        }
    }
    return false;
}

bool udp_port_bound(uint16_t port){
    for(uint8_t index=0;index<UDP_BINDING_CAPACITY;index++)
        if(bindings[index].handler && bindings[index].port==port) return true;
    return false;
}

bool udp_init(void){
    memset(bindings,0,sizeof(bindings));
    return ipv4_register_handler(IPV4_PROTOCOL_UDP,receive_datagram);
}

bool udp_bind(uint16_t port, udp_handler handler){
    if(!port || !handler || udpe_port_in_use(port)) return false;
    for(uint8_t index=0;index<UDP_BINDING_CAPACITY;index++){
        if(bindings[index].handler && bindings[index].port==port) return false;
    }
    for(uint8_t index=0;index<UDP_BINDING_CAPACITY;index++){
        if(bindings[index].handler) continue;
        bindings[index].port=port;
        bindings[index].handler=handler;
        return true;
    }
    return false;
}

enum ipv4_send_result udp_send_from(struct net_device *device,
                                    uint32_t source_address,
                                    uint32_t destination_address,
                                    uint16_t source_port,
                                    uint16_t destination_port,
                                    const uint8_t *payload, uint16_t length){
    if(!source_port || !destination_port || (length && !payload)
       || length>UDP_PAYLOAD_MAX_LENGTH) return IPV4_SEND_ERROR;

    struct net_buffer *buffer=net_buffer_from(payload,length);
    if(!buffer) return IPV4_SEND_ERROR;
    uint8_t *header=net_buffer_push(buffer,UDP_HEADER_LENGTH);
    uint16_t total=(uint16_t)buffer->length;
    net_write_be16(header,source_port);
    net_write_be16(header+2,destination_port);
    net_write_be16(header+4,total);
    net_write_be16(header+6,0);
    uint16_t checksum=(uint16_t)~datagram_sum(source_address,
                                              destination_address,header,total);
    /* Ноль значит "суммы нет", поэтому настоящий ноль пишут единицами. */
    net_write_be16(header+6,checksum ? checksum : 0xFFFF);
    return ipv4_send_from(device,source_address,destination_address,
                          IPV4_PROTOCOL_UDP,buffer);
}

enum ipv4_send_result udp_send(struct net_device *device,
                               uint32_t destination_address,
                               uint16_t source_port, uint16_t destination_port,
                               const uint8_t *payload, uint16_t length){
    struct ipv4_interface_config config;
    if(!ipv4_get_config(device,&config)) return IPV4_SEND_ERROR;
    return udp_send_from(device,config.address,destination_address,
                         source_port,destination_port,payload,length);
}
