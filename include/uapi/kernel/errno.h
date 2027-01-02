// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 *
 * Коды ошибок. Ядро возвращает их с минусом: -KERR_NOENT и т.д.
 * Числа как в Linux, чтобы портам не ебать мозги.
 */
#pragma once

#define KERR_PERM 1
#define KERR_NOENT 2
#define KERR_NODEV 19
#define KERR_SRCH 3
#define KERR_INTR 4
#define KERR_IO 5
#define KERR_2BIG 7
#define KERR_NOEXEC 8
#define KERR_BADF 9
#define KERR_CHILD 10
#define KERR_AGAIN 11
#define KERR_NOMEM 12
#define KERR_ACCES 13
#define KERR_FAULT 14
#define KERR_BUSY 16
#define KERR_EXIST 17
#define KERR_NOTDIR 20
#define KERR_INVAL 22
#define KERR_NFILE 23
#define KERR_NOTTY 25
#define KERR_MFILE 24
#define KERR_SPIPE 29
#define KERR_PIPE 32
#define KERR_NAMETOOLONG 36
#define KERR_LOOP 40
#define KERR_NOTSOCK 88
#define KERR_DESTADDRREQ 89
#define KERR_MSGSIZE 90
#define KERR_PROTOTYPE 91
#define KERR_NOPROTOOPT 92
#define KERR_PROTONOSUPPORT 93
#define KERR_OPNOTSUPP 95
#define KERR_AFNOSUPPORT 97
#define KERR_ADDRINUSE 98
#define KERR_ADDRNOTAVAIL 99
#define KERR_NETUNREACH 101
#define KERR_CONNABORTED 103
#define KERR_CONNRESET 104
#define KERR_NOBUFS 105
#define KERR_ISCONN 106
#define KERR_NOTCONN 107
#define KERR_TIMEDOUT 110
#define KERR_CONNREFUSED 111
#define KERR_HOSTUNREACH 113
#define KERR_PROTO 71
#define KERR_NETDOWN 100
#define KERR_ALREADY 114
#define KERR_INPROGRESS 115
#define KERR_NOSYS 38
#define KERR_CONSOLE 1000
