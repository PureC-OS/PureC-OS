// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 */
#pragma once
#include <stdint.h>

#define NET_INC(mib, field) __atomic_fetch_add(&(mib).field, 1, __ATOMIC_RELAXED)
#define NET_ADD(mib, field, amount)                                            \
  __atomic_fetch_add(&(mib).field, (amount), __ATOMIC_RELAXED)
#define NET_DEC(mib, field) __atomic_fetch_sub(&(mib).field, 1, __ATOMIC_RELAXED)

struct ip_mib {
  uint64_t InReceives;
  uint64_t InHdrErrors;
  uint64_t InAddrErrors;
  uint64_t InUnknownProtos;
  uint64_t InDiscards;
  uint64_t InDelivers;
  uint64_t OutRequests;
  uint64_t OutDiscards;
  uint64_t OutNoRoutes;
  uint64_t ReasmTimeout;
  uint64_t ReasmReqds;
  uint64_t ReasmOKs;
  uint64_t ReasmFails;
  uint64_t FragOKs;
  uint64_t FragFails;
  uint64_t FragCreates;
  uint64_t InNoRoutes;
  uint64_t InTruncatedPkts;
  uint64_t InCsumErrors;
};

struct icmp_mib {
  uint64_t InMsgs;
  uint64_t InErrors;
  uint64_t InCsumErrors;
  uint64_t InDestUnreachs;
  uint64_t InTimeExcds;
  uint64_t InParmProbs;
  uint64_t InRedirects;
  uint64_t InEchos;
  uint64_t InEchoReps;
  uint64_t InTimestamps;
  uint64_t OutMsgs;
  uint64_t OutErrors;
  uint64_t OutRateLimited;
  uint64_t OutDestUnreachs;
  uint64_t OutTimeExcds;
  uint64_t OutEchos;
  uint64_t OutEchoReps;
  uint64_t OutTimestampReps;
};

struct tcp_mib {
  uint64_t ActiveOpens;
  uint64_t PassiveOpens;
  uint64_t AttemptFails;
  uint64_t EstabResets;
  uint64_t CurrEstab;
  uint64_t InSegs;
  uint64_t OutSegs;
  uint64_t RetransSegs;
  uint64_t InErrs;
  uint64_t OutRsts;
  uint64_t InCsumErrors;
  uint64_t FastRetrans;
  uint64_t Timeouts;
  uint64_t OfoQueue;
  uint64_t OfoDrop;
  uint64_t SackRecv;
  uint64_t DelayedACKs;
  uint64_t ListenDrops;
  uint64_t ListenOverflows;
  uint64_t ZeroWindowProbes;
  uint64_t KeepAliveProbes;
  uint64_t TimeWaitReused;
};

struct udp_mib {
  uint64_t InDatagrams;
  uint64_t NoPorts;
  uint64_t InErrors;
  uint64_t OutDatagrams;
  uint64_t RcvbufErrors;
  uint64_t SndbufErrors;
  uint64_t InCsumErrors;
};

extern struct ip_mib ip_statistics;
extern struct icmp_mib icmp_statistics;
extern struct tcp_mib tcp_statistics;
extern struct udp_mib udp_statistics;
