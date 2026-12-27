/*
 * SPDX-License-Identifier: BSD-3-Clause
 * Station MLME: open/SAE authentication, association, block ack, SA Query.
 */

#include "mt7921u/mlme.h"
#include "mt7921u/mcu.h"

#include <string.h>

#define WLAN_EID_EXT_REJECTED_GROUPS     92u
#define WLAN_EID_EXT_ANTI_CLOGGING_TOKEN 93u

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
    mt_put_le16(out, (uint16_t)(((uint32_t)subtype << 4u) | (MT_IEEE80211_FTYPE_MGMT << 2u)));
    memcpy(out + 4u, da, 6u);
    memcpy(out + 10u, sa, 6u);
    memcpy(out + 16u, bssid, 6u);
    mt_put_le16(out + 22u, (uint16_t)((seq_num & 0x0fffu) << 4u));
}

mt_status_t mt7921u_build_auth_frame(
    const uint8_t local_mac[6],
    const uint8_t bssid[6],
    uint16_t seq_num,
    uint16_t auth_alg,
    uint16_t auth_seq,
    uint16_t status_code,
    const uint8_t *payload,
    size_t payload_len,
    uint8_t *out_buf,
    size_t out_cap,
    size_t *out_len
)
{
    if (local_mac == NULL || bssid == NULL || out_buf == NULL || out_len == NULL ||
        (payload_len > 0u && payload == NULL)) {
        return MT_ERR_INVALID_ARG;
    }
    size_t total = MT_IEEE80211_MGMT_HDR_LEN + 6u + payload_len;
    if (out_cap < total) {
        return MT_ERR_BUFFER_TOO_SMALL;
    }

    write_mgmt_hdr(out_buf, MT_IEEE80211_STYPE_AUTH, bssid, local_mac, bssid, seq_num);
    uint8_t *body = out_buf + MT_IEEE80211_MGMT_HDR_LEN;
    mt_put_le16(body + 0u, auth_alg);
    mt_put_le16(body + 2u, auth_seq);
    mt_put_le16(body + 4u, status_code);
    if (payload_len > 0u) {
        memcpy(body + 6u, payload, payload_len);
    }
    *out_len = total;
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

/* ------------------------------------------------------------------ */
/* Lifecycle and candidate selection                                   */
/* ------------------------------------------------------------------ */

static void mlme_reset_bss(mt7921u_sta_mlme_t *mlme)
{
    mlme->state = MT_MLME_IDLE;
    mlme->aid = 0u;
    mlme->deadline_ms = 0u;
    mlme->tries = 0u;
    mlme->last_frame_len = 0u;
    mlme->sae_h2e = false;
    mlme->pairwise_key_installed = false;
    mlme->group_key_installed = false;
    mlme->gtk_len = 0u;
    memset(mlme->gtk_key, 0, sizeof(mlme->gtk_key));
    mlme->sa_query_active = false;
    mlme->rx_ba_mask = 0u;
    mlme->tx_ba_mask = 0u;
    mlme->addba_pending = false;
}

void mt7921u_mlme_init(mt7921u_sta_mlme_t *mlme, const uint8_t local_mac[6], const mt7921u_nic_capab_t *nic,
                       const mt7921u_radio_profile_t *radio)
{
    if (mlme == NULL) {
        return;
    }
    memset(mlme, 0, sizeof(*mlme));
    if (local_mac != NULL) {
        memcpy(mlme->local_mac, local_mac, 6u);
    }
    if (nic != NULL) {
        mlme->nic = *nic;
    }
    mlme->radio = radio;
}

static void fill_candidate(mt7921u_connect_candidate_t *cand, const mt7921u_parsed_bss_t *bss)
{
    if (cand->channel_num == 0u) {
        cand->band = bss->band;
        cand->channel_num = bss->channel_num;
    }
    if (!cand->ap.valid) {
        (void)mt7921u_parse_ap_caps(bss->raw_body, bss->raw_body_len, &cand->ap);
        cand->rssi_dbm = bss->rssi_dbm;
    }
}

void mt7921u_connect_fill_from_cache(mt7921u_connect_params_t *params, const mt7921u_bss_cache_t *cache)
{
    if (params == NULL || cache == NULL) {
        return;
    }
    for (uint32_t i = 0u; i < params->num_candidates; i++) {
        const mt7921u_parsed_bss_t *bss = mt7921u_bss_cache_find_bssid(cache, params->candidates[i].bssid);
        if (bss != NULL) {
            fill_candidate(&params->candidates[i], bss);
        }
    }
    if (params->num_candidates > 0u || params->ssid_len == 0u) {
        return;
    }

    /* Strongest first: insertion sort into the short candidate list. */
    for (uint32_t i = 0u; i < cache->count; i++) {
        const mt7921u_parsed_bss_t *bss = &cache->entries[i];
        if (bss->ssid_len != params->ssid_len || memcmp(bss->ssid, params->ssid, bss->ssid_len) != 0) {
            continue;
        }
        uint32_t pos = params->num_candidates;
        while (pos > 0u && params->candidates[pos - 1u].rssi_dbm < bss->rssi_dbm) {
            pos--;
        }
        if (pos >= MT_CONNECT_MAX_CANDIDATES) {
            continue;
        }
        uint32_t last = params->num_candidates;
        if (last == MT_CONNECT_MAX_CANDIDATES) {
            last--;
        } else {
            params->num_candidates++;
        }
        for (uint32_t j = last; j > pos; j--) {
            params->candidates[j] = params->candidates[j - 1u];
        }
        mt7921u_connect_candidate_t *cand = &params->candidates[pos];
        memset(cand, 0, sizeof(*cand));
        memcpy(cand->bssid, bss->bssid, 6u);
        fill_candidate(cand, bss);
    }
}

static bool list_has(const uint32_t *list, uint32_t n, uint32_t value)
{
    for (uint32_t i = 0u; i < n; i++) {
        if (list[i] == value) {
            return true;
        }
    }
    return false;
}

/* DOT11_CIPHER_ALGORITHM values equal the RSN suite types for every cipher we support. */
static bool data_cipher_supported(uint32_t c)
{
    return c == MT_RSN_CIPHER_CCMP_128 || c == MT_RSN_CIPHER_GCMP_128 ||
           c == MT_RSN_CIPHER_GCMP_256 || c == MT_RSN_CIPHER_CCMP_256;
}

static uint8_t first_akm(uint32_t mask, uint8_t preferred, uint8_t fallback)
{
    if ((mask & MT_RSN_SUITE(preferred)) != 0u) {
        return preferred;
    }
    return ((mask & MT_RSN_SUITE(fallback)) != 0u) ? fallback : 0u;
}

static uint8_t select_akm(const mt7921u_connect_params_t *params, uint32_t akm_mask, uint32_t *out_auth)
{
    uint8_t akm = 0u;
    for (uint32_t i = 0u; i < params->num_auth_algos && akm == 0u; i++) {
        *out_auth = params->auth_algos[i];
        switch (params->auth_algos[i]) {
        case MT_DOT11_AUTH_WPA3_SAE:
            akm = first_akm(akm_mask, MT_RSN_AKM_SAE, MT_RSN_AKM_SAE);
            break;
        case MT_DOT11_AUTH_RSNA_PSK:
            akm = first_akm(akm_mask, MT_RSN_AKM_PSK, MT_RSN_AKM_PSK_SHA256);
            break;
        case MT_DOT11_AUTH_RSNA:
            akm = first_akm(akm_mask, MT_RSN_AKM_8021X, MT_RSN_AKM_8021X_SHA256);
            break;
        case MT_DOT11_AUTH_WPA3_ENT:
            akm = first_akm(akm_mask, MT_RSN_AKM_8021X_SHA256, MT_RSN_AKM_8021X);
            break;
        default:
            break;
        }
    }
    return akm;
}

mt_status_t mt7921u_mlme_resolve_profile(
    const mt7921u_connect_params_t *params,
    const mt7921u_connect_candidate_t *cand,
    const mt7921u_nic_capab_t *nic,
    mt7921u_assoc_profile_t *p,
    uint32_t *out_auth_algo
)
{
    if (params == NULL || cand == NULL || nic == NULL || p == NULL || out_auth_algo == NULL) {
        return MT_ERR_INVALID_ARG;
    }
    memset(p, 0, sizeof(*p));
    *out_auth_algo = MT_DOT11_AUTH_OPEN;
    const mt7921u_ap_caps_t *ap = &cand->ap;
    if (!ap->valid || cand->channel_num == 0u) {
        return MT_ERR_UNSUPPORTED;
    }

    if (!ap->has_rsn) {
        /* Open network; a privacy bit without RSN means WEP or WPA1, which are not supported. */
        if ((ap->capability_info & MT_BIT(4)) != 0u ||
            !list_has(params->auth_algos, params->num_auth_algos, MT_DOT11_AUTH_OPEN)) {
            return MT_ERR_UNSUPPORTED;
        }
    } else {
        p->akm = select_akm(params, ap->rsn_akm_mask, out_auth_algo);
        if (p->akm == 0u) {
            return MT_ERR_UNSUPPORTED;
        }
        for (uint32_t i = 0u; i < params->num_unicast_ciphers && p->pairwise == 0u; i++) {
            uint32_t c = params->unicast_ciphers[i];
            if (data_cipher_supported(c) && (ap->rsn_pairwise_mask & MT_RSN_SUITE(c)) != 0u) {
                p->pairwise = (uint8_t)c;
            }
        }
        if (p->pairwise == 0u || !data_cipher_supported(ap->rsn_group_cipher) ||
            (params->num_multicast_ciphers > 0u &&
             !list_has(params->multicast_ciphers, params->num_multicast_ciphers, ap->rsn_group_cipher))) {
            return MT_ERR_UNSUPPORTED;
        }
        p->group = ap->rsn_group_cipher;

        const bool mfp_required = (ap->rsn_capab & MT_RSN_CAPAB_MFPR) != 0u ||
            p->akm == MT_RSN_AKM_SAE || *out_auth_algo == MT_DOT11_AUTH_WPA3_ENT;
        const bool mfp_possible = (ap->rsn_capab & MT_RSN_CAPAB_MFPC) != 0u &&
            ap->rsn_group_mgmt_cipher == MT_RSN_CIPHER_BIP_CMAC_128;
        p->use_mfp = mfp_possible && (mfp_required || params->mfp_enabled);
        if (mfp_required && !p->use_mfp) {
            return MT_ERR_UNSUPPORTED;
        }
        p->group_mgmt = p->use_mfp ? (uint8_t)MT_RSN_CIPHER_BIP_CMAC_128 : 0u;
        if (cand->has_pmkid) {
            p->has_pmkid = true;
            memcpy(p->pmkid, cand->pmkid, 16u);
        }
    }

    const mt_band_id_t band = cand->band;
    p->use_wmm = ap->has_wmm || ap->he_cap_len > 0u;
    p->use_ht = p->use_wmm && nic->has_ht && band != MT_BAND_6GHZ && ap->has_ht_cap && ap->has_ht_op;
    p->use_vht = p->use_ht && nic->has_vht && band == MT_BAND_5GHZ && ap->has_vht_cap && ap->has_vht_op;
    p->use_he = p->use_wmm && nic->has_he && ap->he_cap_len > 0u && ap->he_op_len > 0u &&
        (p->use_ht || band == MT_BAND_6GHZ);
    if (band == MT_BAND_6GHZ && !p->use_he) {
        return MT_ERR_UNSUPPORTED;
    }

    p->nss = (nic->nss == 1u) ? 1u : 2u;
    if (p->nss > 1u) {
        bool two = false;
        if (p->use_he) {
            two = ((mt_get_le16(ap->he_cap + 17u) >> 2u) & 3u) != 3u;
        } else if (p->use_vht) {
            two = ((mt_get_le16(ap->vht_cap + 4u) >> 2u) & 3u) != 3u;
        } else if (p->use_ht) {
            two = ap->ht_cap[4] != 0u;
        }
        p->nss = two ? 2u : 1u;
    }
    mt7921u_select_chandef(ap, nic, band, cand->channel_num, &p->chandef);
    if (!p->use_ht && band != MT_BAND_6GHZ) {
        p->chandef.bw = MT_CMD_CBW_20MHZ;
        p->chandef.center_ch = p->chandef.primary_ch;
    } else if (!p->use_vht && band == MT_BAND_5GHZ && p->chandef.bw > MT_CMD_CBW_40MHZ) {
        /* Cannot happen with a consistent AP; stay on the primary channel if it does. */
        p->chandef.bw = MT_CMD_CBW_20MHZ;
        p->chandef.center_ch = p->chandef.primary_ch;
    }
    return MT_OK;
}

/* ------------------------------------------------------------------ */
/* Authentication and association                                      */
/* ------------------------------------------------------------------ */

static void evt_clear(mt7921u_mlme_event_out_t *evt)
{
    memset(evt, 0, sizeof(*evt));
}

static void evt_set_body(mt7921u_mlme_event_out_t *evt, const uint8_t *body, size_t len)
{
    size_t n = (len < sizeof(evt->rx_body)) ? len : sizeof(evt->rx_body);
    if (n > 0u) {
        memcpy(evt->rx_body, body, n);
    }
    evt->rx_body_len = n;
}

/* Remember the frame in evt->tx_frame for retransmission and arm its timer. */
static void arm_retry(mt7921u_sta_mlme_t *mlme, const mt7921u_mlme_event_out_t *evt, uint64_t now, uint32_t timeout)
{
    memcpy(mlme->last_frame, evt->tx_frame, evt->tx_frame_len);
    mlme->last_frame_len = evt->tx_frame_len;
    mlme->tries = 1u;
    mlme->deadline_ms = now + timeout;
}

static void fail_attempt(mt7921u_sta_mlme_t *mlme, mt7921u_mlme_event_out_t *evt, uint32_t status, uint16_t dot11)
{
    mlme_reset_bss(mlme);
    evt->action = MT_MLME_ACT_ATTEMPT_FAILED;
    evt->assoc_status = status;
    evt->status_or_reason = dot11;
    evt->tx_frame_len = 0u;
}

static void request_sae(mt7921u_sta_mlme_t *mlme, mt7921u_mlme_event_out_t *evt, uint32_t indication,
                        mt_mlme_state_t next, uint64_t now)
{
    mlme->state = next;
    mlme->deadline_ms = now + MT_MLME_OS_TIMEOUT_MS;
    evt->action = MT_MLME_ACT_SAE_PARAMS_NEEDED;
    evt->sae_indication = indication;
}

static mt_status_t send_open_auth(mt7921u_sta_mlme_t *mlme, uint64_t now, mt7921u_mlme_event_out_t *evt)
{
    mt_status_t st = mt7921u_build_auth_frame(
        mlme->local_mac, mlme->bssid, mlme_next_seq(mlme), MT_WLAN_AUTH_OPEN, 1u, MT_WLAN_STATUS_SUCCESS,
        NULL, 0u, evt->tx_frame, sizeof(evt->tx_frame), &evt->tx_frame_len);
    if (st == MT_OK) {
        mlme->state = MT_MLME_AUTH_SENT;
        arm_retry(mlme, evt, now, MT_MLME_AUTH_TIMEOUT_MS);
    }
    return st;
}

mt_status_t mt7921u_mlme_start_connect(
    mt7921u_sta_mlme_t *mlme,
    const mt7921u_connect_params_t *params,
    uint32_t candidate_index,
    const uint8_t *current_bssid,
    uint64_t now_ms,
    mt7921u_mlme_event_out_t *evt
)
{
    if (mlme == NULL || params == NULL || evt == NULL || candidate_index >= params->num_candidates) {
        return MT_ERR_INVALID_ARG;
    }
    evt_clear(evt);

    const mt7921u_connect_candidate_t *cand = &params->candidates[candidate_index];
    mt7921u_assoc_profile_t profile;
    uint32_t auth_algo;
    mt_status_t st = mt7921u_mlme_resolve_profile(params, cand, &mlme->nic, &profile, &auth_algo);
    if (st != MT_OK) {
        return st;
    }

    uint8_t prev[6] = { 0u };
    if (current_bssid != NULL) {
        memcpy(prev, current_bssid, 6u); /* may alias mlme->bssid */
    }
    mlme_reset_bss(mlme);
    mlme->is_reassoc = (current_bssid != NULL);
    memcpy(mlme->prev_bssid, prev, 6u);
    memcpy(mlme->bssid, cand->bssid, 6u);
    mlme->profile = profile;
    mlme->ap = cand->ap;
    mlme->dot11_auth_algo = auth_algo;
    mlme->rssi_dbm = cand->rssi_dbm;
    mlme->ssid_len = params->ssid_len;
    memcpy(mlme->ssid, params->ssid, sizeof(mlme->ssid));
    mlme->extra_ies_len = params->extra_ies_len;
    memcpy(mlme->extra_ies, params->extra_ies, params->extra_ies_len);

    if (profile.akm == MT_RSN_AKM_SAE && !profile.has_pmkid) {
        request_sae(mlme, evt, MT_WDI_SAE_IND_COMMIT_PARAMS_NEEDED, MT_MLME_SAE_WAIT_COMMIT, now_ms);
        return MT_OK;
    }
    return send_open_auth(mlme, now_ms, evt);
}

#define MT_SPECTRUM_MGMT_MAX (4u + 2u + (2u * MT_MAX_CHANNELS_PER_BAND))

/* What an access point with spectrum management asks for: our power range and channels. */
static size_t put_spectrum_mgmt(const mt7921u_sta_mlme_t *mlme, uint8_t out[MT_SPECTRUM_MGMT_MAX])
{
    const mt7921u_chandef_t *cd = &mlme->profile.chandef;
    size_t pos = 0u;

    out[pos++] = MT_WLAN_EID_PWR_CAPABILITY;
    out[pos++] = 2u;
    out[pos++] = 0u;
    out[pos++] = (uint8_t)(mt7921u_max_tx_power(mlme->radio, cd->band, cd->primary_ch) / 2);
    for (uint32_t b = 0u; b < mlme->radio->num_bands; b++) {
        const mt_band_profile_t *bp = &mlme->radio->bands[b];
        if (bp->band_id != cd->band) {
            continue;
        }
        out[pos++] = MT_WLAN_EID_SUPPORTED_CHANNELS;
        out[pos++] = (uint8_t)(2u * bp->num_channels);
        for (uint32_t i = 0u; i < bp->num_channels; i++) {
            out[pos++] = bp->channels[i].channel_num;
            out[pos++] = 1u;
        }
    }
    return pos;
}

static mt_status_t send_assoc_req(mt7921u_sta_mlme_t *mlme, uint64_t now, mt7921u_mlme_event_out_t *evt)
{
    uint32_t capab = MT_BIT(0); /* ESS */
    if (mlme->profile.chandef.band == MT_BAND_2GHZ) {
        capab |= MT_BIT(10);                              /* short slot time */
        capab |= mlme->ap.capability_info & MT_BIT(5);    /* short preamble when the AP has it */
    }
    if (mlme->profile.akm != 0u) {
        capab |= MT_BIT(4);
    }
    if (mlme->radio != NULL) {
        capab |= mlme->ap.capability_info & MT_WLAN_CAPAB_SPECTRUM_MGMT;
    }

    uint8_t *f = evt->tx_frame;
    size_t pos = MT_IEEE80211_MGMT_HDR_LEN;
    write_mgmt_hdr(f, mlme->is_reassoc ? MT_IEEE80211_STYPE_REASSOC_REQ : MT_IEEE80211_STYPE_ASSOC_REQ,
                   mlme->bssid, mlme->local_mac, mlme->bssid, mlme_next_seq(mlme));
    mt_put_le16(f + pos, (uint16_t)capab); pos += 2u;
    mt_put_le16(f + pos, 5u); pos += 2u; /* listen interval */
    if (mlme->is_reassoc) {
        memcpy(f + pos, mlme->prev_bssid, 6u); pos += 6u;
    }
    f[pos++] = MT_WLAN_EID_SSID;
    f[pos++] = mlme->ssid_len;
    memcpy(f + pos, mlme->ssid, mlme->ssid_len);
    pos += mlme->ssid_len;

    mlme->profile.use_h2e = mlme->sae_h2e;
    size_t ies_len = 0u;
    mt_status_t st = mt7921u_build_assoc_elements(&mlme->ap, &mlme->nic, &mlme->profile,
        mlme->extra_ies, mlme->extra_ies_len, f + pos, sizeof(evt->tx_frame) - pos, &ies_len);
    if (st != MT_OK) {
        evt->tx_frame_len = 0u;
        return st;
    }
    evt->tx_frame_len = pos + ies_len;
    if ((capab & MT_WLAN_CAPAB_SPECTRUM_MGMT) != 0u) {
        /* The standard places these two behind the rates. */
        uint8_t extra[MT_SPECTRUM_MGMT_MAX];
        const size_t extra_len = put_spectrum_mgmt(mlme, extra);
        while (pos + 2u <= evt->tx_frame_len && (f[pos] == MT_WLAN_EID_SUPP_RATES || f[pos] == MT_WLAN_EID_EXT_SUPP_RATES)) {
            pos += 2u + (size_t)f[pos + 1u];
        }
        if (pos > evt->tx_frame_len || extra_len > sizeof(evt->tx_frame) - evt->tx_frame_len) {
            evt->tx_frame_len = 0u;
            return MT_ERR_BUFFER_TOO_SMALL;
        }
        memmove(f + pos + extra_len, f + pos, evt->tx_frame_len - pos);
        memcpy(f + pos, extra, extra_len);
        evt->tx_frame_len += extra_len;
    }

    mlme->last_assoc_req_body_len = (uint16_t)(evt->tx_frame_len - MT_IEEE80211_MGMT_HDR_LEN);
    memcpy(mlme->last_assoc_req_body, f + MT_IEEE80211_MGMT_HDR_LEN, mlme->last_assoc_req_body_len);
    mlme->state = MT_MLME_ASSOC_SENT;
    arm_retry(mlme, evt, now, MT_MLME_AUTH_TIMEOUT_MS);
    return MT_OK;
}

/* Append a 255/ext element to the SAE payload. */
static bool put_ext(uint8_t *buf, size_t cap, size_t *pos, uint8_t ext, const uint8_t *v, size_t len)
{
    if (len > 254u || *pos + 3u + len > cap) {
        return false;
    }
    buf[(*pos)++] = MT_WLAN_EID_EXTENSION;
    buf[(*pos)++] = (uint8_t)(len + 1u);
    buf[(*pos)++] = ext;
    memcpy(buf + *pos, v, len);
    *pos += len;
    return true;
}

static mt_status_t send_sae_commit(mt7921u_sta_mlme_t *mlme, const mt_wdi_sae_params_req_t *req,
                                   uint64_t now, mt7921u_mlme_event_out_t *evt)
{
    /* Build the body in place behind the fixed authentication fields. */
    uint8_t *p = evt->tx_frame + MT_IEEE80211_MGMT_HDR_LEN + 6u;
    const size_t cap = sizeof(evt->tx_frame) - MT_IEEE80211_MGMT_HDR_LEN - 6u;
    const bool h2e = (req->request_type == MT_WDI_SAE_REQ_COMMIT_H2E_PARAMS) ||
                     (req->status_code == MT_WLAN_STATUS_SAE_HASH_TO_ELEMENT);
    size_t pos = 0u;

    if (2u + (size_t)req->token_len + req->scalar_len + req->element_len > cap) {
        return MT_ERR_BUFFER_TOO_SMALL;
    }
    mt_put_le16(p, req->group); pos = 2u;
    if (!h2e && req->token_len > 0u) {
        memcpy(p + pos, req->token, req->token_len); pos += req->token_len;
    }
    memcpy(p + pos, req->scalar, req->scalar_len); pos += req->scalar_len;
    memcpy(p + pos, req->element, req->element_len); pos += req->element_len;
    if (h2e && req->rejected_groups_len > 0u &&
        !put_ext(p, cap, &pos, WLAN_EID_EXT_REJECTED_GROUPS, req->rejected_groups, req->rejected_groups_len)) {
        return MT_ERR_BUFFER_TOO_SMALL;
    }
    if (h2e && req->token_len > 0u &&
        !put_ext(p, cap, &pos, WLAN_EID_EXT_ANTI_CLOGGING_TOKEN, req->token, req->token_len)) {
        return MT_ERR_BUFFER_TOO_SMALL;
    }

    mt_status_t st = mt7921u_build_auth_frame(mlme->local_mac, mlme->bssid, mlme_next_seq(mlme),
        MT_WLAN_AUTH_SAE, 1u, h2e ? MT_WLAN_STATUS_SAE_HASH_TO_ELEMENT : MT_WLAN_STATUS_SUCCESS,
        NULL, 0u, evt->tx_frame, sizeof(evt->tx_frame), &evt->tx_frame_len);
    if (st != MT_OK) {
        return st;
    }
    evt->tx_frame_len += pos;
    mlme->sae_h2e = h2e;
    mlme->state = MT_MLME_SAE_COMMIT_SENT;
    arm_retry(mlme, evt, now, MT_MLME_SAE_TIMEOUT_MS);
    return MT_OK;
}

static mt_status_t send_sae_confirm(mt7921u_sta_mlme_t *mlme, const mt_wdi_sae_params_req_t *req,
                                    uint64_t now, mt7921u_mlme_event_out_t *evt)
{
    uint8_t payload[2u + 64u];
    if (req->confirm_len > sizeof(payload) - 2u) {
        return MT_ERR_BUFFER_TOO_SMALL;
    }
    mt_put_le16(payload, req->send_confirm);
    memcpy(payload + 2u, req->confirm, req->confirm_len);
    mt_status_t st = mt7921u_build_auth_frame(mlme->local_mac, mlme->bssid, mlme_next_seq(mlme),
        MT_WLAN_AUTH_SAE, 2u, MT_WLAN_STATUS_SUCCESS, payload, 2u + (size_t)req->confirm_len,
        evt->tx_frame, sizeof(evt->tx_frame), &evt->tx_frame_len);
    if (st == MT_OK) {
        const uint8_t tries = (mlme->state == MT_MLME_SAE_CONFIRM_SENT) ? mlme->tries : 0u;
        mlme->state = MT_MLME_SAE_CONFIRM_SENT;
        arm_retry(mlme, evt, now, MT_MLME_SAE_TIMEOUT_MS);
        mlme->tries = (uint8_t)(tries + 1u);
    }
    return st;
}

mt_status_t mt7921u_mlme_sae_params(
    mt7921u_sta_mlme_t *mlme,
    const mt_wdi_sae_params_req_t *req,
    uint64_t now_ms,
    mt7921u_mlme_event_out_t *evt
)
{
    if (mlme == NULL || req == NULL || evt == NULL) {
        return MT_ERR_INVALID_ARG;
    }
    evt_clear(evt);
    if (mlme->state < MT_MLME_SAE_WAIT_COMMIT || mlme->state > MT_MLME_SAE_WAIT_RESULT ||
        !mt_mac_equal(req->bssid, mlme->bssid)) {
        return MT_ERR_INVALID_ARG; /* stale answer for an attempt that is over */
    }

    switch (req->request_type) {
    case MT_WDI_SAE_REQ_COMMIT_PARAMS:
    case MT_WDI_SAE_REQ_COMMIT_H2E_PARAMS:
        return send_sae_commit(mlme, req, now_ms, evt);

    case MT_WDI_SAE_REQ_CONFIRM_PARAMS:
        if (mlme->state != MT_MLME_SAE_WAIT_CONFIRM && mlme->state != MT_MLME_SAE_CONFIRM_SENT) {
            return MT_ERR_INVALID_ARG;
        }
        return send_sae_confirm(mlme, req, now_ms, evt);

    case MT_WDI_SAE_REQ_SUCCESS:
        if (mlme->state != MT_MLME_SAE_WAIT_RESULT) {
            return MT_ERR_INVALID_ARG;
        }
        return send_assoc_req(mlme, now_ms, evt);

    case MT_WDI_SAE_REQ_FAILURE:
        fail_attempt(mlme, evt, MT_WDI_ASSOC_STATUS_AUTH_FAILED_BY_PEER, 1u);
        return MT_OK;

    default:
        return MT_ERR_UNSUPPORTED;
    }
}

/* ------------------------------------------------------------------ */
/* Received management frames                                          */
/* ------------------------------------------------------------------ */

static mt_status_t rx_auth(mt7921u_sta_mlme_t *mlme, const uint8_t *body, size_t len,
                           uint64_t now, mt7921u_mlme_event_out_t *evt)
{
    if (len < 6u) {
        return MT_ERR_BAD_FORMAT;
    }
    const uint16_t alg = mt_get_le16(body);
    const uint16_t seq = mt_get_le16(body + 2u);
    const uint16_t status = mt_get_le16(body + 4u);

    if (mlme->state == MT_MLME_AUTH_SENT && alg == MT_WLAN_AUTH_OPEN && seq == 2u) {
        if (status != MT_WLAN_STATUS_SUCCESS) {
            evt_set_body(evt, body, len);
            fail_attempt(mlme, evt, MT_WDI_ASSOC_STATUS_AUTH_FAILED_BY_PEER, status);
            return MT_OK;
        }
        return send_assoc_req(mlme, now, evt);
    }

    if (mlme->state == MT_MLME_SAE_COMMIT_SENT && alg == MT_WLAN_AUTH_SAE && seq == 1u) {
        evt_set_body(evt, body, len);
        if (status != MT_WLAN_STATUS_SUCCESS && status != MT_WLAN_STATUS_SAE_HASH_TO_ELEMENT &&
            status != MT_WLAN_STATUS_ANTI_CLOGGING && status != MT_WLAN_STATUS_UNSUPP_GROUP) {
            fail_attempt(mlme, evt, MT_WDI_ASSOC_STATUS_AUTH_FAILED_BY_PEER, status);
            return MT_OK;
        }
        /* The OS answers with a confirm, or with a new commit (token or another group). */
        request_sae(mlme, evt, MT_WDI_SAE_IND_COMMIT_FRAME, MT_MLME_SAE_WAIT_CONFIRM, now);
        return MT_OK;
    }

    if (mlme->state == MT_MLME_SAE_CONFIRM_SENT && alg == MT_WLAN_AUTH_SAE && seq == 2u) {
        evt_set_body(evt, body, len);
        if (status != MT_WLAN_STATUS_SUCCESS) {
            fail_attempt(mlme, evt, MT_WDI_ASSOC_STATUS_AUTH_FAILED_BY_PEER, status);
            return MT_OK;
        }
        request_sae(mlme, evt, MT_WDI_SAE_IND_CONFIRM_FRAME, MT_MLME_SAE_WAIT_RESULT, now);
    }
    return MT_OK; /* anything else is a duplicate or late frame */
}

static mt_status_t rx_assoc_resp(mt7921u_sta_mlme_t *mlme, const uint8_t *body, size_t len,
                                 uint64_t now, mt7921u_mlme_event_out_t *evt)
{
    if (mlme->state != MT_MLME_ASSOC_SENT) {
        return MT_OK;
    }
    if (len < 6u) {
        return MT_ERR_BAD_FORMAT;
    }
    const uint16_t status = mt_get_le16(body + 2u);
    evt_set_body(evt, body, len);

    if (status != MT_WLAN_STATUS_SUCCESS) {
        if (mlme->profile.akm == MT_RSN_AKM_SAE && mlme->profile.has_pmkid) {
            /* The AP forgot the cached PMK: run SAE in full with the same AP. */
            mlme->profile.has_pmkid = false;
            evt->rx_body_len = 0u;
            request_sae(mlme, evt, MT_WDI_SAE_IND_COMMIT_PARAMS_NEEDED, MT_MLME_SAE_WAIT_COMMIT, now);
            return MT_OK;
        }
        fail_attempt(mlme, evt, MT_WDI_ASSOC_STATUS_ASSOC_FAILED_BY_PEER, status);
        return MT_OK;
    }

    mlme->aid = (uint16_t)(mt_get_le16(body + 4u) & 0x3fffu);
    mlme->state = MT_MLME_ASSOCIATED;
    mlme->deadline_ms = 0u;
    evt->aid = mlme->aid;
    evt->action = MT_MLME_ACT_ASSOC_SUCCEEDED;
    return MT_OK;
}

static void build_sa_query(mt7921u_sta_mlme_t *mlme, uint8_t action, uint16_t id, mt7921u_mlme_event_out_t *evt)
{
    write_mgmt_hdr(evt->tx_frame, MT_IEEE80211_STYPE_ACTION, mlme->bssid, mlme->local_mac, mlme->bssid,
                   mlme_next_seq(mlme));
    uint8_t *b = evt->tx_frame + MT_IEEE80211_MGMT_HDR_LEN;
    b[0] = MT_WLAN_CATEGORY_SA_QUERY;
    b[1] = action;
    mt_put_le16(b + 2u, id);
    evt->tx_frame_len = MT_IEEE80211_MGMT_HDR_LEN + 4u;
    evt->tx_protected = true;
}

static void rx_disconnect(mt7921u_sta_mlme_t *mlme, bool is_disassoc, bool decrypted, const uint8_t *body,
                          size_t len, uint64_t now, mt7921u_mlme_event_out_t *evt)
{
    const uint16_t reason = (len >= 2u) ? mt_get_le16(body) : 1u;

    if (mlme->state == MT_MLME_ASSOCIATED && mlme->profile.use_mfp && mlme->pairwise_key_installed && !decrypted) {
        /*
         * Anyone can forge this. Only "you are not associated" is worth checking, because an AP
         * that lost our keys cannot protect it; ask it through SA Query.
         */
        if (!mlme->sa_query_active &&
            (reason == MT_WLAN_REASON_CLASS2_NONAUTH || reason == MT_WLAN_REASON_CLASS3_NONASSOC)) {
            mlme->sa_query_active = true;
            mlme->sa_query_tries = 1u;
            mlme->sa_query_id = (uint16_t)(mlme->sa_query_id + 1u);
            mlme->sa_query_deadline_ms = now + MT_MLME_SA_QUERY_RETRY_MS;
            build_sa_query(mlme, MT_WLAN_ACTION_SA_QUERY_REQ, mlme->sa_query_id, evt);
        }
        return;
    }

    const bool was_associated = (mlme->state == MT_MLME_ASSOCIATED);
    const uint32_t status = is_disassoc ? MT_WDI_ASSOC_STATUS_PEER_DISASSOC : MT_WDI_ASSOC_STATUS_PEER_DEAUTH;
    evt_set_body(evt, body, len);
    evt->rx_is_disassoc = is_disassoc;
    fail_attempt(mlme, evt, status, reason);
    if (was_associated) {
        evt->action = MT_MLME_ACT_PEER_DISCONNECTED;
    }
}

static void rx_action(mt7921u_sta_mlme_t *mlme, bool decrypted, const uint8_t *body, size_t len,
                      mt7921u_mlme_event_out_t *evt)
{
    if (mlme->state != MT_MLME_ASSOCIATED || len < 2u) {
        return;
    }
    if (mlme->profile.use_mfp && mlme->pairwise_key_installed && !decrypted) {
        return; /* robust action frames must be protected */
    }

    if (body[0] == MT_WLAN_CATEGORY_SA_QUERY && len >= 4u) {
        const uint16_t id = mt_get_le16(body + 2u);
        if (body[1] == MT_WLAN_ACTION_SA_QUERY_REQ && mlme->pairwise_key_installed) {
            build_sa_query(mlme, MT_WLAN_ACTION_SA_QUERY_RESP, id, evt);
        } else if (body[1] == MT_WLAN_ACTION_SA_QUERY_RESP && id == mlme->sa_query_id) {
            mlme->sa_query_active = false;
        }
        return;
    }
    if (body[0] != MT_WLAN_CATEGORY_BACK) {
        return;
    }

    if (body[1] == MT_WLAN_ACTION_ADDBA_REQ && len >= 9u) {
        const uint16_t params = mt_get_le16(body + 3u);
        const uint8_t tid = (uint8_t)((params >> 2u) & 0x0fu);
        uint16_t win = (uint16_t)(params >> 6u);
        if (tid >= MT_MLME_NUM_TIDS) {
            return;
        }
        if (win == 0u || win > MT_MLME_BA_WINDOW) {
            win = MT_MLME_BA_WINDOW;
        }
        /* Accept immediate block ack only; delayed is obsolete. */
        const bool accept = mlme->profile.use_wmm && (params & MT_BIT(1)) != 0u;
        write_mgmt_hdr(evt->tx_frame, MT_IEEE80211_STYPE_ACTION, mlme->bssid, mlme->local_mac, mlme->bssid,
                       mlme_next_seq(mlme));
        uint8_t *b = evt->tx_frame + MT_IEEE80211_MGMT_HDR_LEN;
        b[0] = MT_WLAN_CATEGORY_BACK;
        b[1] = MT_WLAN_ACTION_ADDBA_RESP;
        b[2] = body[2];
        mt_put_le16(b + 3u, accept ? 0u : 37u);
        mt_put_le16(b + 5u, (uint16_t)((params & 0x003fu) | ((uint32_t)win << 6u)));
        mt_put_le16(b + 7u, 0u);
        evt->tx_frame_len = MT_IEEE80211_MGMT_HDR_LEN + 9u;
        evt->tx_protected = mlme->profile.use_mfp && mlme->pairwise_key_installed;
        if (accept) {
            mlme->rx_ba_mask |= (uint8_t)MT_BIT(tid);
            evt->action = MT_MLME_ACT_BLOCK_ACK;
            evt->ba.start = true;
            evt->ba.tid = tid;
            evt->ba.win_size = win;
            evt->ba.ssn = (uint16_t)(mt_get_le16(body + 7u) >> 4u);
        }
        return;
    }

    if (body[1] == MT_WLAN_ACTION_ADDBA_RESP && len >= 9u) {
        if (!mlme->addba_pending || body[2] != mlme->addba_token) {
            return;
        }
        mlme->addba_pending = false;
        const uint16_t params = mt_get_le16(body + 5u);
        if (mt_get_le16(body + 3u) != MT_WLAN_STATUS_SUCCESS || ((params >> 2u) & 0x0fu) != mlme->addba_tid) {
            return;
        }
        uint16_t win = (uint16_t)(params >> 6u);
        mlme->tx_ba_mask |= (uint8_t)MT_BIT(mlme->addba_tid);
        evt->action = MT_MLME_ACT_BLOCK_ACK;
        evt->ba.is_tx = true;
        evt->ba.start = true;
        evt->ba.tid = mlme->addba_tid;
        evt->ba.win_size = (win == 0u || win > MT_MLME_BA_WINDOW) ? (uint16_t)MT_MLME_BA_WINDOW : win;
        return;
    }

    if (body[1] == MT_WLAN_ACTION_DELBA && len >= 6u) {
        const uint16_t params = mt_get_le16(body + 2u);
        const uint8_t tid = (uint8_t)(params >> 12u);
        const bool from_originator = (params & MT_BIT(11)) != 0u;
        if (tid >= MT_MLME_NUM_TIDS) {
            return;
        }
        uint8_t *mask = from_originator ? &mlme->rx_ba_mask : &mlme->tx_ba_mask;
        if ((*mask & MT_BIT(tid)) != 0u) {
            *mask = (uint8_t)(*mask & ~MT_BIT(tid));
            evt->action = MT_MLME_ACT_BLOCK_ACK;
            evt->ba.is_tx = !from_originator;
            evt->ba.tid = tid;
        }
    }
}

mt_status_t mt7921u_mlme_handle_rx_mgmt(
    mt7921u_sta_mlme_t *mlme,
    const uint8_t *frame,
    size_t frame_len,
    bool decrypted,
    uint64_t now_ms,
    mt7921u_mlme_event_out_t *evt
)
{
    if (mlme == NULL || frame == NULL || evt == NULL) {
        return MT_ERR_INVALID_ARG;
    }
    evt_clear(evt);
    if (frame_len < MT_IEEE80211_MGMT_HDR_LEN) {
        return MT_ERR_BAD_FORMAT;
    }

    const uint16_t fc = mt_get_le16(frame);
    const uint8_t stype = (uint8_t)((fc >> 4u) & 0x0fu);
    if (((fc >> 2u) & 0x3u) != MT_IEEE80211_FTYPE_MGMT || mlme->state == MT_MLME_IDLE) {
        return MT_OK;
    }
    /* Only frames sent by our AP, to us or to everyone in its BSS. */
    if (!mt_mac_equal(frame + 10u, mlme->bssid) || !mt_mac_equal(frame + 16u, mlme->bssid) ||
        (!mt_mac_equal(frame + 4u, mlme->local_mac) && !mt_mac_is_multicast(frame + 4u))) {
        return MT_OK;
    }

    const uint8_t *body = frame + MT_IEEE80211_MGMT_HDR_LEN;
    const size_t body_len = frame_len - MT_IEEE80211_MGMT_HDR_LEN;
    const bool to_us = !mt_mac_is_multicast(frame + 4u);

    switch (stype) {
    case MT_IEEE80211_STYPE_AUTH:
        return to_us ? rx_auth(mlme, body, body_len, now_ms, evt) : MT_OK;
    case MT_IEEE80211_STYPE_ASSOC_RESP:
    case MT_IEEE80211_STYPE_REASSOC_RESP:
        return to_us ? rx_assoc_resp(mlme, body, body_len, now_ms, evt) : MT_OK;
    case MT_IEEE80211_STYPE_DEAUTH:
    case MT_IEEE80211_STYPE_DISASSOC:
        rx_disconnect(mlme, stype == MT_IEEE80211_STYPE_DISASSOC, decrypted, body, body_len, now_ms, evt);
        return MT_OK;
    case MT_IEEE80211_STYPE_ACTION:
        if (to_us) {
            rx_action(mlme, decrypted, body, body_len, evt);
        }
        return MT_OK;
    default:
        return MT_OK;
    }
}

/* ------------------------------------------------------------------ */
/* Timers and teardown                                                 */
/* ------------------------------------------------------------------ */

mt_status_t mt7921u_mlme_tick(mt7921u_sta_mlme_t *mlme, uint64_t now_ms, mt7921u_mlme_event_out_t *evt)
{
    if (mlme == NULL || evt == NULL) {
        return MT_ERR_INVALID_ARG;
    }
    evt_clear(evt);

    if (mlme->addba_pending && now_ms >= mlme->addba_deadline_ms) {
        mlme->addba_pending = false; /* the AP ignored us: stay without aggregation */
    }
    if (mlme->sa_query_active && now_ms >= mlme->sa_query_deadline_ms) {
        if (mlme->sa_query_tries >= MT_MLME_SA_QUERY_MAX) {
            fail_attempt(mlme, evt, MT_WDI_ASSOC_STATUS_PEER_DEAUTH, MT_WLAN_REASON_CLASS3_NONASSOC);
            evt->action = MT_MLME_ACT_PEER_DISCONNECTED;
            return MT_OK;
        }
        mlme->sa_query_tries++;
        mlme->sa_query_deadline_ms = now_ms + MT_MLME_SA_QUERY_RETRY_MS;
        build_sa_query(mlme, MT_WLAN_ACTION_SA_QUERY_REQ, mlme->sa_query_id, evt);
        return MT_OK;
    }
    if (mlme->deadline_ms == 0u || now_ms < mlme->deadline_ms) {
        return MT_OK;
    }

    switch (mlme->state) {
    case MT_MLME_AUTH_SENT:
    case MT_MLME_SAE_COMMIT_SENT:
    case MT_MLME_ASSOC_SENT:
        if (mlme->tries < MT_MLME_MAX_TRIES) {
            mlme->tries++;
            mlme->deadline_ms = now_ms +
                ((mlme->state == MT_MLME_SAE_COMMIT_SENT) ? MT_MLME_SAE_TIMEOUT_MS : MT_MLME_AUTH_TIMEOUT_MS);
            memcpy(evt->tx_frame, mlme->last_frame, mlme->last_frame_len);
            evt->tx_frame_len = mlme->last_frame_len;
            evt->tx_frame[1] |= 0x08u; /* Retry */
            return MT_OK;
        }
        fail_attempt(mlme, evt, (mlme->state == MT_MLME_ASSOC_SENT)
            ? MT_WDI_ASSOC_STATUS_NO_ASSOC_RESPONSE : MT_WDI_ASSOC_STATUS_NO_AUTH_RESPONSE, 0u);
        return MT_OK;

    case MT_MLME_SAE_CONFIRM_SENT:
        if (mlme->tries < MT_MLME_MAX_TRIES) {
            /* Send-confirm must grow on every transmission, so the OS has to compute a new one. */
            request_sae(mlme, evt, MT_WDI_SAE_IND_CONFIRM_RESEND, MT_MLME_SAE_CONFIRM_SENT, now_ms);
            return MT_OK;
        }
        fail_attempt(mlme, evt, MT_WDI_ASSOC_STATUS_NO_AUTH_RESPONSE, 0u);
        return MT_OK;

    case MT_MLME_SAE_WAIT_COMMIT:
    case MT_MLME_SAE_WAIT_CONFIRM:
    case MT_MLME_SAE_WAIT_RESULT:
        fail_attempt(mlme, evt, MT_WDI_ASSOC_STATUS_FAILURE, 0u);
        return MT_OK;

    case MT_MLME_IDLE:
    case MT_MLME_ASSOCIATED:
    default:
        mlme->deadline_ms = 0u;
        return MT_OK;
    }
}

void mt7921u_mlme_beacon_loss(mt7921u_sta_mlme_t *mlme, mt7921u_mlme_event_out_t *evt)
{
    if (mlme == NULL || evt == NULL) {
        return;
    }
    evt_clear(evt);
    if (mlme->state == MT_MLME_ASSOCIATED) {
        fail_attempt(mlme, evt, MT_WDI_ASSOC_STATUS_UNREACHABLE, 0u);
        evt->action = MT_MLME_ACT_PEER_DISCONNECTED;
    }
}

mt_status_t mt7921u_mlme_request_tx_ba(mt7921u_sta_mlme_t *mlme, uint8_t tid, uint64_t now_ms,
                                       mt7921u_mlme_event_out_t *evt)
{
    if (mlme == NULL || evt == NULL || tid >= MT_MLME_NUM_TIDS) {
        return MT_ERR_INVALID_ARG;
    }
    evt_clear(evt);
    if (mlme->state != MT_MLME_ASSOCIATED || !mlme->profile.use_wmm ||
        (!mlme->profile.use_ht && !mlme->profile.use_he) || mlme->addba_pending ||
        (mlme->tx_ba_mask & MT_BIT(tid)) != 0u) {
        return MT_ERR_UNSUPPORTED;
    }
    mlme->addba_pending = true;
    mlme->addba_tid = tid;
    mlme->addba_token = (uint8_t)(mlme->addba_token + 1u);
    mlme->addba_deadline_ms = now_ms + MT_MLME_ADDBA_TIMEOUT_MS;

    write_mgmt_hdr(evt->tx_frame, MT_IEEE80211_STYPE_ACTION, mlme->bssid, mlme->local_mac, mlme->bssid,
                   mlme_next_seq(mlme));
    uint8_t *b = evt->tx_frame + MT_IEEE80211_MGMT_HDR_LEN;
    b[0] = MT_WLAN_CATEGORY_BACK;
    b[1] = MT_WLAN_ACTION_ADDBA_REQ;
    b[2] = mlme->addba_token;
    mt_put_le16(b + 3u, (uint16_t)(MT_BIT(0) | MT_BIT(1) | ((uint32_t)tid << 2u) | (MT_MLME_BA_WINDOW << 6u)));
    mt_put_le16(b + 5u, 0u);
    /*
     * The hardware numbers data frames from 0 for a new station, so only a few EAPOL frames were
     * sent so far and 0 is at or just before the current number.
     */
    mt_put_le16(b + 7u, 0u);
    evt->tx_frame_len = MT_IEEE80211_MGMT_HDR_LEN + 9u;
    evt->tx_protected = mlme->profile.use_mfp && mlme->pairwise_key_installed;
    return MT_OK;
}

mt_status_t mt7921u_mlme_disconnect(
    mt7921u_sta_mlme_t *mlme,
    uint16_t reason_code,
    bool *out_protected,
    uint8_t *out_deauth_frame,
    size_t out_cap,
    size_t *out_len
)
{
    if (mlme == NULL || out_protected == NULL || out_deauth_frame == NULL || out_len == NULL) {
        return MT_ERR_INVALID_ARG;
    }
    *out_len = 0u;
    *out_protected = false;

    mt_status_t st = MT_OK;
    if (mlme->state != MT_MLME_IDLE && mlme->state != MT_MLME_SAE_WAIT_COMMIT) {
        *out_protected = mlme->profile.use_mfp && mlme->pairwise_key_installed;
        st = mt7921u_build_deauth_frame(mlme->local_mac, mlme->bssid, mlme_next_seq(mlme), reason_code,
                                        out_deauth_frame, out_cap, out_len);
    }
    mlme_reset_bss(mlme);
    return st;
}
