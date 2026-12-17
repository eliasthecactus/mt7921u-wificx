/*
 * SPDX-License-Identifier: BSD-3-Clause
 * Portable 802.11 Beacon / Probe Response parser and fixed-capacity BSS scan cache.
 */

#include "mt7921u/scan.h"

#include <string.h>

uint8_t mt7921u_rssi_to_link_quality(int8_t rssi_dbm)
{
    if (rssi_dbm <= -100) {
        return 0u;
    }
    if (rssi_dbm >= -50) {
        return 100u;
    }
    return (uint8_t)((rssi_dbm + 100) * 2);
}

mt_status_t mt7921u_parse_mgmt_beacon_or_probe(
    const uint8_t *frame,
    size_t frame_len,
    mt_band_id_t rx_band,
    uint8_t rx_channel,
    int8_t rssi_dbm,
    mt7921u_parsed_bss_t *out_bss
)
{
    if (frame == NULL || out_bss == NULL) {
        return MT_ERR_INVALID_ARG;
    }
    if (frame_len < MT_IEEE80211_MGMT_HDR_LEN + MT_IEEE80211_BEACON_FIXED_LEN) {
        return MT_ERR_BAD_FORMAT;
    }

    uint16_t fc = mt_get_le16(frame);
    uint8_t ftype = (uint8_t)((fc >> 2u) & 0x03u);
    uint8_t stype = (uint8_t)((fc >> 4u) & 0x0fu);

    if (ftype != MT_IEEE80211_FTYPE_MGMT ||
        (stype != MT_IEEE80211_STYPE_BEACON && stype != MT_IEEE80211_STYPE_PROBE_RESP)) {
        return MT_ERR_UNSUPPORTED;
    }

    memset(out_bss, 0, sizeof(*out_bss));
    out_bss->is_probe_response = (stype == MT_IEEE80211_STYPE_PROBE_RESP);

    /* Address 3 in 802.11 management frames is BSSID (offset 16..21) */
    memcpy(out_bss->bssid, frame + 16u, 6u);

    const uint8_t *body = frame + MT_IEEE80211_MGMT_HDR_LEN;
    size_t body_len = frame_len - MT_IEEE80211_MGMT_HDR_LEN;

    out_bss->timestamp_us = mt_get_le64(body + 0u);
    out_bss->beacon_interval_tu = mt_get_le16(body + 8u);
    out_bss->capability_info = mt_get_le16(body + 10u);
    out_bss->has_privacy = ((out_bss->capability_info & MT_BIT(4)) != 0u);
    out_bss->band = rx_band;
    out_bss->channel_num = rx_channel;
    out_bss->rssi_dbm = rssi_dbm;
    out_bss->link_quality = mt7921u_rssi_to_link_quality(rssi_dbm);

    size_t copy_len = (body_len <= MT_BSS_MAX_RAW_BODY_LEN) ? body_len : MT_BSS_MAX_RAW_BODY_LEN;
    memcpy(out_bss->raw_body, body, copy_len);
    out_bss->raw_body_len = (uint16_t)copy_len;

    /* Walk 802.11 Information Elements */
    size_t pos = MT_IEEE80211_BEACON_FIXED_LEN;
    while (pos + 2u <= body_len) {
        uint8_t eid = body[pos];
        uint8_t elen = body[pos + 1u];
        pos += 2u;

        if ((size_t)elen > body_len - pos) {
            /* Stop cleanly on truncated trailing IE without discarding valid frame */
            break;
        }

        const uint8_t *eval = body + pos;
        switch (eid) {
        case MT_WLAN_EID_SSID:
            if (elen <= MT_IEEE80211_MAX_SSID_LEN) {
                out_bss->ssid_len = elen;
                if (elen > 0u) {
                    memcpy(out_bss->ssid, eval, elen);
                }
            }
            break;

        case MT_WLAN_EID_DS_PARAMS:
            if (elen >= 1u && eval[0] > 0u) {
                out_bss->channel_num = eval[0];
            }
            break;

        case MT_WLAN_EID_RSN:
            out_bss->has_rsn = true;
            break;

        case MT_WLAN_EID_HT_OPERATION:
            out_bss->has_ht = true;
            if (elen >= 1u && eval[0] > 0u && out_bss->channel_num == 0u) {
                out_bss->channel_num = eval[0];
            }
            break;

        case MT_WLAN_EID_VHT_OPERATION:
            out_bss->has_vht = true;
            break;

        case MT_WLAN_EID_EXTENSION:
            if (elen >= 1u &&
                (eval[0] == MT_WLAN_EID_EXT_HE_CAPABILITY || eval[0] == MT_WLAN_EID_EXT_HE_OPERATION)) {
                out_bss->has_he = true;
            }
            break;

        default:
            break;
        }

        pos += (size_t)elen;
    }

    return MT_OK;
}

void mt7921u_bss_cache_init(mt7921u_bss_cache_t *cache)
{
    if (cache != NULL) {
        memset(cache, 0, sizeof(*cache));
    }
}

void mt7921u_bss_cache_clear(mt7921u_bss_cache_t *cache)
{
    if (cache != NULL) {
        cache->count = 0u;
    }
}

mt_status_t mt7921u_bss_cache_upsert(mt7921u_bss_cache_t *cache, const mt7921u_parsed_bss_t *bss)
{
    if (cache == NULL || bss == NULL) {
        return MT_ERR_INVALID_ARG;
    }

    /* Update existing BSS entry if BSSID matches */
    for (uint32_t i = 0u; i < cache->count; i++) {
        if (memcmp(cache->entries[i].bssid, bss->bssid, 6u) == 0) {
            mt7921u_parsed_bss_t merged = *bss;
            /* Preserve non-empty SSID if new frame is a hidden-SSID beacon */
            if (merged.ssid_len == 0u && cache->entries[i].ssid_len > 0u) {
                merged.ssid_len = cache->entries[i].ssid_len;
                memcpy(merged.ssid, cache->entries[i].ssid, merged.ssid_len);
            }
            cache->entries[i] = merged;
            return MT_OK;
        }
    }

    if (cache->count < MT_BSS_CACHE_MAX_ENTRIES) {
        cache->entries[cache->count++] = *bss;
        return MT_OK;
    }

    /* Cache full: replace entry with weakest RSSI if new BSS is stronger */
    uint32_t weakest_idx = 0u;
    for (uint32_t i = 1u; i < cache->count; i++) {
        if (cache->entries[i].rssi_dbm < cache->entries[weakest_idx].rssi_dbm) {
            weakest_idx = i;
        }
    }

    if (bss->rssi_dbm > cache->entries[weakest_idx].rssi_dbm) {
        cache->entries[weakest_idx] = *bss;
    }
    return MT_OK;
}

const mt7921u_parsed_bss_t *mt7921u_bss_cache_find_bssid(
    const mt7921u_bss_cache_t *cache,
    const uint8_t bssid[6]
)
{
    if (cache == NULL || bssid == NULL) {
        return NULL;
    }
    for (uint32_t i = 0u; i < cache->count; i++) {
        if (memcmp(cache->entries[i].bssid, bssid, 6u) == 0) {
            return &cache->entries[i];
        }
    }
    return NULL;
}

const mt7921u_parsed_bss_t *mt7921u_bss_cache_find_ssid(
    const mt7921u_bss_cache_t *cache,
    const uint8_t *ssid,
    uint8_t ssid_len
)
{
    if (cache == NULL || (ssid_len > 0u && ssid == NULL)) {
        return NULL;
    }

    const mt7921u_parsed_bss_t *best = NULL;
    for (uint32_t i = 0u; i < cache->count; i++) {
        const mt7921u_parsed_bss_t *e = &cache->entries[i];
        if (e->ssid_len == ssid_len && (ssid_len == 0u || memcmp(e->ssid, ssid, ssid_len) == 0)) {
            if (best == NULL || e->rssi_dbm > best->rssi_dbm) {
                best = e;
            }
        }
    }
    return best;
}
