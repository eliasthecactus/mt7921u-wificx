/*
 * SPDX-License-Identifier: BSD-3-Clause
 * Portable 802.11 Station MLME state machine and Auth/Assoc/Deauth frame codecs.
 */

#ifndef MT7921U_MLME_H
#define MT7921U_MLME_H

#include "types.h"
#include "ap_caps.h"
#include "radio_caps.h"
#include "scan.h"
#include "wdi_tlv.h"

/* 802.11 Management frame subtypes */
#define MT_IEEE80211_STYPE_ASSOC_REQ      0u
#define MT_IEEE80211_STYPE_ASSOC_RESP     1u
#define MT_IEEE80211_STYPE_REASSOC_REQ    2u
#define MT_IEEE80211_STYPE_REASSOC_RESP   3u
#define MT_IEEE80211_STYPE_DISASSOC       10u
#define MT_IEEE80211_STYPE_AUTH           11u
#define MT_IEEE80211_STYPE_DEAUTH         12u
#define MT_IEEE80211_STYPE_ACTION         13u

#define MT_IEEE80211_FC_PROTECTED         0x4000u

/* Action frame categories handled by the station MLME */
#define MT_WLAN_CATEGORY_BACK             3u
#define MT_WLAN_CATEGORY_SA_QUERY         8u
#define MT_WLAN_ACTION_ADDBA_REQ          0u
#define MT_WLAN_ACTION_ADDBA_RESP         1u
#define MT_WLAN_ACTION_DELBA              2u
#define MT_WLAN_ACTION_SA_QUERY_REQ       0u
#define MT_WLAN_ACTION_SA_QUERY_RESP      1u

/* 802.11 Authentication algorithms */
#define MT_WLAN_AUTH_OPEN                 0u
#define MT_WLAN_AUTH_SHARED_KEY           1u
#define MT_WLAN_AUTH_FT                   2u
#define MT_WLAN_AUTH_SAE                  3u

/* 802.11 Reason & Status codes */
#define MT_WLAN_STATUS_SUCCESS            0u
#define MT_WLAN_STATUS_ANTI_CLOGGING      76u
#define MT_WLAN_STATUS_SAE_HASH_TO_ELEMENT 126u
#define MT_WLAN_STATUS_INVALID_PMKID      53u
#define MT_WLAN_STATUS_UNSUPP_GROUP       77u
#define MT_WLAN_REASON_DEAUTH_LEAVING     3u
#define MT_WLAN_REASON_CLASS2_NONAUTH     6u
#define MT_WLAN_REASON_CLASS3_NONASSOC    7u

/* 802.11 IEs used in Association Request */
#define MT_WLAN_EID_SUPP_RATES            1u
#define MT_WLAN_EID_EXT_SUPP_RATES        50u
#define MT_WLAN_EID_PWR_CAPABILITY        33u
#define MT_WLAN_EID_SUPPORTED_CHANNELS    36u
#define MT_WLAN_CAPAB_SPECTRUM_MGMT       0x0100u

#define MT_MLME_MAX_EXTRA_IES             512u
#define MT_CONNECT_MAX_ALGOS              8u
#define MT_CONNECT_MAX_CANDIDATES         8u
#define MT_MLME_MAX_MGMT_FRAME            1280u
#define MT_MLME_MAX_RX_BODY               1400u
#define MT_MLME_PEER_WCID                 1u
#define MT_MLME_BMC_WCID                  19u  /* last of the 20 entries, like the interface itself */

typedef enum mt_mlme_state {
    MT_MLME_IDLE = 0,
    MT_MLME_AUTH_SENT = 1,        /* open-system authentication sent */
    MT_MLME_SAE_WAIT_COMMIT = 2,  /* the OS is computing commit values */
    MT_MLME_SAE_COMMIT_SENT = 3,
    MT_MLME_SAE_WAIT_CONFIRM = 4, /* the OS is checking the AP's commit */
    MT_MLME_SAE_CONFIRM_SENT = 5,
    MT_MLME_SAE_WAIT_RESULT = 6,  /* the OS is checking the AP's confirm */
    MT_MLME_ASSOC_SENT = 7,
    MT_MLME_ASSOCIATED = 8
} mt_mlme_state_t;

typedef enum mt_mlme_action {
    MT_MLME_ACT_NONE = 0,
    MT_MLME_ACT_ASSOC_SUCCEEDED = 1,
    MT_MLME_ACT_ATTEMPT_FAILED = 2,   /* this candidate is done; try the next one */
    MT_MLME_ACT_PEER_DISCONNECTED = 3,
    MT_MLME_ACT_SAE_PARAMS_NEEDED = 4,
    MT_MLME_ACT_BLOCK_ACK = 5
} mt_mlme_action_t;

/* Retransmission policy (milliseconds) */
#define MT_MLME_AUTH_TIMEOUT_MS           300u
#define MT_MLME_SAE_TIMEOUT_MS            1000u
#define MT_MLME_OS_TIMEOUT_MS             5000u
#define MT_MLME_SA_QUERY_RETRY_MS         200u
#define MT_MLME_SA_QUERY_MAX              5u
#define MT_MLME_MAX_TRIES                 4u
#define MT_MLME_ADDBA_TIMEOUT_MS          1000u
#define MT_MLME_NUM_TIDS                  8u
#define MT_MLME_BA_WINDOW                 64u

/* One BSS the OS allows us to join, most preferred first. */
typedef struct mt7921u_connect_candidate {
    uint8_t bssid[6];
    mt_band_id_t band;
    uint8_t channel_num; /* 0 = unknown, resolve through the BSS cache */
    int8_t rssi_dbm;
    bool has_pmkid;
    uint8_t pmkid[16];
    mt7921u_ap_caps_t ap;
} mt7921u_connect_candidate_t;

/* Decoded connect/roam request. About 4 KB: keep it in the device context, not on the stack. */
typedef struct mt7921u_connect_params {
    uint8_t ssid_len;
    uint8_t ssid[MT_IEEE80211_MAX_SSID_LEN];
    uint32_t num_auth_algos;
    uint32_t auth_algos[MT_CONNECT_MAX_ALGOS];         /* DOT11_AUTH_ALGORITHM */
    uint32_t num_unicast_ciphers;
    uint32_t unicast_ciphers[MT_CONNECT_MAX_ALGOS];    /* DOT11_CIPHER_ALGORITHM */
    uint32_t num_multicast_ciphers;
    uint32_t multicast_ciphers[MT_CONNECT_MAX_ALGOS];
    bool mfp_enabled;
    bool exclude_unencrypted;
    bool hidden_network;
    uint16_t extra_ies_len;
    uint8_t extra_ies[MT_MLME_MAX_EXTRA_IES];
    uint32_t num_candidates;
    mt7921u_connect_candidate_t candidates[MT_CONNECT_MAX_CANDIDATES];
} mt7921u_connect_params_t;

/* Key usage, same values as WDI_CIPHER_KEY_TYPE. */
typedef enum mt_key_type {
    MT_KEY_PAIRWISE = 1,
    MT_KEY_GROUP    = 2,
    MT_KEY_IGTK     = 3,
    MT_KEY_BIGTK    = 4
} mt_key_type_t;

typedef struct mt7921u_cipher_key_params {
    bool has_peer_mac;
    uint8_t peer_mac[6];
    uint8_t cipher_id; /* MT_MCU_CIPHER_* */
    uint8_t key_id;
    uint8_t key_len;
    uint8_t key[32];
    mt_key_type_t key_type;
    uint32_t direction; /* WDI_CIPHER_KEY_DIRECTION */
    bool has_rsc;
    uint8_t rsc[6];
    bool is_install; /* true = add, false = delete */
} mt7921u_cipher_key_params_t;

typedef struct mt7921u_ba_event {
    bool is_tx;     /* true: we originate, false: the AP does */
    bool start;     /* false = torn down */
    uint8_t tid;
    uint16_t ssn;
    uint16_t win_size;
} mt7921u_ba_event_t;

/*
 * Outcome of one MLME step: at most one action and at most one frame to transmit (both may be
 * present). About 2.7 KB: keep it in the device context, not on the stack.
 */
typedef struct mt7921u_mlme_event_out {
    mt_mlme_action_t action;
    size_t tx_frame_len;
    bool tx_protected;          /* encrypt with the pairwise key (robust management) */
    uint8_t tx_frame[MT_MLME_MAX_MGMT_FRAME];

    uint32_t assoc_status;      /* WDI_ASSOC_STATUS for failures and disconnects */
    uint16_t status_or_reason;  /* 802.11 status or reason code */
    uint16_t aid;
    bool rx_is_disassoc;
    size_t rx_body_len;         /* body of the frame that caused the action */
    uint8_t rx_body[MT_MLME_MAX_RX_BODY];

    uint32_t sae_indication;    /* WDI_SAE_INDICATION_TYPE */
    mt7921u_ba_event_t ba;
} mt7921u_mlme_event_out_t;

typedef struct mt7921u_sta_mlme {
    mt_mlme_state_t state;
    uint8_t local_mac[6];
    mt7921u_nic_capab_t nic;
    const mt7921u_radio_profile_t *radio; /* may be NULL; the caller keeps it alive */

    /* Attempt in progress or current association */
    uint8_t bssid[6];
    uint8_t ssid_len;
    uint8_t ssid[MT_IEEE80211_MAX_SSID_LEN];
    uint32_t dot11_auth_algo;       /* negotiated DOT11_AUTH_ALGORITHM */
    mt7921u_assoc_profile_t profile;
    mt7921u_ap_caps_t ap;
    int8_t rssi_dbm;
    uint16_t aid;
    bool is_reassoc;
    uint8_t prev_bssid[6];
    bool sae_h2e;

    uint16_t mgmt_seq;
    uint16_t extra_ies_len;
    uint8_t extra_ies[MT_MLME_MAX_EXTRA_IES];

    /* Retransmission */
    uint64_t deadline_ms;           /* 0 = no timer armed */
    uint8_t tries;
    size_t last_frame_len;
    uint8_t last_frame[MT_MLME_MAX_MGMT_FRAME];

    uint16_t last_assoc_req_body_len;
    uint8_t last_assoc_req_body[MT_MLME_MAX_MGMT_FRAME];

    /* Keys: what is installed decides encryption and protected-management rules */
    bool pairwise_key_installed;
    bool group_key_installed;
    uint8_t gtk_key_id;
    uint8_t gtk_cipher_id;
    uint8_t gtk_len;
    uint8_t gtk_key[32];            /* BIP keys are programmed together with the GTK */

    /* SA Query (MFP) */
    bool sa_query_active;
    uint8_t sa_query_tries;
    uint16_t sa_query_id;
    uint64_t sa_query_deadline_ms;

    /* Block-ack sessions */
    uint8_t rx_ba_mask;
    uint8_t tx_ba_mask;
    bool addba_pending;
    uint8_t addba_tid;
    uint8_t addba_token;
    uint64_t addba_deadline_ms;
} mt7921u_sta_mlme_t;

/* Frame builders */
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

/*
 * Station MLME. The machine is single-threaded: the caller serialises all calls (the driver
 * runs them from one PASSIVE_LEVEL worker) and passes a monotonic time in milliseconds.
 */
void mt7921u_mlme_init(
    mt7921u_sta_mlme_t *mlme,
    const uint8_t local_mac[6],
    const mt7921u_nic_capab_t *nic,
    const mt7921u_radio_profile_t *radio
);

/*
 * Complete connect candidates from the scan cache: fill in missing channel or capability
 * information, and when the OS named no BSS, add the cached ones that match the SSID.
 */
void mt7921u_connect_fill_from_cache(
    mt7921u_connect_params_t *params,
    const mt7921u_bss_cache_t *cache
);

/* Negotiate security and PHY with one candidate; MT_ERR_UNSUPPORTED when nothing matches. */
mt_status_t mt7921u_mlme_resolve_profile(
    const mt7921u_connect_params_t *params,
    const mt7921u_connect_candidate_t *cand,
    const mt7921u_nic_capab_t *nic,
    mt7921u_assoc_profile_t *out_profile,
    uint32_t *out_auth_algo
);

/*
 * Start joining one candidate. `current_bssid` is the AP we are moving away from (reassociation)
 * or NULL. Fails without changing state when the candidate does not fit.
 */
mt_status_t mt7921u_mlme_start_connect(
    mt7921u_sta_mlme_t *mlme,
    const mt7921u_connect_params_t *params,
    uint32_t candidate_index,
    const uint8_t *current_bssid,
    uint64_t now_ms,
    mt7921u_mlme_event_out_t *out_evt
);

/* Continue SAE with the values the OS computed. */
mt_status_t mt7921u_mlme_sae_params(
    mt7921u_sta_mlme_t *mlme,
    const mt_wdi_sae_params_req_t *req,
    uint64_t now_ms,
    mt7921u_mlme_event_out_t *out_evt
);

/* `decrypted` tells whether the hardware verified and removed management frame protection. */
mt_status_t mt7921u_mlme_handle_rx_mgmt(
    mt7921u_sta_mlme_t *mlme,
    const uint8_t *frame,
    size_t frame_len,
    bool decrypted,
    uint64_t now_ms,
    mt7921u_mlme_event_out_t *out_evt
);

/* Run expired timers. Call again while it returns an action or a frame. */
mt_status_t mt7921u_mlme_tick(
    mt7921u_sta_mlme_t *mlme,
    uint64_t now_ms,
    mt7921u_mlme_event_out_t *out_evt
);

/* The hardware reported that the AP's beacons stopped. */
void mt7921u_mlme_beacon_loss(mt7921u_sta_mlme_t *mlme, mt7921u_mlme_event_out_t *out_evt);

/* Ask the AP for a TX block-ack session on `tid`. */
mt_status_t mt7921u_mlme_request_tx_ba(
    mt7921u_sta_mlme_t *mlme,
    uint8_t tid,
    uint64_t now_ms,
    mt7921u_mlme_event_out_t *out_evt
);

/* Leave the BSS or abandon the attempt. *out_len is 0 when the AP never heard from us. */
mt_status_t mt7921u_mlme_disconnect(
    mt7921u_sta_mlme_t *mlme,
    uint16_t reason_code,
    bool *out_protected,
    uint8_t *out_deauth_frame,
    size_t out_cap,
    size_t *out_len
);

#endif /* MT7921U_MLME_H */
