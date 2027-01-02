// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 */
#include <drivers/interrupts/timer.h>
#include <kernel/sync/spinlock.h>
#include <lib/string.h>
#include <net/checksum.h>
#include <net/debug.h>
#include <net/icmp.h>
#include <net/inetdevice.h>
#include <net/ip.h>
#include <net/ping.h>
#include <net/protocol.h>
#include <net/raw.h>
#include <net/route.h>
#include <uapi/kernel/errno.h>

#define ICMP_ERROR_PACKET_MAX 576U
#define ICMP_RATE_PER_SECOND 1000U
#define ICMP_RATE_BURST 50U
#define IPTOS_PREC_INTERNETCONTROL 0xC0U

struct icmp_mib icmp_statistics;

static spinlock_t rate_lock = SPINLOCK_INIT;
static uint64_t rate_tokens = ICMP_RATE_BURST;
static uint64_t rate_stamp;
static bool echo_ignore_broadcasts = true;

static bool rate_allow(void) {
  uint64_t now = timer_ticks();
  uint64_t irq = spin_lock_irqsave(&rate_lock);
  uint64_t refill = (now - rate_stamp) * ICMP_RATE_PER_SECOND / 1000ULL;
  if (refill) {
    rate_tokens += refill;
    if (rate_tokens > ICMP_RATE_BURST)
      rate_tokens = ICMP_RATE_BURST;
    rate_stamp = now;
  }
  bool allowed = rate_tokens > 0;
  if (allowed)
    rate_tokens--;
  spin_unlock_irqrestore(&rate_lock, irq);
  return allowed;
}

int32_t icmp_error_to_errno(uint8_t type, uint8_t code, bool *fatal) {
  *fatal = false;
  if (type == ICMP_TIME_EXCEEDED)
    return KERR_HOSTUNREACH;
  if (type == ICMP_PARAMETERPROB)
    return KERR_PROTO;
  if (type != ICMP_DEST_UNREACH)
    return 0;
  switch (code) {
  case ICMP_NET_UNREACH:
  case ICMP_NET_UNR_TOS:
    return KERR_NETUNREACH;
  case ICMP_HOST_UNREACH:
  case ICMP_HOST_UNR_TOS:
    return KERR_HOSTUNREACH;
  case ICMP_PROT_UNREACH:
    *fatal = true;
    return KERR_NOPROTOOPT;
  case ICMP_PORT_UNREACH:
    *fatal = true;
    return KERR_CONNREFUSED;
  case ICMP_FRAG_NEEDED:
    return KERR_MSGSIZE;
  case ICMP_SR_FAILED:
    return KERR_OPNOTSUPP;
  case ICMP_NET_UNKNOWN:
  case ICMP_NET_ANO:
    *fatal = true;
    return KERR_NETUNREACH;
  default:
    *fatal = true;
    return KERR_HOSTUNREACH;
  }
}

void icmp_deliver_error(struct icmp_error_info *error, const uint8_t *ip_header,
                        uint32_t length) {
  if (length < IP_HEADER_MIN)
    return;
  uint16_t header_length = (uint16_t)((ip_header[0] & 0x0FU) * 4U);
  if ((ip_header[0] >> 4) != 4 || header_length < IP_HEADER_MIN ||
      header_length > length)
    return;
  error->source = net_read_be32(ip_header + 12);
  error->destination = net_read_be32(ip_header + 16);
  error->protocol = ip_header[9];
  error->transport = ip_header + header_length;
  error->transport_length = length - header_length;
  error->error = icmp_error_to_errno(error->type, error->code, &error->fatal);
  if (error->type == ICMP_DEST_UNREACH && error->code == ICMP_FRAG_NEEDED &&
      error->info)
    ipv4_update_pmtu(error->destination, error->info);
  net_dbg("icmp: error type %u code %u for " NET_IPV4_FMT " -> " NET_IPV4_FMT
          " proto %u%s", error->type, error->code, NET_IPV4_ARGS(error->source),
          NET_IPV4_ARGS(error->destination), error->protocol,
          error->local ? " (local)" : "");
  raw_icmp_error(error);
  const struct net_protocol *protocol = inet_protocol(error->protocol);
  if (protocol && protocol->err_handler)
    protocol->err_handler(error);
}

static void icmp_reply(struct net_buffer *request, uint8_t type,
                       const uint8_t *body, uint32_t length) {
  const struct ip_cb *cb = IPCB(request);
  struct net_buffer *reply = net_buffer_alloc(length);
  if (!reply)
    return;
  uint8_t *out = net_buffer_append(reply, length);
  memcpy(out, body, length);
  out[0] = type;
  out[1] = 0;
  net_write_be16(out + 2, 0);
  net_write_be16(out + 2, ip_compute_csum(out, length));
  uint32_t source = cb->route_type == RTN_LOCAL ? cb->destination : 0;
  if (source && inet_addr_type(source) != RTN_LOCAL &&
      !ipv4_is_loopback(source))
    source = 0;
  struct ip_send_args args = {.source = source,
                              .destination = cb->source,
                              .protocol = IPPROTO_ICMP,
                              .tos = cb->tos,
                              .pmtudisc = IP_PMTUDISC_DONT};
  if (!source)
    args.oif = cb->iif;
  NET_INC(icmp_statistics, OutMsgs);
  if (ip_send(reply, &args))
    NET_INC(icmp_statistics, OutErrors);
}

static void icmp_unreach(struct net_buffer *buffer, const uint8_t *message) {
  uint8_t type = message[0];
  if (type == ICMP_DEST_UNREACH)
    NET_INC(icmp_statistics, InDestUnreachs);
  else if (type == ICMP_TIME_EXCEEDED)
    NET_INC(icmp_statistics, InTimeExcds);
  else if (type == ICMP_PARAMETERPROB)
    NET_INC(icmp_statistics, InParmProbs);
  if (buffer->length < ICMP_HEADER_LENGTH + IP_HEADER_MIN + 8U)
    return;
  struct icmp_error_info error = {.type = type,
                                  .code = message[1],
                                  .device = buffer->device};
  if (type == ICMP_DEST_UNREACH && message[1] == ICMP_FRAG_NEEDED)
    error.info = net_read_be16(message + 6);
  if (type == ICMP_PARAMETERPROB)
    error.info = message[4];
  icmp_deliver_error(&error, message + ICMP_HEADER_LENGTH,
                     buffer->length - ICMP_HEADER_LENGTH);
}

static void icmp_timestamp(struct net_buffer *buffer, const uint8_t *message) {
  NET_INC(icmp_statistics, InTimestamps);
  if (buffer->length < 20U)
    return;
  uint8_t body[20];
  memcpy(body, message, 20);
  uint32_t stamp = (uint32_t)(timer_ticks() % 86400000ULL) | 0x80000000U;
  net_write_be32(body + 12, stamp);
  net_write_be32(body + 16, stamp);
  NET_INC(icmp_statistics, OutTimestampReps);
  icmp_reply(buffer, ICMP_TIMESTAMPREPLY, body, sizeof(body));
}

static void icmp_rcv(struct net_buffer *buffer) {
  NET_INC(icmp_statistics, InMsgs);
  const uint8_t *message = buffer->data;
  if (buffer->length < ICMP_HEADER_LENGTH) {
    NET_INC(icmp_statistics, InErrors);
    return;
  }
  if (ip_compute_csum(message, buffer->length)) {
    NET_INC(icmp_statistics, InCsumErrors);
    NET_INC(icmp_statistics, InErrors);
    return;
  }
  const struct ip_cb *cb = IPCB(buffer);
  bool broadcast = cb->route_type == RTN_BROADCAST || cb->route_type == RTN_MULTICAST;
  switch (message[0]) {
  case ICMP_ECHO:
    NET_INC(icmp_statistics, InEchos);
    if (broadcast && echo_ignore_broadcasts)
      return;
    NET_INC(icmp_statistics, OutEchoReps);
    icmp_reply(buffer, ICMP_ECHOREPLY, message, buffer->length);
    return;
  case ICMP_ECHOREPLY:
    NET_INC(icmp_statistics, InEchoReps);
    (void)ping_rcv(buffer);
    return;
  case ICMP_TIMESTAMP:
    if (!broadcast)
      icmp_timestamp(buffer, message);
    return;
  case ICMP_DEST_UNREACH:
  case ICMP_TIME_EXCEEDED:
  case ICMP_PARAMETERPROB:
    if (!broadcast)
      icmp_unreach(buffer, message);
    return;
  case ICMP_REDIRECT:
    NET_INC(icmp_statistics, InRedirects);
    return;
  default:
    return;
  }
}

static bool is_icmp_error(uint8_t type) {
  return type == ICMP_DEST_UNREACH || type == ICMP_SOURCE_QUENCH ||
         type == ICMP_REDIRECT || type == ICMP_TIME_EXCEEDED ||
         type == ICMP_PARAMETERPROB;
}

void icmp_send(const struct net_buffer *original, uint8_t type, uint8_t code,
               uint32_t info) {
  const uint8_t *header = original->network_header;
  uint32_t available = (uint32_t)(original->data + original->length - header);
  if (available < IP_HEADER_MIN)
    return;
  uint16_t header_length = (uint16_t)((header[0] & 0x0FU) * 4U);
  if (header_length < IP_HEADER_MIN || header_length > available)
    return;
  const struct ip_cb *cb = IPCB_CONST(original);
  uint32_t source = net_read_be32(header + 12);
  uint32_t destination = net_read_be32(header + 16);
  if (!source || ipv4_is_lbcast(source) || ipv4_is_multicast(source) ||
      ipv4_is_lbcast(destination) || ipv4_is_multicast(destination) ||
      cb->route_type == RTN_BROADCAST || cb->route_type == RTN_MULTICAST ||
      original->pkt_type == PACKET_BROADCAST || original->pkt_type == PACKET_MULTICAST)
    return;
  if (net_read_be16(header + 6) & IP_OFFSET)
    return;
  if (header[9] == IPPROTO_ICMP && available >= header_length + 1U &&
      is_icmp_error(header[header_length]))
    return;
  if (!rate_allow()) {
    NET_INC(icmp_statistics, OutRateLimited);
    return;
  }
  uint32_t quote = available;
  if (quote > ICMP_ERROR_PACKET_MAX - IP_HEADER_MIN - ICMP_HEADER_LENGTH)
    quote = ICMP_ERROR_PACKET_MAX - IP_HEADER_MIN - ICMP_HEADER_LENGTH;
  struct net_buffer *buffer = net_buffer_alloc(ICMP_HEADER_LENGTH + quote);
  if (!buffer)
    return;
  uint8_t *out = net_buffer_append(buffer, ICMP_HEADER_LENGTH + quote);
  memset(out, 0, ICMP_HEADER_LENGTH);
  out[0] = type;
  out[1] = code;
  if (type == ICMP_DEST_UNREACH && code == ICMP_FRAG_NEEDED)
    net_write_be16(out + 6, (uint16_t)info);
  else if (type == ICMP_PARAMETERPROB)
    out[4] = (uint8_t)info;
  memcpy(out + ICMP_HEADER_LENGTH, header, quote);
  net_write_be16(out + 2, ip_compute_csum(out, ICMP_HEADER_LENGTH + quote));
  uint32_t reply_source = inet_addr_type(destination) == RTN_LOCAL ? destination : 0;
  struct ip_send_args args = {.source = reply_source,
                              .destination = source,
                              .protocol = IPPROTO_ICMP,
                              .tos = (uint8_t)((header[1] & 0x1EU) | IPTOS_PREC_INTERNETCONTROL),
                              .pmtudisc = IP_PMTUDISC_DONT};
  if (!reply_source && cb->iif)
    args.oif = cb->iif;
  NET_INC(icmp_statistics, OutMsgs);
  if (type == ICMP_DEST_UNREACH)
    NET_INC(icmp_statistics, OutDestUnreachs);
  else if (type == ICMP_TIME_EXCEEDED)
    NET_INC(icmp_statistics, OutTimeExcds);
  if (ip_send(buffer, &args))
    NET_INC(icmp_statistics, OutErrors);
}

static const struct net_protocol icmp_protocol = {.handler = icmp_rcv,
                                                  .err_handler = ping_err};

void icmp_init(void) { (void)inet_add_protocol(&icmp_protocol, IPPROTO_ICMP); }
