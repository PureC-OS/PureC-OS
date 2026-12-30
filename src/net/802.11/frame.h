// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 *
 * Внутренности слоя 802.11, драйверам сюда нельзя.
 */
#pragma once
#include <net/ieee80211.h>

#define DOT11_HDR_LEN ((uint16_t)sizeof(struct dot11_mgmt_hdr))
#define DOT11_DEFAULT_RATE_COUNT 12

struct dot11_mgmt_hdr {
    uint16_t frame_control;
    uint16_t duration;
    uint8_t da[DOT11_ADDR_LEN];
    uint8_t sa[DOT11_ADDR_LEN];
    uint8_t bssid[DOT11_ADDR_LEN];
    uint16_t seq_ctrl;
} __attribute__((packed));

/* Скорости 802.11b и g, старший бит значит "обязательная". */
extern const uint8_t dot11_default_rates[DOT11_DEFAULT_RATE_COUNT];

uint16_t dot11_get_le16(const uint8_t *p);
uint16_t dot11_next_seq(struct dot11_mlme *m);
bool dot11_parse_mgmt_hdr(const uint8_t *frame, uint16_t len,
                          uint8_t *stype_out, struct dot11_mgmt_hdr *hdr_out);
uint16_t dot11_build_auth_req(const uint8_t sa[DOT11_ADDR_LEN],
                              const uint8_t bssid[DOT11_ADDR_LEN],
                              uint16_t seq_num, uint8_t *out, uint16_t out_cap);
uint16_t dot11_build_assoc_req(struct dot11_mlme *m, uint8_t *out, uint16_t out_cap);
uint16_t dot11_build_disassoc(struct dot11_mlme *m, uint16_t reason,
                              uint8_t *out, uint16_t out_cap);
bool dot11_parse_auth_resp(const uint8_t *frame, uint16_t len,
                           const uint8_t self[DOT11_ADDR_LEN],
                           uint16_t *status_out);
bool dot11_parse_assoc_resp(const uint8_t *frame, uint16_t len,
                            const uint8_t self[DOT11_ADDR_LEN],
                            uint16_t *status_out, uint16_t *aid_out);
bool dot11_addr_is_zero(const uint8_t a[DOT11_ADDR_LEN]);
bool dot11_addr_eq(const uint8_t a[DOT11_ADDR_LEN], const uint8_t b[DOT11_ADDR_LEN]);
