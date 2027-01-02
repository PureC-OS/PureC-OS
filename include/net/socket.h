// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 */
#pragma once
#include <net/sock.h>
#include <stdbool.h>
#include <stdint.h>

struct wait_set;

void sock_init(void);
void sock_register(const struct net_proto_family *family);

struct socket *sock_create_kern(int32_t family, int32_t type, int32_t protocol,
                                int32_t *error);
void sock_release_kern(struct socket *sock);

int32_t sock_create(int32_t family, int32_t type, int32_t protocol);
void sock_release(int32_t id);
struct socket *sockfd_lookup(int32_t id);
void sockfd_put(struct socket *sock);
int32_t sock_family(int32_t id);
int32_t sock_type(int32_t id);

int32_t sock_bind(int32_t id, const void *address, uint32_t length);
int32_t sock_connect(int32_t id, const void *address, uint32_t length,
                     bool nonblock);
int32_t sock_listen(int32_t id, int32_t backlog);
int32_t sock_accept(int32_t id, bool nonblock, int32_t *fresh, void *address,
                    uint32_t *length);
int32_t sock_getname(int32_t id, void *address, uint32_t *length, bool peer);
int32_t sock_shutdown(int32_t id, int32_t how);
int32_t sock_setopt(int32_t id, int32_t level, int32_t name, const void *value,
                    uint32_t length);
int32_t sock_getopt(int32_t id, int32_t level, int32_t name, void *value,
                    uint32_t *length);
int64_t sock_sendmsg(int32_t id, struct net_msghdr *msg, uint32_t flags,
                     bool nonblock);
int64_t sock_recvmsg(int32_t id, struct net_msghdr *msg, uint32_t flags,
                     bool nonblock);
int32_t sock_ioctl(int32_t id, uint32_t command, uint64_t argument);

int32_t sock_read(int32_t id, void *buffer, uint32_t count, bool nonblock,
                  uint32_t flags);
int32_t sock_write(int32_t id, const void *buffer, uint32_t count,
                   bool nonblock, uint32_t flags);
int32_t sock_poll(int32_t id);
int32_t sock_pending(int32_t id);
void sock_poll_register(int32_t id, struct wait_set *set);
uint64_t sock_poll_generation(int32_t id);

int64_t kernel_sendmsg(struct socket *sock, const void *data, uint64_t length,
                       const void *address, uint32_t address_length,
                       uint32_t flags);
int64_t kernel_recvmsg(struct socket *sock, void *data, uint64_t length,
                       void *address, uint32_t *address_length, uint32_t flags);
