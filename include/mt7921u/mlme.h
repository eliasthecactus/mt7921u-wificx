/*
 * SPDX-License-Identifier: BSD-3-Clause
 * Portable 802.11 Station MLME state machine and Auth/Assoc/Deauth frame codecs.
 */

#ifndef MT7921U_MLME_H
#define MT7921U_MLME_H

#include "types.h"
#include "radio_caps.h"
#include "scan.h"

/* 802.11 Management frame subtypes */
#define MT_IEEE80211_STYPE_ASSOC_REQ      0u
#define MT_IEEE80211_STYPE_ASSOC_RESP     1u
#define MT_IEEE80211_STYPE_REASSOC_REQ    2u
#define MT_IEEE80211_STYPE_REASSOC_RESP   3u
#define MT_IEEE80211_STYPE_DISASSOC       10u
#define MT_IEEE80211_STYPE_AUTH           11u
#define MT_IEEE80211_STYPE_DEAUTH         12u

/* 802.11 Authentication algorithms */
#define MT_WLAN_AUTH_OPEN                 0u
#define MT_WLAN_AUTH_SHARED_KEY           1u
#define MT_WLAN_AUTH_FT                   2u
#define MT_WLAN_AUTH_SAE                  3u

/* 802.11 Reason & Status codes */
#define MT_WLAN_STATUS_SUCCESS            0u
#define MT_WLAN_REASON_DEAUTH_LEAVING     3u

/* 802.11 IEs used in Association Request */
#define MT_WLAN_EID_SUPP_RATES            1u
#define MT_WLAN_EID_EXT_SUPP_RATES        50u

#define MT_MLME_MAX_EXTRA_IES             512u
#define MT_MLME_MAX_MGMT_FRAME            1024u
#define MT_MLME_PEER_WCID                 1u
#define MT_MLME_BMC_WCID                  0u

typedef enum mt_mlme_state {
    MT_MLME_IDLE = 0,
    MT_MLME_AUTH_SENT = 1,
    MT_MLME_ASSOC_SENT = 2,
    MT_MLME_ASSOCIATED = 3,
    MT_MLME_DISCONNECTING = 4
} mt_mlme_state_t;

typedef enum mt_mlme_action {
    MT_MLME_ACT_NONE = 0,
    MT_MLME_ACT_SEND_ASSOC_REQ = 1,
    MT_MLME_ACT_ASSOC_SUCCEEDED = 2,
    MT_MLME_ACT_ASSOC_FAILED = 3,
    MT_MLME_ACT_PEER_DISCONNECTED = 4
} mt_mlme_action_t;

typedef struct mt7921u_connect_params {
    uint8_t bssid[6];
    bool has_bssid;
    uint8_t ssid_len;
    uint8_t ssid[MT_IEEE80211_MAX_SSID_LEN];
    mt_band_id_t band;
    uint8_t channel_num;
    uint16_t beacon_interval_tu;
    uint16_t auth_alg;
    uint32_t wdi_auth_algo;
    uint32_t wdi_unicast_cipher;
    uint32_t wdi_multicast_cipher;
    bool use_mfp;
    bool qos_enabled;
    uint16_t extra_ies_len;
    uint8_t extra_ies[MT_MLME_MAX_EXTRA_IES];
} mt7921u_connect_params_t;

typedef struct mt7921u_cipher_key_params {
    uint8_t peer_mac[6];
    uint8_t cipher_id; /* MT_MCU_CIPHER_* */
    uint8_t key_id;
    uint8_t key_len;
    uint8_t key[32];
    bool is_pairwise;
    bool is_install; /* true = add, false = delete */
} mt7921u_cipher_key_params_t;

typedef struct mt7921u_mlme_event_out {
    mt_mlme_action_t action;
    uint16_t status_or_reason;
    uint16_t aid;
    size_t tx_frame_len;
    uint8_t tx_frame[MT_MLME_MAX_MGMT_FRAME];
    size_t assoc_resp_body_len;
    uint8_t assoc_resp_body[MT_MLME_MAX_MGMT_FRAME];
} mt7921u_mlme_event_out_t;

typedef struct mt7921u_sta_mlme {
    mt_mlme_state_t state;
    uint8_t local_mac[6];
    uint8_t bssid[6];
    uint8_t ssid_len;
    uint8_t ssid[MT_IEEE80211_MAX_SSID_LEN];
    mt_band_id_t band;
    uint8_t channel_num;
    uint16_t beacon_interval_tu;
    uint16_t aid;
    uint16_t mgmt_seq;
    uint16_t auth_alg;
    uint32_t wdi_auth_algo;
    uint32_t wdi_unicast_cipher;
    uint32_t wdi_multicast_cipher;
    bool qos_enabled;
    bool port_authorized;
    uint16_t extra_ies_len;
    uint8_t extra_ies[MT_MLME_MAX_EXTRA_IES];
    uint16_t last_assoc_req_body_len;
    uint8_t last_assoc_req_body[MT_MLME_MAX_MGMT_FRAME];
    /* Cached GTK for BIP dual-key programming on MT7921 */
    bool has_gtk;
    uint8_t gtk_key_id;
    uint8_t gtk_key[16];
} mt7921u_sta_mlme_t;

/* Frame builders & parsers */
mt_status_t mt7921u_build_auth_req_frame(
    const uint8_t local_mac[6],
    const uint8_t bssid[6],
    uint16_t seq_num,
    uint16_t auth_alg,
    uint16_t auth_seq,
    uint8_t *out_buf,
    size_t out_cap,
    size_t *out_len
);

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
);

mt_status_t mt7921u_build_deauth_frame(
    const uint8_t local_mac[6],
    const uint8_t bssid[6],
    uint16_t seq_num,
    uint16_t reason_code,
    uint8_t *out_buf,
    size_t out_cap,
    size_t *out_len
);

/* Station MLME state machine operations */
void mt7921u_mlme_init(mt7921u_sta_mlme_t *mlme, const uint8_t local_mac[6]);

mt_status_t mt7921u_mlme_start_connect(
    mt7921u_sta_mlme_t *mlme,
    const mt7921u_connect_params_t *params,
    uint8_t *out_auth_frame,
    size_t out_cap,
    size_t *out_len
);

mt_status_t mt7921u_mlme_handle_rx_mgmt(
    mt7921u_sta_mlme_t *mlme,
    const uint8_t *frame,
    size_t frame_len,
    mt7921u_mlme_event_out_t *out_evt
);

mt_status_t mt7921u_mlme_disconnect(
    mt7921u_sta_mlme_t *mlme,
    uint16_t reason_code,
    uint8_t *out_deauth_frame,
    size_t out_cap,
    size_t *out_len
);

#endif /* MT7921U_MLME_H */
