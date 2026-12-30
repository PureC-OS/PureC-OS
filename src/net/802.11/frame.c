// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 *
 * Служебные кадры 802.11: собрать и разобрать.
 * Про состояние подключения этот файл не знает нихуя, только про байты.
 */
#include "frame.h"
#include <lib/string.h>

const uint8_t dot11_default_rates[DOT11_DEFAULT_RATE_COUNT] = {
    0x82, 0x84, 0x8B, 0x96, 0x0C, 0x12, 0x18, 0x24,
    0x30, 0x48, 0x60, 0x6C,
};

bool dot11_addr_is_zero(const uint8_t a[DOT11_ADDR_LEN]) {
    if (!a) return true;
    for (int i = 0; i < DOT11_ADDR_LEN; i++)
        if (a[i]) return false;
    return true;
}

bool dot11_addr_eq(const uint8_t a[DOT11_ADDR_LEN], const uint8_t b[DOT11_ADDR_LEN]) {
    if (!a || !b) return false;
    for (int i = 0; i < DOT11_ADDR_LEN; i++)
        if (a[i] != b[i]) return false;
    return true;
}

static void put_le16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

uint16_t dot11_get_le16(const uint8_t *p) {
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

uint16_t dot11_next_seq(struct dot11_mlme *m) {
    uint16_t s = m->seq;
    m->seq = (uint16_t)((m->seq + 1) & 0x0FFF);
    return (uint16_t)(s << 4);
}

static uint16_t build_hdr(uint8_t *out, uint16_t out_cap, uint8_t stype,
                          const uint8_t da[DOT11_ADDR_LEN],
                          const uint8_t sa[DOT11_ADDR_LEN],
                          const uint8_t bssid[DOT11_ADDR_LEN],
                          uint16_t seq_ctrl) {
    if (!out || !da || !sa || !bssid || out_cap < DOT11_HDR_LEN) return 0;
    put_le16(out + 0, DOT11_FC_MAKE(DOT11_FTYPE_MGMT, stype));
    put_le16(out + 2, 0);
    memcpy(out + 4, da, DOT11_ADDR_LEN);
    memcpy(out + 10, sa, DOT11_ADDR_LEN);
    memcpy(out + 16, bssid, DOT11_ADDR_LEN);
    put_le16(out + 22, seq_ctrl);
    return DOT11_HDR_LEN;
}

bool dot11_parse_mgmt_hdr(const uint8_t *frame, uint16_t len,
                           uint8_t *stype_out, struct dot11_mgmt_hdr *hdr_out) {
    if (!frame || len < DOT11_HDR_LEN) return false;
    uint16_t fc = dot11_get_le16(frame);
    if ((fc & DOT11_FC_VERSION_MASK) != 0 ||
        DOT11_FC_TYPE(fc) != DOT11_FTYPE_MGMT)
        return false;
    if (stype_out) *stype_out = DOT11_FC_STYPE(fc);
    if (hdr_out) {
        hdr_out->frame_control = fc;
        hdr_out->duration = dot11_get_le16(frame + 2);
        memcpy(hdr_out->da, frame + 4, DOT11_ADDR_LEN);
        memcpy(hdr_out->sa, frame + 10, DOT11_ADDR_LEN);
        memcpy(hdr_out->bssid, frame + 16, DOT11_ADDR_LEN);
        hdr_out->seq_ctrl = dot11_get_le16(frame + 22);
    }
    return true;
}

uint16_t dot11_build_auth_req(const uint8_t sa[DOT11_ADDR_LEN],
                              const uint8_t bssid[DOT11_ADDR_LEN],
                              uint16_t seq_num, uint8_t *out, uint16_t out_cap) {
    if (!sa || !bssid || !out || out_cap < DOT11_HDR_LEN + 6) return 0;
    uint16_t off = build_hdr(out, out_cap, DOT11_STYPE_AUTH, bssid, sa, bssid, seq_num);
    if (!off) return 0;
    put_le16(out + off, DOT11_AUTH_ALG_OPEN);
    put_le16(out + off + 2, DOT11_AUTH_SEQ_REQ);
    put_le16(out + off + 4, DOT11_STATUS_SUCCESS);
    return (uint16_t)(off + 6);
}

uint16_t dot11_build_assoc_req(struct dot11_mlme *m, uint8_t *out, uint16_t out_cap) {
    if (!m || !out || !m->ssid_len || m->ssid_len > DOT11_SSID_MAX ||
        m->rate_count > DOT11_RATES_MAX)
        return 0;

    const uint8_t *rates = m->rate_count ? m->rates : dot11_default_rates;
    uint8_t rate_count = m->rate_count ? m->rate_count : (uint8_t)sizeof(dot11_default_rates);
    uint8_t first_rates = rate_count > 8 ? 8 : rate_count;
    uint8_t ext_rates = (uint8_t)(rate_count - first_rates);
    uint16_t need = (uint16_t)(DOT11_HDR_LEN + 4 + 2 + m->ssid_len + 2 + first_rates);
    if (ext_rates) need = (uint16_t)(need + 2 + ext_rates);
    need = (uint16_t)(need + m->rsn_ie_len);
    if (out_cap < need) return 0;

    uint16_t off = build_hdr(out, out_cap, DOT11_STYPE_ASSOC_REQ,
                             m->ap, m->self, m->ap, dot11_next_seq(m));
    if (!off) return 0;
    put_le16(out + off, m->capability ? m->capability : DOT11_CAP_STA_OPEN);
    put_le16(out + off + 2, m->listen_interval ? m->listen_interval : 10);
    off += 4;
    out[off++] = DOT11_IE_SSID;
    out[off++] = m->ssid_len;
    memcpy(out + off, m->ssid, m->ssid_len);
    off = (uint16_t)(off + m->ssid_len);
    out[off++] = DOT11_IE_RATES;
    out[off++] = first_rates;
    memcpy(out + off, rates, first_rates);
    off = (uint16_t)(off + first_rates);
    if (ext_rates) {
        out[off++] = DOT11_IE_EXT_RATES;
        out[off++] = ext_rates;
        memcpy(out + off, rates + first_rates, ext_rates);
        off = (uint16_t)(off + ext_rates);
    }
    if (m->rsn_ie_len) {
        memcpy(out + off, m->rsn_ie, m->rsn_ie_len);
        off = (uint16_t)(off + m->rsn_ie_len);
    }
    return off;
}

uint16_t dot11_build_disassoc(struct dot11_mlme *m, uint16_t reason,
                               uint8_t *out, uint16_t out_cap) {
    if (!m || !out || out_cap < DOT11_HDR_LEN + 2 || dot11_addr_is_zero(m->ap)) return 0;
    uint16_t off = build_hdr(out, out_cap, DOT11_STYPE_DISASSOC,
                             m->ap, m->self, m->ap, dot11_next_seq(m));
    if (!off) return 0;
    put_le16(out + off, reason);
    return (uint16_t)(off + 2);
}

/* Проба "есть кто живой?": имя сети пустое, поэтому отвечают все. */
uint16_t dot11_build_probe_req(const uint8_t sa[DOT11_ADDR_LEN], uint8_t *out,
                               uint16_t out_cap) {
    static const uint8_t everyone[DOT11_ADDR_LEN] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
    static const uint8_t rates[] = {0x82, 0x84, 0x8B, 0x96}; /* 1, 2, 5.5 и 11 Мбит/с */
    if (!sa || !out || out_cap < DOT11_HDR_LEN + 4 + sizeof(rates)) return 0;
    uint16_t off = build_hdr(out, out_cap, DOT11_STYPE_PROBE_REQ, everyone, sa, everyone, 0);
    out[off++] = DOT11_IE_SSID;
    out[off++] = 0;
    out[off++] = DOT11_IE_RATES;
    out[off++] = sizeof(rates);
    memcpy(out + off, rates, sizeof(rates));
    return (uint16_t)(off + sizeof(rates));
}

bool dot11_parse_auth_resp(const uint8_t *frame, uint16_t len,
                           const uint8_t self[DOT11_ADDR_LEN],
                           uint16_t *status_out) {
    struct dot11_mgmt_hdr h;
    uint8_t stype = 0;
    if (!dot11_parse_mgmt_hdr(frame, len, &stype, &h) || stype != DOT11_STYPE_AUTH ||
        (self && !dot11_addr_eq(h.da, self)) || len < DOT11_HDR_LEN + 6)
        return false;
    const uint8_t *b = frame + DOT11_HDR_LEN;
    if (dot11_get_le16(b) != DOT11_AUTH_ALG_OPEN || dot11_get_le16(b + 2) != DOT11_AUTH_SEQ_RESP)
        return false;
    if (status_out) *status_out = dot11_get_le16(b + 4);
    return true;
}

bool dot11_parse_assoc_resp(const uint8_t *frame, uint16_t len,
                            const uint8_t self[DOT11_ADDR_LEN],
                            uint16_t *status_out, uint16_t *aid_out) {
    struct dot11_mgmt_hdr h;
    uint8_t stype = 0;
    if (!dot11_parse_mgmt_hdr(frame, len, &stype, &h) || stype != DOT11_STYPE_ASSOC_RESP ||
        (self && !dot11_addr_eq(h.da, self)) || len < DOT11_HDR_LEN + 6)
        return false;
    const uint8_t *b = frame + DOT11_HDR_LEN;
    if (status_out) *status_out = dot11_get_le16(b + 2);
    if (aid_out) *aid_out = (uint16_t)(dot11_get_le16(b + 4) & 0x3FFF);
    return true;
}

static bool bss_add_rate(struct dot11_bss *bss, uint8_t rate) {
    uint8_t value = (uint8_t)(rate & 0x7F);
    if (!value) return false;
    for (uint8_t i = 0; i < bss->rate_count; i++) {
        if ((bss->rates[i] & 0x7F) == value) {
            bss->rates[i] |= (uint8_t)(rate & 0x80);
            return true;
        }
    }
    if (bss->rate_count >= DOT11_RATES_MAX) return false;
    bss->rates[bss->rate_count++] = rate;
    return true;
}

bool dot11_parse_bss(const uint8_t *frame, uint16_t len, struct dot11_bss *bss_out) {
    struct dot11_mgmt_hdr h;
    uint8_t stype = 0;
    if (!bss_out || !dot11_parse_mgmt_hdr(frame, len, &stype, &h) ||
        (stype != DOT11_STYPE_BEACON && stype != DOT11_STYPE_PROBE_RESP) ||
        len < DOT11_HDR_LEN + 12 || dot11_addr_is_zero(h.bssid) ||
        (h.bssid[0] & 1) || !dot11_addr_eq(h.sa, h.bssid))
        return false;

    struct dot11_bss bss;
    memset(&bss, 0, sizeof(bss));
    memcpy(bss.bssid, h.bssid, DOT11_ADDR_LEN);
    bss.beacon_interval = dot11_get_le16(frame + DOT11_HDR_LEN + 8);
    bss.capability = dot11_get_le16(frame + DOT11_HDR_LEN + 10);
    if (!(bss.capability & DOT11_CAP_ESS) || (bss.capability & DOT11_CAP_IBSS)) return false;

    bool have_ssid = false;
    bool have_supported_rates = false;
    bool have_extended_rates = false;
    uint16_t off = DOT11_HDR_LEN + 12;
    while (off < len) {
        if ((uint16_t)(len - off) < 2) return false;
        uint8_t id = frame[off];
        uint8_t elen = frame[off + 1];
        off += 2;
        if ((uint16_t)(len - off) < elen) return false;

        if (id == DOT11_IE_SSID) {
            if (have_ssid || elen > DOT11_SSID_MAX) return false;
            if (elen) memcpy(bss.ssid, frame + off, elen);
            bss.ssid[elen] = '\0';
            bss.ssid_len = elen;
            have_ssid = true;
        } else if (id == DOT11_IE_RATES || id == DOT11_IE_EXT_RATES) {
            if (!elen) return false;
            if (id == DOT11_IE_RATES) {
                if (have_supported_rates || elen > 8) return false;
                have_supported_rates = true;
            } else {
                if (have_extended_rates) return false;
                have_extended_rates = true;
            }
            for (uint8_t i = 0; i < elen; i++)
                if (!bss_add_rate(&bss, frame[off + i])) return false;
        } else if (id == DOT11_IE_DS_PARAM) {
            if (elen != 1) return false;
            bss.channel = frame[off];
        } else if (id == DOT11_IE_RSN) {
            bss.has_rsn = true;
        }
        off = (uint16_t)(off + elen);
    }
    if (!have_ssid || !have_supported_rates) return false;
    *bss_out = bss;
    return true;
}
