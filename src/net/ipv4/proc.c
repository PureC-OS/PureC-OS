// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 */
#include <kernel/process/process.h>
#include <lib/string.h>
#include <mm/kmalloc.h>
#include <net/ip.h>
#include <net/proc.h>
#include <net/snmp.h>
#include <net/tcp.h>
#include <net/udp.h>
#include <uapi/net/net.h>

static const uint8_t legacy_state[] = {0, 4, 2, 3, 5, 6, 10, 0, 7, 9, 1, 8};

#define U(x) ((unsigned long long)(x))

static void show_snmp(struct seq_out *out) {
  const struct ip_mib *ip = &ip_statistics;
  seq_printf(out, "Ip: Forwarding DefaultTTL InReceives InHdrErrors InAddrErrors ForwDatagrams InUnknownProtos InDiscards InDelivers OutRequests OutDiscards OutNoRoutes ReasmTimeout ReasmReqds ReasmOKs ReasmFails FragOKs FragFails FragCreates\n");
  seq_printf(out, "Ip: 2 %u %llu %llu %llu 0 %llu %llu %llu %llu %llu %llu %llu %llu %llu %llu %llu %llu %llu\n",
             IP_DEFAULT_TTL, U(ip->InReceives), U(ip->InHdrErrors), U(ip->InAddrErrors),
             U(ip->InUnknownProtos), U(ip->InDiscards), U(ip->InDelivers),
             U(ip->OutRequests), U(ip->OutDiscards), U(ip->OutNoRoutes),
             U(ip->ReasmTimeout), U(ip->ReasmReqds), U(ip->ReasmOKs), U(ip->ReasmFails),
             U(ip->FragOKs), U(ip->FragFails), U(ip->FragCreates));
  const struct icmp_mib *ic = &icmp_statistics;
  seq_printf(out, "Icmp: InMsgs InErrors InCsumErrors InDestUnreachs InTimeExcds InParmProbs InRedirects InEchos InEchoReps InTimestamps OutMsgs OutErrors OutRateLimited OutDestUnreachs OutTimeExcds OutEchos OutEchoReps OutTimestampReps\n");
  seq_printf(out, "Icmp: %llu %llu %llu %llu %llu %llu %llu %llu %llu %llu %llu %llu %llu %llu %llu %llu %llu %llu\n",
             U(ic->InMsgs), U(ic->InErrors), U(ic->InCsumErrors), U(ic->InDestUnreachs),
             U(ic->InTimeExcds), U(ic->InParmProbs), U(ic->InRedirects), U(ic->InEchos),
             U(ic->InEchoReps), U(ic->InTimestamps), U(ic->OutMsgs), U(ic->OutErrors),
             U(ic->OutRateLimited), U(ic->OutDestUnreachs), U(ic->OutTimeExcds),
             U(ic->OutEchos), U(ic->OutEchoReps), U(ic->OutTimestampReps));
  const struct tcp_mib *t = &tcp_statistics;
  seq_printf(out, "Tcp: RtoAlgorithm RtoMin RtoMax MaxConn ActiveOpens PassiveOpens AttemptFails EstabResets CurrEstab InSegs OutSegs RetransSegs InErrs OutRsts InCsumErrors\n");
  seq_printf(out, "Tcp: 1 %u %u -1 %llu %llu %llu %llu %llu %llu %llu %llu %llu %llu %llu\n",
             TCP_RTO_MIN_MS, TCP_RTO_MAX_MS, U(t->ActiveOpens), U(t->PassiveOpens),
             U(t->AttemptFails), U(t->EstabResets), U(t->CurrEstab), U(t->InSegs),
             U(t->OutSegs), U(t->RetransSegs), U(t->InErrs), U(t->OutRsts),
             U(t->InCsumErrors));
  const struct udp_mib *u = &udp_statistics;
  seq_printf(out, "Udp: InDatagrams NoPorts InErrors OutDatagrams RcvbufErrors SndbufErrors InCsumErrors\n");
  seq_printf(out, "Udp: %llu %llu %llu %llu %llu %llu %llu\n", U(u->InDatagrams),
             U(u->NoPorts), U(u->InErrors), U(u->OutDatagrams), U(u->RcvbufErrors),
             U(u->SndbufErrors), U(u->InCsumErrors));
}

static void show_netstat(struct seq_out *out) {
  const struct tcp_mib *t = &tcp_statistics;
  seq_printf(out, "TcpExt: ListenOverflows ListenDrops DelayedACKs TCPFastRetrans TCPTimeouts TCPOFOQueue TCPOFODrop TCPSACKRecv TCPWinProbe TCPKeepAlive\n");
  seq_printf(out, "TcpExt: %llu %llu %llu %llu %llu %llu %llu %llu %llu %llu\n",
             U(t->ListenOverflows), U(t->ListenDrops), U(t->DelayedACKs),
             U(t->FastRetrans), U(t->Timeouts), U(t->OfoQueue), U(t->OfoDrop),
             U(t->SackRecv), U(t->ZeroWindowProbes), U(t->KeepAliveProbes));
  const struct ip_mib *ip = &ip_statistics;
  seq_printf(out, "IpExt: InNoRoutes InTruncatedPkts InCsumErrors\n");
  seq_printf(out, "IpExt: %llu %llu %llu\n", U(ip->InNoRoutes), U(ip->InTruncatedPkts),
             U(ip->InCsumErrors));
}

static void show_sockstat(struct seq_out *out) {
  struct tcp_sock_info *tcp;
  uint32_t tcp_total = tcp_snapshot(&tcp);
  uint32_t orphan = 0, timewait = 0;
  for (uint32_t i = 0; i < tcp_total; i++) {
    if (tcp[i].orphan)
      orphan++;
    if (tcp[i].state == TCP_TIME_WAIT)
      timewait++;
  }
  kfree(tcp);
  struct udp_sock_info *udp;
  uint32_t udp_total = udp_snapshot(&udp);
  kfree(udp);
  seq_printf(out, "TCP: inuse %u orphan %u tw %u\n", tcp_total, orphan, timewait);
  seq_printf(out, "UDP: inuse %u\n", udp_total);
  seq_printf(out, "FRAG: memory %u\n", ip_frag_memory());
}

static struct proc_dir_entry snmp_entry = {.name = "snmp", .show = show_snmp};
static struct proc_dir_entry netstat_entry = {.name = "netstat", .show = show_netstat};
static struct proc_dir_entry sockstat_entry = {.name = "sockstat", .show = show_sockstat};

void ipv4_proc_init(void) {
  proc_net_register(&snmp_entry);
  proc_net_register(&netstat_entry);
  proc_net_register(&sockstat_entry);
}

struct cursor {
  struct net_socket_entry *out;
  uint32_t capacity;
  uint32_t offset;
  uint32_t seen;
  uint32_t written;
};

static struct net_socket_entry *next_slot(struct cursor *c) {
  if (c->written >= c->capacity || c->seen++ < c->offset)
    return 0;
  struct net_socket_entry *e = &c->out[c->written++];
  memset(e, 0, sizeof(*e));
  return e;
}

static void set_owner(struct net_socket_entry *e, int32_t socket_id, uint32_t pid,
                      uint32_t uid, bool kernel) {
  uint32_t fd = 0;
  if (socket_id >= 0 && process_socket_owner(socket_id, &e->pid, &e->uid, &fd, e->process,
                                             sizeof(e->process))) {
    e->fd = fd;
    return;
  }
  if (kernel || !pid) {
    e->flags |= NET_SOCK_FLAG_KERNEL;
    strncpy(e->process, "kernel", sizeof(e->process) - 1);
    return;
  }
  e->pid = pid;
  e->uid = uid;
}

int32_t net_socket_list(struct net_socket_entry *out, uint32_t capacity, uint32_t offset) {
  struct cursor c = {out, capacity, offset, 0, 0};
  struct tcp_sock_info *tcp;
  uint32_t tcp_total = tcp_snapshot(&tcp);
  for (uint32_t i = 0; i < tcp_total; i++) {
    struct net_socket_entry *e = next_slot(&c);
    if (!e)
      continue;
    const struct tcp_sock_info *s = &tcp[i];
    e->protocol = NET_SOCK_TCP;
    e->state = s->state < sizeof(legacy_state) ? legacy_state[s->state] : 0;
    e->local_address = s->local_address;
    e->local_port = s->local_port;
    e->remote_address = s->remote_address;
    e->remote_port = s->remote_port;
    e->recv_queue = s->rx_queue;
    e->send_queue = s->tx_queue;
    if (s->flags & (SOCK_REUSEADDR_FLAG | SOCK_REUSEPORT_FLAG))
      e->flags |= NET_SOCK_FLAG_REUSE;
    if (s->orphan) {
      e->flags |= NET_SOCK_FLAG_ORPHAN;
      continue;
    }
    set_owner(e, s->socket_id, s->owner_pid, s->owner_uid, (s->flags & SOCK_KERNEL_FLAG) != 0);
  }
  kfree(tcp);
  struct udp_sock_info *udp;
  uint32_t udp_total = udp_snapshot(&udp);
  for (uint32_t i = 0; i < udp_total; i++) {
    struct net_socket_entry *e = next_slot(&c);
    if (!e)
      continue;
    const struct udp_sock_info *s = &udp[i];
    e->protocol = NET_SOCK_UDP;
    e->state = s->connected ? legacy_state[TCP_ESTABLISHED] : NET_SOCK_STATE_UNCONN;
    e->local_address = s->local_address;
    e->local_port = s->local_port;
    e->remote_address = s->remote_address;
    e->remote_port = s->remote_port;
    e->recv_queue = s->queued_bytes;
    if (s->flags & (SOCK_REUSEADDR_FLAG | SOCK_REUSEPORT_FLAG))
      e->flags |= NET_SOCK_FLAG_REUSE;
    if (s->flags & SOCK_BROADCAST_FLAG)
      e->flags |= NET_SOCK_FLAG_BROADCAST;
    if (s->bound_dev_if) {
      struct net_device *device = dev_get_by_index(s->bound_dev_if);
      if (device)
        strncpy(e->device, device->name, sizeof(e->device) - 1);
    }
    set_owner(e, s->socket_id, s->owner_pid, s->owner_uid,
              s->kernel || (s->flags & SOCK_KERNEL_FLAG));
  }
  kfree(udp);
  return (int32_t)c.written;
}
