// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 *
 * MLME: как станция знакомится с точкой доступа.
 * Сначала аутентификация, потом ассоциация, на каждый шаг пять попыток по
 * 500 мс. Пароль тут ни при чём, его проверяет WPA уже после ассоциации.
 */
#include "frame.h"
#include <lib/string.h>

static void mlme_set_defaults(struct dot11_mlme *m) {
    m->state = DOT11_MLME_IDLE;
    m->capability = DOT11_CAP_STA_OPEN;
    m->listen_interval = 10;
    memcpy(m->rates, dot11_default_rates, DOT11_DEFAULT_RATE_COUNT);
    m->rate_count = (uint8_t)DOT11_DEFAULT_RATE_COUNT;
}

void dot11_mlme_init(struct dot11_mlme *m, const uint8_t self[DOT11_ADDR_LEN],
                     dot11_tx_fn tx, void *tx_ctx,
                     dot11_event_fn on_associated, dot11_event_fn on_failed,
                     void *event_ctx) {
    if (!m) return;
    memset(m, 0, sizeof(*m));
    if (self) memcpy(m->self, self, DOT11_ADDR_LEN);
    m->tx = tx;
    m->tx_ctx = tx_ctx;
    m->on_associated = on_associated;
    m->on_failed = on_failed;
    m->event_ctx = event_ctx;
    mlme_set_defaults(m);
}

bool dot11_mlme_set_rsn_ie(struct dot11_mlme *m, const uint8_t *ie, uint8_t len) {
    if (!m || len > DOT11_RSN_IE_MAX || (len && (!ie || len < 2 || ie[0] != DOT11_IE_RSN ||
                                                 ie[1] + 2 != len)))
        return false;
    if (len) memcpy(m->rsn_ie, ie, len);
    m->rsn_ie_len = len;
    return true;
}

static void *mlme_event_ctx(struct dot11_mlme *m) {
    return m->event_ctx ? m->event_ctx : m->tx_ctx;
}

static void mlme_fail(struct dot11_mlme *m, uint8_t reason, uint16_t status) {
    if (!m || m->state == DOT11_MLME_FAILED) return;
    m->state = DOT11_MLME_FAILED;
    m->fail_reason = reason;
    m->last_status = status;
    if (m->on_failed) m->on_failed(mlme_event_ctx(m));
}

static bool mlme_send_auth(struct dot11_mlme *m, uint64_t now_ms) {
    if (!m->tx) return false;
    uint16_t len = dot11_build_auth_req(m->self, m->ap, dot11_next_seq(m),
                                        m->tx_buf, sizeof(m->tx_buf));
    if (!len) return false;
    m->last_tx_ms = now_ms;
    m->state = DOT11_MLME_AUTH_SENT;
    m->last_tx_failed = !m->tx(m->tx_ctx, m->tx_buf, len);
    return !m->last_tx_failed;
}

static bool mlme_send_assoc(struct dot11_mlme *m, uint64_t now_ms) {
    if (!m->tx) return false;
    uint16_t len = dot11_build_assoc_req(m, m->tx_buf, sizeof(m->tx_buf));
    if (!len) return false;
    m->last_tx_ms = now_ms;
    m->state = DOT11_MLME_ASSOC_SENT;
    m->last_tx_failed = !m->tx(m->tx_ctx, m->tx_buf, len);
    return !m->last_tx_failed;
}

bool dot11_mlme_start_open(struct dot11_mlme *m, const char *ssid,
                           const uint8_t bssid[DOT11_ADDR_LEN],
                           uint8_t channel, uint64_t now_ms) {
    if (!m || !ssid || !bssid) return false;
    if (dot11_addr_is_zero(bssid) || (bssid[0] & 1)) {
        mlme_fail(m, DOT11_FAIL_NO_BSSID, 0);
        return false;
    }
    size_t slen = strlen(ssid);
    if (!slen || slen > DOT11_SSID_MAX || !m->tx) return false;
    memset(m->ssid, 0, sizeof(m->ssid));
    memcpy(m->ssid, ssid, slen);
    m->ssid_len = (uint8_t)slen;
    memcpy(m->ap, bssid, DOT11_ADDR_LEN);
    m->channel = channel;
    m->retries = 0;
    m->aid = 0;
    m->fail_reason = DOT11_FAIL_NONE;
    m->last_status = 0;
    m->ap_capability = 0;
    m->bss_profile_valid = false;
    m->capability = (uint16_t)(DOT11_CAP_STA_OPEN | (m->rsn_ie_len ? DOT11_CAP_PRIVACY : 0));
    memcpy(m->rates, dot11_default_rates, DOT11_DEFAULT_RATE_COUNT);
    m->rate_count = (uint8_t)DOT11_DEFAULT_RATE_COUNT;
    if (!mlme_send_auth(m, now_ms)) {
        mlme_fail(m, DOT11_FAIL_TX, 0);
        return false;
    }
    return true;
}

void dot11_mlme_stop(struct dot11_mlme *m) {
    if (!m) return;
    if (m->state == DOT11_MLME_ASSOCIATED && m->tx) {
        uint16_t len = dot11_build_disassoc(m, DOT11_REASON_LEAVING,
                                            m->tx_buf, sizeof(m->tx_buf));
        if (len) (void)m->tx(m->tx_ctx, m->tx_buf, len);
    }

    uint8_t keep_self[DOT11_ADDR_LEN];
    dot11_tx_fn tx = m->tx;
    void *tx_ctx = m->tx_ctx;
    dot11_event_fn oa = m->on_associated;
    dot11_event_fn of = m->on_failed;
    void *ectx = m->event_ctx;
    memcpy(keep_self, m->self, DOT11_ADDR_LEN);
    memset(m, 0, sizeof(*m));
    memcpy(m->self, keep_self, DOT11_ADDR_LEN);
    m->tx = tx;
    m->tx_ctx = tx_ctx;
    m->on_associated = oa;
    m->on_failed = of;
    m->event_ctx = ectx;
    mlme_set_defaults(m);
}

uint8_t dot11_mlme_state(const struct dot11_mlme *m) {
    return m ? m->state : DOT11_MLME_IDLE;
}

const char *dot11_mlme_state_name(uint8_t state) {
    switch (state) {
    case DOT11_MLME_IDLE: return "IDLE";
    case DOT11_MLME_AUTH_SENT: return "AUTH_SENT";
    case DOT11_MLME_AUTH_OK: return "AUTH_OK";
    case DOT11_MLME_ASSOC_SENT: return "ASSOC_SENT";
    case DOT11_MLME_ASSOCIATED: return "ASSOCIATED";
    case DOT11_MLME_FAILED: return "FAILED";
    default: return "UNKNOWN";
    }
}

const char *dot11_mlme_fail_name(uint8_t reason) {
    switch (reason) {
    case DOT11_FAIL_NONE: return "NONE";
    case DOT11_FAIL_TIMEOUT: return "TIMEOUT";
    case DOT11_FAIL_REJECTED: return "REJECTED";
    case DOT11_FAIL_DEAUTH: return "DEAUTH";
    case DOT11_FAIL_NO_BSSID: return "NO_BSSID";
    case DOT11_FAIL_TX: return "TX_FAIL";
    case DOT11_FAIL_INVALID_RESPONSE: return "BAD_RESP";
    case DOT11_FAIL_UNSUPPORTED_SECURITY: return "WPA_NEED_2B";
    case DOT11_FAIL_UNSUPPORTED_RATES: return "BAD_RATES";
    default: return "UNKNOWN";
    }
}

void dot11_mlme_poll(struct dot11_mlme *m, uint64_t now_ms) {
    if (!m || (m->state != DOT11_MLME_AUTH_SENT && m->state != DOT11_MLME_ASSOC_SENT))
        return;
    if ((now_ms - m->last_tx_ms) < DOT11_RETRY_TIMEOUT_MS) return;
    if (m->retries + 1 >= DOT11_RETRY_MAX) {
        mlme_fail(m, m->last_tx_failed ? DOT11_FAIL_TX : DOT11_FAIL_TIMEOUT, 0);
        return;
    }
    m->retries++;
    if (m->state == DOT11_MLME_AUTH_SENT)
        (void)mlme_send_auth(m, now_ms);
    else
        (void)mlme_send_assoc(m, now_ms);
}

static bool frame_from_ap(const struct dot11_mlme *m, const struct dot11_mgmt_hdr *h) {
    return dot11_addr_eq(h->bssid, m->ap) && dot11_addr_eq(h->sa, m->ap) &&
           dot11_addr_eq(h->da, m->self);
}

static bool ssid_matches(const struct dot11_mlme *m, const struct dot11_bss *bss) {
    if (!bss->ssid_len) return true;
    if (bss->ssid_len != m->ssid_len) return false;
    for (uint8_t i = 0; i < m->ssid_len; i++)
        if ((uint8_t)m->ssid[i] != (uint8_t)bss->ssid[i]) return false;
    return true;
}

static bool station_supports_rate(uint8_t rate) {
    for (uint8_t i = 0; i < DOT11_DEFAULT_RATE_COUNT; i++)
        if ((dot11_default_rates[i] & 0x7F) == (rate & 0x7F)) return true;
    return false;
}

static bool mlme_apply_bss(struct dot11_mlme *m, const struct dot11_bss *bss) {
    uint8_t compatible[DOT11_RATES_MAX];
    uint8_t compatible_count = 0;
    for (uint8_t i = 0; i < bss->rate_count; i++) {
        if (station_supports_rate(bss->rates[i])) {
            compatible[compatible_count++] = bss->rates[i];
        } else if (bss->rates[i] & 0x80) {
            return false;
        }
    }
    if (!compatible_count) return false;
    m->ap_capability = bss->capability;
    m->capability = (uint16_t)(DOT11_CAP_ESS |
        (bss->capability & (DOT11_CAP_SHORT_PREAMBLE | DOT11_CAP_SHORT_SLOT)) |
        (m->rsn_ie_len ? DOT11_CAP_PRIVACY : 0));
    if (bss->channel) m->channel = bss->channel;
    memcpy(m->rates, compatible, compatible_count);
    m->rate_count = compatible_count;
    m->bss_profile_valid = true;
    return true;
}

bool dot11_mlme_input(struct dot11_mlme *m, const uint8_t *frame, uint16_t len,
                      uint64_t now_ms) {
    if (!m || !frame || !len) return false;
    struct dot11_mgmt_hdr h;
    uint8_t stype = 0;
    if (!dot11_parse_mgmt_hdr(frame, len, &stype, &h)) return false;

    if (stype == DOT11_STYPE_BEACON || stype == DOT11_STYPE_PROBE_RESP) {
        struct dot11_bss bss;
        if (!dot11_parse_bss(frame, len, &bss) || !dot11_addr_eq(bss.bssid, m->ap) ||
            !ssid_matches(m, &bss))
            return false;
        if (((bss.capability & DOT11_CAP_PRIVACY) || bss.has_rsn) && !m->rsn_ie_len) {
            mlme_fail(m, DOT11_FAIL_UNSUPPORTED_SECURITY, 0);
            return true;
        }
        if ((m->state == DOT11_MLME_AUTH_SENT || m->state == DOT11_MLME_AUTH_OK ||
             m->state == DOT11_MLME_ASSOC_SENT) &&
            !mlme_apply_bss(m, &bss))
            mlme_fail(m, DOT11_FAIL_UNSUPPORTED_RATES, 0);
        return true;
    }
    if (!frame_from_ap(m, &h)) return false;

    if (stype == DOT11_STYPE_AUTH) {
        if (m->state != DOT11_MLME_AUTH_SENT) return true;
        uint16_t status = 0;
        if (!dot11_parse_auth_resp(frame, len, m->self, &status)) return true;
        if (status != DOT11_STATUS_SUCCESS) {
            mlme_fail(m, DOT11_FAIL_REJECTED, status);
            return true;
        }
        m->retries = 0;
        m->state = DOT11_MLME_AUTH_OK;
        if (!mlme_send_assoc(m, now_ms)) mlme_fail(m, DOT11_FAIL_TX, 0);
        return true;
    }
    if (stype == DOT11_STYPE_ASSOC_RESP) {
        if (m->state != DOT11_MLME_ASSOC_SENT) return true;
        uint16_t status = 0, aid = 0;
        if (!dot11_parse_assoc_resp(frame, len, m->self, &status, &aid)) return true;
        if (status != DOT11_STATUS_SUCCESS) {
            mlme_fail(m, DOT11_FAIL_REJECTED, status);
            return true;
        }
        if (!aid || aid > 2007) {
            mlme_fail(m, DOT11_FAIL_INVALID_RESPONSE, aid);
            return true;
        }
        m->aid = aid;
        m->retries = 0;
        m->last_tx_failed = false;
        m->state = DOT11_MLME_ASSOCIATED;
        if (m->on_associated) m->on_associated(mlme_event_ctx(m));
        return true;
    }
    if (stype == DOT11_STYPE_DEAUTH || stype == DOT11_STYPE_DISASSOC) {
        if (m->state == DOT11_MLME_IDLE || m->state == DOT11_MLME_FAILED) return true;
        if (len < DOT11_HDR_LEN + 2) return true;
        mlme_fail(m, DOT11_FAIL_DEAUTH, dot11_get_le16(frame + DOT11_HDR_LEN));
        return true;
    }
    return false;
}
