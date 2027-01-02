// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 */
#pragma once
#include <net/buffer.h>
#include <net/protocol.h>
#include <net/sock.h>
#include <stdbool.h>
#include <stdint.h>

extern struct proto raw_prot;

void raw_init(void);
bool raw_local_deliver(struct net_buffer *buffer, uint8_t protocol);
void raw_icmp_error(const struct icmp_error_info *error);
