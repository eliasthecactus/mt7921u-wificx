/*
 * SPDX-License-Identifier: BSD-3-Clause
 * Portable decoding of an access point's capability elements, and construction
 * of the station's own elements (RSN, rates, HT, VHT, HE, WMM) that answer them.
 */

#ifndef MT7921U_AP_CAPS_H
#define MT7921U_AP_CAPS_H

#include "types.h"
#include "radio_caps.h"

/* RSN suite selectors are 00-0F-AC:n; a set is stored as bit n of a 32-bit mask. */
#define MT_RSN_SUITE(n)                  MT_BIT(n)
#define MT_RSN_CIPHER_TKIP               2u
#define MT_RSN_CIPHER_CCMP_128           4u
#define MT_RSN_CIPHER_BIP_CMAC_128       6u
#define MT_RSN_CIPHER_GCMP_128           8u
#define MT_RSN_CIPHER_GCMP_256           9u
#define MT_RSN_CIPHER_CCMP_256           10u
#define MT_RSN_CIPHER_BIP_GMAC_128       11u
#define MT_RSN_CIPHER_BIP_GMAC_256       12u
#define MT_RSN_CIPHER_BIP_CMAC_256       13u

#define MT_RSN_AKM_8021X                 1u
#define MT_RSN_AKM_PSK                   2u
#define MT_RSN_AKM_8021X_SHA256          5u
#define MT_RSN_AKM_PSK_SHA256            6u
#define MT_RSN_AKM_SAE                   8u

#define MT_RSN_CAPAB_MFPR                MT_BIT(6)
#define MT_RSN_CAPAB_MFPC                MT_BIT(7)

#define MT_AP_MAX_RATES                  16u
#define MT_AP_HE_CAP_MAX                 54u
#define MT_AP_HE_OP_MAX                  24u

/* RSNXE / HT / VHT / HE / WMM element IDs (others live in scan.h and mlme.h) */
#define MT_WLAN_EID_TIM                  5u
#define MT_WLAN_EID_HT_CAPABILITY        45u
#define MT_WLAN_EID_EXT_CAPABILITY       127u
#define MT_WLAN_EID_VHT_CAPABILITY       191u
#define MT_WLAN_EID_VENDOR               221u
#define MT_WLAN_EID_RSNX                 244u
#define MT_WLAN_EID_EXT_HE_6GHZ_CAPAB    59u

typedef struct mt_wmm_ac {
    uint8_t aifsn;
    uint8_t ecw_min;
    uint8_t ecw_max;
    bool acm;
    uint16_t txop_32us;
} mt_wmm_ac_t;

/* Access categories in WMM ACI order: 0 = BE, 1 = BK, 2 = VI, 3 = VO. */
typedef struct mt7921u_ap_caps {
    bool valid;
    uint16_t beacon_interval_tu;
    uint16_t capability_info;
    uint8_t dtim_period;

    uint8_t num_rates;
    uint8_t rates[MT_AP_MAX_RATES]; /* units of 500 kbps, bit 7 = basic */

    bool has_rsn;
    uint8_t rsn_group_cipher;
    uint32_t rsn_pairwise_mask;
    uint32_t rsn_akm_mask;
    uint16_t rsn_capab;
    uint8_t rsn_group_mgmt_cipher;

    bool has_rsnx;
    bool sae_h2e;

    bool has_wmm;
    mt_wmm_ac_t wmm[4];

    bool has_ht_cap;
    uint8_t ht_cap[26];
    bool has_ht_op;
    uint8_t ht_op[22];
    bool has_vht_cap;
    uint8_t vht_cap[12];
    bool has_vht_op;
    uint8_t vht_op[5];
    uint8_t he_cap_len; /* 0 = absent; excludes the extension ID */
    uint8_t he_cap[MT_AP_HE_CAP_MAX];
    uint8_t he_op_len;
    uint8_t he_op[MT_AP_HE_OP_MAX];
    bool has_he_6ghz_capab;
    uint16_t he_6ghz_capab;
} mt7921u_ap_caps_t;

/* Operating channel derived from the AP's operation elements. */
typedef struct mt7921u_chandef {
    mt_band_id_t band;
    uint8_t primary_ch;
    uint8_t center_ch;  /* centre of the whole bandwidth */
    uint8_t bw;         /* MT_CMD_CBW_* */
} mt7921u_chandef_t;

/* Parse a beacon/probe-response body: fixed fields (12 bytes) followed by elements. */
mt_status_t mt7921u_parse_ap_caps(const uint8_t *body, size_t body_len, mt7921u_ap_caps_t *out);

/*
 * Pick the widest channel that the AP, this device and `allow_wide` support. Falls back to
 * 20 MHz on the primary channel whenever an operation element is missing or inconsistent.
 */
void mt7921u_select_chandef(
    const mt7921u_ap_caps_t *ap,
    const mt7921u_nic_capab_t *nic,
    mt_band_id_t band,
    uint8_t primary_ch,
    mt7921u_chandef_t *out
);

/* What the station negotiates with one AP. */
typedef struct mt7921u_assoc_profile {
    bool use_ht;
    bool use_vht;
    bool use_he;
    bool use_wmm;
    bool use_mfp;
    uint8_t nss;
    uint8_t akm;          /* MT_RSN_AKM_*, 0 = open network */
    uint8_t pairwise;     /* MT_RSN_CIPHER_*, 0 = none */
    uint8_t group;
    uint8_t group_mgmt;
    bool use_h2e;         /* SAE ran with hash-to-element: advertise RSNXE */
    bool has_pmkid;
    uint8_t pmkid[16];
    mt7921u_chandef_t chandef;
} mt7921u_assoc_profile_t;

/*
 * Build the station's elements for an association request: supported rates, RSN, HT/VHT/HE
 * capabilities and WMM. Elements already present in `extra_ies` are not repeated.
 */
mt_status_t mt7921u_build_assoc_elements(
    const mt7921u_ap_caps_t *ap,
    const mt7921u_nic_capab_t *nic,
    const mt7921u_assoc_profile_t *profile,
    const uint8_t *extra_ies,
    size_t extra_ies_len,
    uint8_t *out_buf,
    size_t out_cap,
    size_t *out_len
);

/* Build only the RSN element for `profile`; *out_len is 0 for an open network. */
mt_status_t mt7921u_build_rsn_element(
    const mt7921u_assoc_profile_t *profile,
    const mt7921u_ap_caps_t *ap,
    uint8_t *out_buf,
    size_t out_cap,
    size_t *out_len
);

/* Our own HT/VHT/HE capability bodies (without ID/length), shared by IEs and STA records. */
void mt7921u_build_own_ht_cap(const mt7921u_nic_capab_t *nic, mt_band_id_t band, uint8_t out[26]);
void mt7921u_build_own_vht_cap(const mt7921u_nic_capab_t *nic, uint8_t out[12]);
size_t mt7921u_build_own_he_cap(const mt7921u_nic_capab_t *nic, mt_band_id_t band, uint8_t out[MT_AP_HE_CAP_MAX]);

/* Find an element by ID (and extension ID when id == 255). Returns NULL when absent. */
const uint8_t *mt7921u_find_element(
    const uint8_t *ies,
    size_t len,
    uint8_t id,
    uint8_t ext_id,
    uint8_t *out_len
);

#endif /* MT7921U_AP_CAPS_H */
