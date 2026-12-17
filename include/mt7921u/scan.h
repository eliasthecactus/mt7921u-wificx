/*
 * SPDX-License-Identifier: BSD-3-Clause
 * Portable 802.11 Beacon / Probe Response parser, BSS scan cache, and scan request structures.
 */

#ifndef MT7921U_SCAN_H
#define MT7921U_SCAN_H

#include "types.h"
#include "radio_caps.h"

#define MT_IEEE80211_MAX_SSID_LEN        32u
#define MT_IEEE80211_MGMT_HDR_LEN        24u
#define MT_IEEE80211_BEACON_FIXED_LEN    12u
#define MT_SCAN_MAX_SSIDS                4u
#define MT_SCAN_MAX_IES                  600u
#define MT_SCAN_MAX_CHANNELS             128u
#define MT_BSS_CACHE_MAX_ENTRIES         64u
#define MT_BSS_MAX_RAW_BODY_LEN          2304u /* largest MMPDU */

/* 802.11 Frame Control bits */
#define MT_IEEE80211_FTYPE_MGMT          0u
#define MT_IEEE80211_STYPE_PROBE_RESP    5u
#define MT_IEEE80211_STYPE_BEACON        8u

/* 802.11 Information Element IDs */
#define MT_WLAN_EID_SSID                 0u
#define MT_WLAN_EID_DS_PARAMS            3u
#define MT_WLAN_EID_RSN                  48u
#define MT_WLAN_EID_HT_OPERATION         61u
#define MT_WLAN_EID_VHT_OPERATION        192u
#define MT_WLAN_EID_EXTENSION            255u
#define MT_WLAN_EID_EXT_HE_CAPABILITY    35u
#define MT_WLAN_EID_EXT_HE_OPERATION     36u

typedef struct mt_scan_ssid {
    uint8_t len;
    uint8_t ssid[MT_IEEE80211_MAX_SSID_LEN];
} mt_scan_ssid_t;

typedef struct mt_scan_channel {
    mt_band_id_t band;
    uint8_t channel_num;
} mt_scan_channel_t;

typedef struct mt7921u_scan_req_params {
    uint8_t bss_idx;
    uint8_t band_idx;
    uint8_t seq_num;
    bool active_scan;
    uint16_t active_dwell_ms;
    uint16_t passive_dwell_ms;
    uint32_t num_ssids;
    mt_scan_ssid_t ssids[MT_SCAN_MAX_SSIDS];
    uint32_t num_channels;
    mt_scan_channel_t channels[MT_SCAN_MAX_CHANNELS];
    bool use_random_mac;
    uint8_t random_mac[6];
    bool has_bssid;
    uint8_t bssid[6];
    bool wildcard_ssid;      /* the OS also asked for a broadcast probe */
    uint16_t ies_len;
    uint8_t ies[MT_SCAN_MAX_IES]; /* extra probe request elements */
    uint32_t max_scan_ms;    /* OS hint for the whole scan, 0 = none */
} mt7921u_scan_req_params_t;

typedef struct mt7921u_parsed_bss {
    bool is_probe_response;
    uint8_t bssid[6];
    uint8_t ssid_len;
    uint8_t ssid[MT_IEEE80211_MAX_SSID_LEN];
    uint64_t timestamp_us;
    uint16_t beacon_interval_tu;
    uint16_t capability_info;
    mt_band_id_t band;
    uint8_t channel_num;
    int8_t rssi_dbm;
    uint8_t link_quality;
    bool has_privacy;
    bool has_rsn;
    bool has_ht;
    bool has_vht;
    bool has_he;
    uint64_t host_time_100ns; /* system time of reception, 0 = not recorded */
    uint16_t raw_body_len;
    uint8_t raw_body[MT_BSS_MAX_RAW_BODY_LEN];
} mt7921u_parsed_bss_t;

typedef struct mt7921u_bss_cache {
    uint32_t count;
    mt7921u_parsed_bss_t entries[MT_BSS_CACHE_MAX_ENTRIES];
} mt7921u_bss_cache_t;

/* Convert RSSI in dBm (-100..-50) into Windows WDI LinkQuality (0..100). */
uint8_t mt7921u_rssi_to_link_quality(int8_t rssi_dbm);

/*
 * Parse a raw 802.11 management frame (Beacon or Probe Response) received from
 * MT7921U RXD payload into a normalized `mt7921u_parsed_bss_t`.
 */
mt_status_t mt7921u_parse_mgmt_beacon_or_probe(
    const uint8_t *frame,
    size_t frame_len,
    mt_band_id_t rx_band,
    uint8_t rx_channel,
    int8_t rssi_dbm,
    mt7921u_parsed_bss_t *out_bss
);

/* BSS cache lifecycle & lookup operations */
void mt7921u_bss_cache_init(mt7921u_bss_cache_t *cache);
void mt7921u_bss_cache_clear(mt7921u_bss_cache_t *cache);
mt_status_t mt7921u_bss_cache_upsert(mt7921u_bss_cache_t *cache, const mt7921u_parsed_bss_t *bss);
const mt7921u_parsed_bss_t *mt7921u_bss_cache_find_bssid(
    const mt7921u_bss_cache_t *cache,
    const uint8_t bssid[6]
);
const mt7921u_parsed_bss_t *mt7921u_bss_cache_find_ssid(
    const mt7921u_bss_cache_t *cache,
    const uint8_t *ssid,
    uint8_t ssid_len
);

#endif /* MT7921U_SCAN_H */
