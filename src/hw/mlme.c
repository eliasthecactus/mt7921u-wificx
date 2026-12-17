/*
 * SPDX-License-Identifier: BSD-3-Clause
 * Portable 802.11 Station MLME state machine and Auth/Assoc/Deauth frame codecs.
 */

#include "mt7921u/mlme.h"

#include <string.h>

static uint16_t mlme_next_seq(mt7921u_sta_mlme_t *mlme)
{
    uint16_t seq = mlme->mgmt_seq;
    mlme->mgmt_seq = (uint16_t)((mlme->mgmt_seq + 1u) & 0x0fffu);
    return seq;
}

static void write_mgmt_hdr(
    uint8_t *out,
    uint8_t subtype,
    const uint8_t da[6],
    const uint8_t sa[6],
    const uint8_t bssid[6],
    uint16_t seq_num
)
{
    memset(out, 0, MT_IEEE80211_MGMT_HDR_LEN);
    uint16_t fc = (uint16_t)(((uint16_t)subtype << 4u) | (MT_IEEE80211_FTYPE_MGMT << 2u));
    mt_put_le16(out + 0u, fc);
    mt_put_le16(out + 2u, 0u);
    memcpy(out + 4u, da, 6u);
    memcpy(out + 10u, sa, 6u);
    memcpy(out + 16u, bssid, 6u);
    mt_put_le16(out + 22u, (uint16_t)((seq_num & 0x0fffu) << 4u));
}

mt_status_t mt7921u_build_auth_req_frame(
    const uint8_t local_mac[6],
    const uint8_t bssid[6],
    uint16_t seq_num,
    uint16_t auth_alg,
    uint16_t auth_seq,
    uint8_t *out_buf,
    size_t out_cap,
    size_t *out_len
)
{
    if (local_mac == NULL || bssid == NULL || out_buf == NULL || out_len == NULL) {
        return MT_ERR_INVALID_ARG;
    }

    size_t total = MT_IEEE80211_MGMT_HDR_LEN + 6u;
    if (out_cap < total) {
        return MT_ERR_BUFFER_TOO_SMALL;
    }

    write_mgmt_hdr(out_buf, MT_IEEE80211_STYPE_AUTH, bssid, local_mac, bssid, seq_num);
    uint8_t *body = out_buf + MT_IEEE80211_MGMT_HDR_LEN;
    mt_put_le16(body + 0u, auth_alg);
    mt_put_le16(body + 2u, auth_seq);
    mt_put_le16(body + 4u, MT_WLAN_STATUS_SUCCESS);

    *out_len = total;
    return MT_OK;
}

mt_status_t mt7921u_build_assoc_req_frame(
    const uint8_t local_mac[6],
    const uint8_t bssid[6],
    uint16_t seq_num,
    const uint8_t *ssid,
    uint8_t ssid_len,
    uint16_t capab_info,
    uint16_t listen_interval,
    const uint8_t *extra_ies,
    size_t extra_ies_len,
    uint8_t *out_buf,
    size_t out_cap,
    size_t *out_len
)
{
    static const uint8_t supp_rates[] = { 0x82, 0x84, 0x8b, 0x96, 0x0c, 0x12, 0x18, 0x24 };
    static const uint8_t ext_rates[]  = { 0x30, 0x48, 0x60, 0x6c };

    if (local_mac == NULL || bssid == NULL || out_buf == NULL || out_len == NULL) {
        return MT_ERR_INVALID_ARG;
    }
    if (ssid_len > MT_IEEE80211_MAX_SSID_LEN || (ssid_len > 0u && ssid == NULL)) {
        return MT_ERR_INVALID_ARG;
    }
    if (extra_ies_len > 0u && extra_ies == NULL) {
        return MT_ERR_INVALID_ARG;
    }

    size_t needed = MT_IEEE80211_MGMT_HDR_LEN + 4u +
                    (2u + (size_t)ssid_len) +
                    (2u + sizeof(supp_rates)) +
                    (2u + sizeof(ext_rates)) +
                    extra_ies_len;
    if (out_cap < needed) {
        return MT_ERR_BUFFER_TOO_SMALL;
    }

    write_mgmt_hdr(out_buf, MT_IEEE80211_STYPE_ASSOC_REQ, bssid, local_mac, bssid, seq_num);
    size_t pos = MT_IEEE80211_MGMT_HDR_LEN;

    mt_put_le16(out_buf + pos + 0u, capab_info);
    mt_put_le16(out_buf + pos + 2u, listen_interval);
    pos += 4u;

    out_buf[pos++] = MT_WLAN_EID_SSID;
    out_buf[pos++] = ssid_len;
    if (ssid_len > 0u) {
        memcpy(out_buf + pos, ssid, ssid_len);
        pos += ssid_len;
    }

    out_buf[pos++] = MT_WLAN_EID_SUPP_RATES;
    out_buf[pos++] = (uint8_t)sizeof(supp_rates);
    memcpy(out_buf + pos, supp_rates, sizeof(supp_rates));
    pos += sizeof(supp_rates);

    out_buf[pos++] = MT_WLAN_EID_EXT_SUPP_RATES;
    out_buf[pos++] = (uint8_t)sizeof(ext_rates);
    memcpy(out_buf + pos, ext_rates, sizeof(ext_rates));
    pos += sizeof(ext_rates);

    if (extra_ies_len > 0u) {
        memcpy(out_buf + pos, extra_ies, extra_ies_len);
        pos += extra_ies_len;
    }

    *out_len = pos;
    return MT_OK;
}

mt_status_t mt7921u_build_deauth_frame(
    const uint8_t local_mac[6],
    const uint8_t bssid[6],
    uint16_t seq_num,
    uint16_t reason_code,
    uint8_t *out_buf,
    size_t out_cap,
    size_t *out_len
)
{
    if (local_mac == NULL || bssid == NULL || out_buf == NULL || out_len == NULL) {
        return MT_ERR_INVALID_ARG;
    }
    size_t total = MT_IEEE80211_MGMT_HDR_LEN + 2u;
    if (out_cap < total) {
        return MT_ERR_BUFFER_TOO_SMALL;
    }

    write_mgmt_hdr(out_buf, MT_IEEE80211_STYPE_DEAUTH, bssid, local_mac, bssid, seq_num);
    mt_put_le16(out_buf + MT_IEEE80211_MGMT_HDR_LEN, reason_code);
    *out_len = total;
    return MT_OK;
}

void mt7921u_mlme_init(mt7921u_sta_mlme_t *mlme, const uint8_t local_mac[6])
{
    if (mlme == NULL) {
        return;
    }
    memset(mlme, 0, sizeof(*mlme));
    mlme->state = MT_MLME_IDLE;
    if (local_mac != NULL) {
        memcpy(mlme->local_mac, local_mac, 6u);
    }
}

mt_status_t mt7921u_mlme_start_connect(
    mt7921u_sta_mlme_t *mlme,
    const mt7921u_connect_params_t *params,
    uint8_t *out_auth_frame,
    size_t out_cap,
    size_t *out_len
)
{
    if (mlme == NULL || params == NULL || out_auth_frame == NULL || out_len == NULL) {
        return MT_ERR_INVALID_ARG;
    }

    memcpy(mlme->bssid, params->bssid, 6u);
    mlme->ssid_len = params->ssid_len;
    if (params->ssid_len > 0u) {
        memcpy(mlme->ssid, params->ssid, params->ssid_len);
    }
    mlme->band = params->band;
    mlme->channel_num = params->channel_num;
    mlme->beacon_interval_tu = (params->beacon_interval_tu > 0u) ? params->beacon_interval_tu : 100u;
    mlme->auth_alg = params->auth_alg;
    mlme->wdi_auth_algo = params->wdi_auth_algo;
    mlme->wdi_unicast_cipher = params->wdi_unicast_cipher;
    mlme->wdi_multicast_cipher = params->wdi_multicast_cipher;
    mlme->qos_enabled = params->qos_enabled;
    mlme->aid = 0u;
    mlme->port_authorized = false;
    mlme->has_gtk = false;

    mlme->extra_ies_len = (params->extra_ies_len <= MT_MLME_MAX_EXTRA_IES)
        ? params->extra_ies_len
        : MT_MLME_MAX_EXTRA_IES;
    if (mlme->extra_ies_len > 0u) {
        memcpy(mlme->extra_ies, params->extra_ies, mlme->extra_ies_len);
    }

    mt_status_t st = mt7921u_build_auth_req_frame(
        mlme->local_mac,
        mlme->bssid,
        mlme_next_seq(mlme),
        mlme->auth_alg,
        1u,
        out_auth_frame,
        out_cap,
        out_len
    );
    if (st == MT_OK) {
        mlme->state = MT_MLME_AUTH_SENT;
    }
    return st;
}

mt_status_t mt7921u_mlme_handle_rx_mgmt(
    mt7921u_sta_mlme_t *mlme,
    const uint8_t *frame,
    size_t frame_len,
    mt7921u_mlme_event_out_t *out_evt
)
{
    if (mlme == NULL || frame == NULL || out_evt == NULL) {
        return MT_ERR_INVALID_ARG;
    }
    memset(out_evt, 0, sizeof(*out_evt));
    out_evt->action = MT_MLME_ACT_NONE;

    if (frame_len < MT_IEEE80211_MGMT_HDR_LEN) {
        return MT_ERR_BAD_FORMAT;
    }

    uint16_t fc = mt_get_le16(frame);
    uint8_t ftype = (uint8_t)((fc >> 2u) & 0x03u);
    uint8_t stype = (uint8_t)((fc >> 4u) & 0x0fu);
    if (ftype != MT_IEEE80211_FTYPE_MGMT) {
        return MT_OK;
    }

    /* Ignore frames from unrelated BSSIDs when active */
    if (mlme->state == MT_MLME_IDLE || memcmp(frame + 16u, mlme->bssid, 6u) != 0) {
        return MT_OK;
    }

    const uint8_t *body = frame + MT_IEEE80211_MGMT_HDR_LEN;
    size_t body_len = frame_len - MT_IEEE80211_MGMT_HDR_LEN;

    if (stype == MT_IEEE80211_STYPE_AUTH && mlme->state == MT_MLME_AUTH_SENT) {
        if (body_len < 6u) {
            return MT_ERR_BAD_FORMAT;
        }
        uint16_t status_code = mt_get_le16(body + 4u);
        if (status_code != MT_WLAN_STATUS_SUCCESS) {
            mlme->state = MT_MLME_IDLE;
            out_evt->action = MT_MLME_ACT_ASSOC_FAILED;
            out_evt->status_or_reason = status_code;
            return MT_OK;
        }

        uint16_t capab = 0x0401u; /* ESS + short slot */
        if (mlme->wdi_unicast_cipher != 0u) {
            capab |= (uint16_t)MT_BIT(4); /* Privacy */
        }

        mt_status_t st = mt7921u_build_assoc_req_frame(
            mlme->local_mac,
            mlme->bssid,
            mlme_next_seq(mlme),
            mlme->ssid,
            mlme->ssid_len,
            capab,
            10u,
            mlme->extra_ies,
            mlme->extra_ies_len,
            out_evt->tx_frame,
            sizeof(out_evt->tx_frame),
            &out_evt->tx_frame_len
        );
        if (st != MT_OK) {
            return st;
        }

        size_t req_body_len = out_evt->tx_frame_len - MT_IEEE80211_MGMT_HDR_LEN;
        if (req_body_len > sizeof(mlme->last_assoc_req_body)) {
            req_body_len = sizeof(mlme->last_assoc_req_body);
        }
        memcpy(mlme->last_assoc_req_body, out_evt->tx_frame + MT_IEEE80211_MGMT_HDR_LEN, req_body_len);
        mlme->last_assoc_req_body_len = (uint16_t)req_body_len;

        mlme->state = MT_MLME_ASSOC_SENT;
        out_evt->action = MT_MLME_ACT_SEND_ASSOC_REQ;
        return MT_OK;
    }

    if ((stype == MT_IEEE80211_STYPE_ASSOC_RESP || stype == MT_IEEE80211_STYPE_REASSOC_RESP) &&
        mlme->state == MT_MLME_ASSOC_SENT) {
        if (body_len < 6u) {
            return MT_ERR_BAD_FORMAT;
        }
        uint16_t status_code = mt_get_le16(body + 2u);
        uint16_t aid = (uint16_t)(mt_get_le16(body + 4u) & 0x3fffu);

        size_t copy_len = (body_len <= sizeof(out_evt->assoc_resp_body))
            ? body_len
            : sizeof(out_evt->assoc_resp_body);
        memcpy(out_evt->assoc_resp_body, body, copy_len);
        out_evt->assoc_resp_body_len = copy_len;
        out_evt->status_or_reason = status_code;
        out_evt->aid = aid;

        if (status_code == MT_WLAN_STATUS_SUCCESS) {
            mlme->aid = aid;
            mlme->state = MT_MLME_ASSOCIATED;
            out_evt->action = MT_MLME_ACT_ASSOC_SUCCEEDED;
        } else {
            mlme->state = MT_MLME_IDLE;
            out_evt->action = MT_MLME_ACT_ASSOC_FAILED;
        }
        return MT_OK;
    }

    if ((stype == MT_IEEE80211_STYPE_DEAUTH || stype == MT_IEEE80211_STYPE_DISASSOC) &&
        (mlme->state == MT_MLME_ASSOCIATED || mlme->state == MT_MLME_ASSOC_SENT || mlme->state == MT_MLME_AUTH_SENT)) {
        uint16_t reason = (body_len >= 2u) ? mt_get_le16(body) : MT_WLAN_REASON_DEAUTH_LEAVING;
        mlme->state = MT_MLME_IDLE;
        mlme->aid = 0u;
        mlme->port_authorized = false;
        out_evt->action = MT_MLME_ACT_PEER_DISCONNECTED;
        out_evt->status_or_reason = reason;
        return MT_OK;
    }

    return MT_OK;
}

mt_status_t mt7921u_mlme_disconnect(
    mt7921u_sta_mlme_t *mlme,
    uint16_t reason_code,
    uint8_t *out_deauth_frame,
    size_t out_cap,
    size_t *out_len
)
{
    if (mlme == NULL || out_deauth_frame == NULL || out_len == NULL) {
        return MT_ERR_INVALID_ARG;
    }

    mt_status_t st = mt7921u_build_deauth_frame(
        mlme->local_mac,
        mlme->bssid,
        mlme_next_seq(mlme),
        reason_code,
        out_deauth_frame,
        out_cap,
        out_len
    );

    mlme->state = MT_MLME_IDLE;
    mlme->aid = 0u;
    mlme->port_authorized = false;
    mlme->has_gtk = false;
    return st;
}
