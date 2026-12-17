/*
 * SPDX-License-Identifier: BSD-3-Clause
 * AP capability parsing, channel width selection and association elements.
 */

#include "mt7921u/ap_caps.h"
#include "mt7921u/mlme.h"
#include "mt7921u/scan.h"

#include <string.h>

static const uint8_t g_oui_rsn[3] = { 0x00u, 0x0fu, 0xacu };
static const uint8_t g_oui_wmm[4] = { 0x00u, 0x50u, 0xf2u, 0x02u };

const uint8_t *mt7921u_find_element(const uint8_t *ies, size_t len, uint8_t id, uint8_t ext_id, uint8_t *out_len)
{
    size_t pos = 0u;
    if (ies == NULL) {
        return NULL;
    }
    while (pos + 2u <= len) {
        uint8_t eid = ies[pos];
        uint8_t elen = ies[pos + 1u];
        if (pos + 2u + elen > len) {
            return NULL;
        }
        const uint8_t *val = ies + pos + 2u;
        if (eid == id) {
            if (id != MT_WLAN_EID_EXTENSION) {
                *out_len = elen;
                return val;
            }
            if (elen >= 1u && val[0] == ext_id) {
                *out_len = (uint8_t)(elen - 1u);
                return val + 1;
            }
        }
        pos += 2u + (size_t)elen;
    }
    return NULL;
}

/* Returns the suite type for a 00-0F-AC selector, or 0 for a foreign one. */
static uint8_t rsn_suite_type(const uint8_t sel[4])
{
    return (memcmp(sel, g_oui_rsn, 3u) == 0 && sel[3] < 32u) ? sel[3] : 0u;
}

static bool rsn_read_list(const uint8_t *v, size_t len, size_t *pos, uint32_t *mask)
{
    if (*pos + 2u > len) {
        return false;
    }
    size_t n = mt_get_le16(v + *pos);
    *pos += 2u;
    if (n > (len - *pos) / 4u) {
        return false;
    }
    for (size_t i = 0u; i < n; i++) {
        uint8_t type = rsn_suite_type(v + *pos + (i * 4u));
        if (type != 0u) {
            *mask |= MT_RSN_SUITE(type);
        }
    }
    *pos += n * 4u;
    return true;
}

/* Every field after the version is optional and has a default (802.11 9.4.2.24). */
static void parse_rsn(const uint8_t *v, size_t len, mt7921u_ap_caps_t *out)
{
    if (len < 2u || mt_get_le16(v) != 1u) {
        return;
    }
    out->has_rsn = true;
    out->rsn_group_cipher = MT_RSN_CIPHER_CCMP_128;
    out->rsn_pairwise_mask = 0u;
    out->rsn_akm_mask = 0u;

    size_t pos = 2u;
    if (pos + 4u <= len) {
        out->rsn_group_cipher = rsn_suite_type(v + pos);
        pos += 4u;
        if (rsn_read_list(v, len, &pos, &out->rsn_pairwise_mask) &&
            rsn_read_list(v, len, &pos, &out->rsn_akm_mask) &&
            pos + 2u <= len) {
            out->rsn_capab = mt_get_le16(v + pos);
            pos += 2u;
            if (pos + 2u <= len) {
                size_t pmkids = mt_get_le16(v + pos);
                pos += 2u;
                if (pmkids <= (len - pos) / 16u) {
                    pos += pmkids * 16u;
                    if (pos + 4u <= len) {
                        out->rsn_group_mgmt_cipher = rsn_suite_type(v + pos);
                    }
                }
            }
        }
    }
    if (out->rsn_pairwise_mask == 0u) {
        out->rsn_pairwise_mask = MT_RSN_SUITE(MT_RSN_CIPHER_CCMP_128);
    }
    if (out->rsn_akm_mask == 0u) {
        out->rsn_akm_mask = MT_RSN_SUITE(MT_RSN_AKM_8021X);
    }
    if (out->rsn_group_mgmt_cipher == 0u) {
        out->rsn_group_mgmt_cipher = MT_RSN_CIPHER_BIP_CMAC_128;
    }
}

static void parse_wmm(const uint8_t *v, size_t len, mt7921u_ap_caps_t *out)
{
    /* OUI+type (4), subtype, version, QoS info, [reserved, 4 x 4-byte AC records] */
    if (len < 7u) {
        return;
    }
    out->has_wmm = true;
    /* 802.11 default EDCA parameters, replaced when the AP sends a parameter element. */
    static const mt_wmm_ac_t defaults[4] = {
        { 3u, 4u, 10u, false, 0u }, { 7u, 4u, 10u, false, 0u },
        { 2u, 3u, 4u, false, 94u }, { 2u, 2u, 3u, false, 47u }
    };
    memcpy(out->wmm, defaults, sizeof(defaults));
    if (v[4] != 1u || len < 24u) {
        return;
    }
    for (size_t i = 0u; i < 4u; i++) {
        const uint8_t *r = v + 8u + (i * 4u);
        mt_wmm_ac_t *ac = &out->wmm[(r[0] >> 5u) & 0x3u];
        ac->aifsn = r[0] & 0x0fu;
        ac->acm = (r[0] & 0x10u) != 0u;
        ac->ecw_min = r[1] & 0x0fu;
        ac->ecw_max = (uint8_t)(r[1] >> 4u);
        ac->txop_32us = mt_get_le16(r + 2u);
    }
}

static void add_rates(mt7921u_ap_caps_t *out, const uint8_t *v, uint8_t len)
{
    for (uint8_t i = 0u; i < len; i++) {
        uint8_t r = v[i] & 0x7fu;
        /* Values 119..127 are BSS membership selectors (HT PHY, SAE H2E only, ...). */
        if (r == 123u) {
            out->sae_h2e = true;
        }
        if (r == 0u || r >= 119u || out->num_rates >= MT_AP_MAX_RATES) {
            continue;
        }
        out->rates[out->num_rates++] = v[i];
    }
}

static void parse_extension(const uint8_t *v, size_t len, mt7921u_ap_caps_t *out)
{
    if (len < 2u) {
        return;
    }
    const uint8_t *body = v + 1;
    size_t blen = len - 1u;
    if (v[0] == MT_WLAN_EID_EXT_HE_CAPABILITY && blen >= 21u) {
        out->he_cap_len = (uint8_t)((blen < MT_AP_HE_CAP_MAX) ? blen : MT_AP_HE_CAP_MAX);
        memcpy(out->he_cap, body, out->he_cap_len);
    } else if (v[0] == MT_WLAN_EID_EXT_HE_OPERATION && blen >= 6u) {
        out->he_op_len = (uint8_t)((blen < MT_AP_HE_OP_MAX) ? blen : MT_AP_HE_OP_MAX);
        memcpy(out->he_op, body, out->he_op_len);
    } else if (v[0] == MT_WLAN_EID_EXT_HE_6GHZ_CAPAB && blen >= 2u) {
        out->has_he_6ghz_capab = true;
        out->he_6ghz_capab = mt_get_le16(body);
    }
}

mt_status_t mt7921u_parse_ap_caps(const uint8_t *body, size_t body_len, mt7921u_ap_caps_t *out)
{
    if (body == NULL || out == NULL) {
        return MT_ERR_INVALID_ARG;
    }
    memset(out, 0, sizeof(*out));
    if (body_len < MT_IEEE80211_BEACON_FIXED_LEN) {
        return MT_ERR_BAD_FORMAT;
    }
    out->beacon_interval_tu = mt_get_le16(body + 8u);
    out->capability_info = mt_get_le16(body + 10u);

    size_t pos = MT_IEEE80211_BEACON_FIXED_LEN;
    while (pos + 2u <= body_len) {
        uint8_t id = body[pos];
        uint8_t len = body[pos + 1u];
        const uint8_t *v = body + pos + 2u;
        if (pos + 2u + len > body_len) {
            break; /* trailing garbage: keep what was read */
        }
        switch (id) {
        case MT_WLAN_EID_SUPP_RATES:
        case MT_WLAN_EID_EXT_SUPP_RATES:
            add_rates(out, v, len);
            break;
        case MT_WLAN_EID_TIM:
            if (len >= 2u) {
                out->dtim_period = v[1];
            }
            break;
        case MT_WLAN_EID_HT_CAPABILITY:
            if (len >= 26u) {
                out->has_ht_cap = true;
                memcpy(out->ht_cap, v, 26u);
            }
            break;
        case MT_WLAN_EID_HT_OPERATION:
            if (len >= 22u) {
                out->has_ht_op = true;
                memcpy(out->ht_op, v, 22u);
            }
            break;
        case MT_WLAN_EID_VHT_CAPABILITY:
            if (len >= 12u) {
                out->has_vht_cap = true;
                memcpy(out->vht_cap, v, 12u);
            }
            break;
        case MT_WLAN_EID_VHT_OPERATION:
            if (len >= 5u) {
                out->has_vht_op = true;
                memcpy(out->vht_op, v, 5u);
            }
            break;
        case MT_WLAN_EID_RSN:
            parse_rsn(v, len, out);
            break;
        case MT_WLAN_EID_RSNX:
            if (len >= 1u) {
                out->has_rsnx = true;
                if ((v[0] & MT_BIT(5)) != 0u) {
                    out->sae_h2e = true;
                }
            }
            break;
        case MT_WLAN_EID_VENDOR:
            if (len >= 4u && memcmp(v, g_oui_wmm, 4u) == 0) {
                parse_wmm(v, len, out);
            }
            break;
        case MT_WLAN_EID_EXTENSION:
            parse_extension(v, len, out);
            break;
        default:
            break;
        }
        pos += 2u + (size_t)len;
    }
    out->valid = true;
    return MT_OK;
}

/* ------------------------------------------------------------------ */
/* Channel width                                                       */
/* ------------------------------------------------------------------ */

static uint8_t nic_max_bw(const mt7921u_nic_capab_t *nic)
{
    /* Unknown (0) means a firmware that did not report it: every MT7921 does 80 MHz. */
    if (nic->max_bw == 0u || nic->max_bw == MT_CMD_CBW_80MHZ) {
        return MT_CMD_CBW_80MHZ;
    }
    return (nic->max_bw >= MT_CMD_CBW_160MHZ) ? (uint8_t)MT_CMD_CBW_160MHZ : nic->max_bw;
}

/* Does `primary` lie inside the block of `bw` centred on `center`? */
static bool center_contains(uint8_t center, uint8_t bw, uint8_t primary)
{
    static const uint8_t half[4] = { 0u, 2u, 6u, 14u };
    int d = (int)center - (int)primary;
    int h = half[bw];
    if (d < 0) {
        d = -d;
    }
    return d <= h && ((h - d) % 4) == 0;
}

static void set_width(mt7921u_chandef_t *c, uint8_t bw, uint8_t center)
{
    if (center != 0u && center_contains(center, bw, c->primary_ch)) {
        c->bw = bw;
        c->center_ch = center;
    }
}

void mt7921u_select_chandef(
    const mt7921u_ap_caps_t *ap,
    const mt7921u_nic_capab_t *nic,
    mt_band_id_t band,
    uint8_t primary_ch,
    mt7921u_chandef_t *out
)
{
    memset(out, 0, sizeof(*out));
    out->band = band;
    out->primary_ch = primary_ch;
    out->center_ch = primary_ch;
    out->bw = MT_CMD_CBW_20MHZ;

    /* 2.4 GHz stays at 20 MHz: 40 MHz there needs 20/40 coexistence reporting. */
    if (!ap->valid || band == MT_BAND_2GHZ) {
        return;
    }
    uint8_t max_bw = nic_max_bw(nic);

    if (band == MT_BAND_6GHZ) {
        /* HE operation: params(3) colour(1) MCS(2) [VHT op 3] [co-hosted 1] 6 GHz op(5) */
        if (!nic->has_he || ap->he_op_len < 6u) {
            return;
        }
        uint32_t params = (uint32_t)ap->he_op[0] | ((uint32_t)ap->he_op[1] << 8) | ((uint32_t)ap->he_op[2] << 16);
        size_t pos = 6u;
        if ((params & MT_BIT(14)) != 0u) {
            pos += 3u;
        }
        if ((params & MT_BIT(15)) != 0u) {
            pos += 1u;
        }
        if ((params & MT_BIT(17)) == 0u || pos + 5u > ap->he_op_len) {
            return;
        }
        uint8_t width = ap->he_op[pos + 1u] & 0x3u;
        uint8_t seg0 = ap->he_op[pos + 2u];
        uint8_t seg1 = ap->he_op[pos + 3u];
        if (width == MT_CMD_CBW_160MHZ) {
            if (max_bw >= MT_CMD_CBW_160MHZ) {
                set_width(out, MT_CMD_CBW_160MHZ, seg1);
            }
            if (out->bw == MT_CMD_CBW_20MHZ) {
                set_width(out, MT_CMD_CBW_80MHZ, seg0);
            }
        } else if (width <= max_bw && width != MT_CMD_CBW_20MHZ) {
            set_width(out, width, seg0);
        }
        return;
    }

    if (!nic->has_ht || !ap->has_ht_cap || !ap->has_ht_op) {
        return;
    }
    uint8_t sco = ap->ht_op[1] & 0x3u; /* secondary channel: 1 = above, 3 = below */
    if ((ap->ht_op[1] & MT_BIT(2)) != 0u && max_bw >= MT_CMD_CBW_40MHZ) {
        if (sco == 1u && primary_ch <= 251u) {
            set_width(out, MT_CMD_CBW_40MHZ, (uint8_t)(primary_ch + 2u));
        } else if (sco == 3u && primary_ch > 2u) {
            set_width(out, MT_CMD_CBW_40MHZ, (uint8_t)(primary_ch - 2u));
        }
    }
    if (out->bw != MT_CMD_CBW_40MHZ || !nic->has_vht || !ap->has_vht_cap || !ap->has_vht_op ||
        ap->vht_op[0] == 0u || max_bw < MT_CMD_CBW_80MHZ) {
        return;
    }
    uint8_t seg0 = ap->vht_op[1];
    uint8_t seg1 = ap->vht_op[2];
    set_width(out, MT_CMD_CBW_80MHZ, seg0);
    if (max_bw >= MT_CMD_CBW_160MHZ) {
        if (ap->vht_op[0] == 2u) {
            set_width(out, MT_CMD_CBW_160MHZ, seg0);
        } else if (seg1 != 0u && (seg1 == seg0 + 8u || seg0 == seg1 + 8u)) {
            set_width(out, MT_CMD_CBW_160MHZ, seg1);
        }
    }
}

/* ------------------------------------------------------------------ */
/* Our own elements                                                    */
/* ------------------------------------------------------------------ */

static uint8_t own_nss(const mt7921u_nic_capab_t *nic)
{
    return (nic->nss == 1u) ? 1u : 2u;
}

void mt7921u_build_own_ht_cap(const mt7921u_nic_capab_t *nic, mt_band_id_t band, uint8_t out[26])
{
    memset(out, 0, 26u);
    uint32_t info = (3u << 2) | MT_BIT(5) | MT_BIT(11); /* SM PS disabled, SGI20, max A-MSDU */
    if (band != MT_BAND_2GHZ) {
        info |= MT_BIT(1) | MT_BIT(6); /* 40 MHz, SGI40 */
    }
    if (nic->rx_ldpc) {
        info |= MT_BIT(0);
    }
    if (nic->tx_stbc && own_nss(nic) > 1u) {
        info |= MT_BIT(7);
    }
    if (nic->rx_stbc) {
        info |= MT_BIT(8);
    }
    mt_put_le16(out, (uint16_t)info);
    out[2] = 3u | (5u << 2); /* 64 KB A-MPDU, 4 us spacing */
    for (uint8_t i = 0u; i < own_nss(nic); i++) {
        out[3u + i] = 0xffu;
    }
    out[15] = 1u; /* TX MCS set defined, equal to RX */
}

void mt7921u_build_own_vht_cap(const mt7921u_nic_capab_t *nic, uint8_t out[12])
{
    uint32_t cap = 2u                                  /* 11454-byte MPDU */
        | MT_BIT(5)                                    /* SGI80 */
        | MT_BIT(12) | (3u << 13) | MT_BIT(20)         /* SU/MU beamformee, 4 STS */
        | (7u << 23);                                  /* A-MPDU exponent */
    if (nic_max_bw(nic) >= MT_CMD_CBW_160MHZ) {
        cap |= MT_BIT(2) | MT_BIT(6);
    }
    if (nic->rx_ldpc) {
        cap |= MT_BIT(4);
    }
    if (nic->tx_stbc && own_nss(nic) > 1u) {
        cap |= MT_BIT(7);
    }
    if (nic->rx_stbc) {
        cap |= MT_BIT(8);
    }
    mt_put_le32(out, cap);
    uint16_t map = (own_nss(nic) > 1u) ? 0xfffau : 0xfffeu; /* MCS 0-9 per stream */
    mt_put_le16(out + 4u, map);
    mt_put_le16(out + 6u, 0u);
    mt_put_le16(out + 8u, map);
    mt_put_le16(out + 10u, 0u);
}

size_t mt7921u_build_own_he_cap(const mt7921u_nic_capab_t *nic, mt_band_id_t band, uint8_t out[MT_AP_HE_CAP_MAX])
{
    const bool wide160 = (band != MT_BAND_2GHZ) && nic_max_bw(nic) >= MT_CMD_CBW_160MHZ;
    memset(out, 0, MT_AP_HE_CAP_MAX);

    uint8_t *mac = out;
    mac[0] = 0x01u;          /* HTC-HE */
    mac[1] = 0x08u;          /* 16 us trigger frame padding */
    mac[3] = 0x02u | 0x18u;  /* OM control, A-MPDU exponent extension 3 */
    mac[4] = 0x40u;          /* A-MSDU in A-MPDU */

    uint8_t *phy = out + 6u;
    phy[0] = (band == MT_BAND_2GHZ) ? 0x20u : (0x04u | 0x40u);
    phy[1] = 0x20u | 0x10u | 0x40u;
    phy[2] = 0x02u | 0x04u | 0x08u | 0x40u | 0x80u;
    phy[3] = 0x02u | 0x10u;
    phy[4] = 0x01u | 0x0cu;
    phy[5] = 0x40u | 0x80u;
    phy[6] = 0x01u | 0x02u | 0x10u | 0x20u | 0x80u;
    phy[7] = 0x02u | 0x04u;
    phy[8] = 0x40u | ((band == MT_BAND_2GHZ) ? 0x02u : 0x00u);
    phy[9] = 0x3fu;
    if (wide160) {
        phy[0] |= 0x08u;
        phy[4] |= 0x60u;
        phy[8] |= 0x04u | 0x08u;
    }

    uint16_t map = (own_nss(nic) > 1u) ? 0xfffau : 0xfffeu; /* MCS 0-11 per stream */
    size_t n = 17u;
    mt_put_le16(out + n, map); n += 2u;
    mt_put_le16(out + n, map); n += 2u;
    if (wide160) {
        mt_put_le16(out + n, map); n += 2u;
        mt_put_le16(out + n, map); n += 2u;
    }

    /*
     * PPE thresholds: NSS-1 (3 bits), RU index bitmask (4 bits), then one PPET16/PPET8 pair of
     * 3-bit values per stream and RU size. PPET16 = 0 and PPET8 = 7 ask for 16 us of padding
     * at every constellation.
     */
    const uint32_t num_ru = (band == MT_BAND_2GHZ) ? 2u : 4u;
    uint8_t *t = out + n;
    t[0] = (uint8_t)((own_nss(nic) - 1u) | (((1u << num_ru) - 1u) << 3));
    size_t bits = 7u + ((size_t)own_nss(nic) * num_ru * 6u);
    size_t bytes = (bits + 7u) / 8u;
    for (size_t i = 7u; i < bits; i++) {
        if ((((i - 7u) / 3u) % 2u) == 1u) {
            t[i / 8u] |= (uint8_t)(1u << (i % 8u));
        }
    }
    return n + bytes;
}

/* ------------------------------------------------------------------ */
/* Association request elements                                        */
/* ------------------------------------------------------------------ */

typedef struct ie_writer {
    uint8_t *buf;
    size_t cap;
    size_t pos;
} ie_writer_t;

static mt_status_t put_ie(ie_writer_t *w, uint8_t id, const uint8_t *v, size_t len)
{
    if (len > 255u) {
        return MT_ERR_INVALID_ARG;
    }
    if (w->pos + 2u + len > w->cap) {
        return MT_ERR_BUFFER_TOO_SMALL;
    }
    w->buf[w->pos] = id;
    w->buf[w->pos + 1u] = (uint8_t)len;
    if (len > 0u) {
        memcpy(w->buf + w->pos + 2u, v, len);
    }
    w->pos += 2u + len;
    return MT_OK;
}

static mt_status_t put_ext_ie(ie_writer_t *w, uint8_t ext_id, const uint8_t *v, size_t len)
{
    uint8_t tmp[1u + MT_AP_HE_CAP_MAX];
    if (len > MT_AP_HE_CAP_MAX) {
        return MT_ERR_INVALID_ARG;
    }
    tmp[0] = ext_id;
    memcpy(tmp + 1, v, len);
    return put_ie(w, MT_WLAN_EID_EXTENSION, tmp, len + 1u);
}

static bool has_ie(const uint8_t *ies, size_t len, uint8_t id, uint8_t ext)
{
    uint8_t l;
    return mt7921u_find_element(ies, len, id, ext, &l) != NULL;
}

static void put_suite(uint8_t *p, uint8_t type)
{
    memcpy(p, g_oui_rsn, 3u);
    p[3] = type;
}

mt_status_t mt7921u_build_rsn_element(
    const mt7921u_assoc_profile_t *profile,
    const mt7921u_ap_caps_t *ap,
    uint8_t *out_buf,
    size_t out_cap,
    size_t *out_len
)
{
    if (profile == NULL || ap == NULL || out_buf == NULL || out_len == NULL) {
        return MT_ERR_INVALID_ARG;
    }
    *out_len = 0u;
    if (profile->akm == 0u) {
        return MT_OK;
    }

    uint8_t v[64];
    size_t n = 0u;
    memset(v, 0, sizeof(v));
    mt_put_le16(v, 1u); n = 2u;
    put_suite(v + n, profile->group); n += 4u;
    mt_put_le16(v + n, 1u); n += 2u;
    put_suite(v + n, profile->pairwise); n += 4u;
    mt_put_le16(v + n, 1u); n += 2u;
    put_suite(v + n, profile->akm); n += 4u;

    /* PTK/GTK replay counters: 16 each (value 3) as the hardware keeps one per TID. */
    uint32_t capab = (3u << 2) | (3u << 4);
    if (profile->use_mfp) {
        capab |= MT_RSN_CAPAB_MFPC;
        if ((ap->rsn_capab & MT_RSN_CAPAB_MFPR) != 0u || profile->akm == MT_RSN_AKM_SAE) {
            capab |= MT_RSN_CAPAB_MFPR;
        }
    }
    mt_put_le16(v + n, (uint16_t)capab); n += 2u;
    if (profile->has_pmkid || profile->use_mfp) {
        mt_put_le16(v + n, profile->has_pmkid ? 1u : 0u); n += 2u;
        if (profile->has_pmkid) {
            memcpy(v + n, profile->pmkid, 16u); n += 16u;
        }
        if (profile->use_mfp) {
            put_suite(v + n, profile->group_mgmt); n += 4u;
        }
    }

    ie_writer_t w = { out_buf, out_cap, 0u };
    mt_status_t st = put_ie(&w, MT_WLAN_EID_RSN, v, n);
    if (st == MT_OK) {
        *out_len = w.pos;
    }
    return st;
}

/* Rates this radio supports, in 500 kbps units. CCK exists only at 2.4 GHz. */
static const uint8_t g_cck_rates[4] = { 2u, 4u, 11u, 22u };
static const uint8_t g_ofdm_rates[8] = { 12u, 18u, 24u, 36u, 48u, 72u, 96u, 108u };

/* Fill our rate set; a rate is marked basic when the AP lists it as basic. */
static uint8_t own_rates(const mt7921u_ap_caps_t *ap, mt_band_id_t band, uint8_t out[12])
{
    uint8_t n = 0u;
    if (band == MT_BAND_2GHZ) {
        memcpy(out, g_cck_rates, sizeof(g_cck_rates));
        n = 4u;
    }
    memcpy(out + n, g_ofdm_rates, sizeof(g_ofdm_rates));
    n = (uint8_t)(n + 8u);
    for (uint8_t i = 0u; i < n; i++) {
        for (uint8_t j = 0u; j < ap->num_rates; j++) {
            if ((ap->rates[j] & 0x7fu) == out[i]) {
                out[i] = ap->rates[j];
            }
        }
    }
    return n;
}

mt_status_t mt7921u_build_assoc_elements(
    const mt7921u_ap_caps_t *ap,
    const mt7921u_nic_capab_t *nic,
    const mt7921u_assoc_profile_t *profile,
    const uint8_t *extra_ies,
    size_t extra_ies_len,
    uint8_t *out_buf,
    size_t out_cap,
    size_t *out_len
)
{
    if (ap == NULL || nic == NULL || profile == NULL || out_buf == NULL || out_len == NULL) {
        return MT_ERR_INVALID_ARG;
    }
    const mt_band_id_t band = profile->chandef.band;
    ie_writer_t w = { out_buf, out_cap, 0u };

    uint8_t rates[12];
    uint8_t num_rates = own_rates(ap, band, rates);
    uint8_t first = (num_rates > 8u) ? 8u : num_rates;
    mt_status_t st = put_ie(&w, MT_WLAN_EID_SUPP_RATES, rates, first);
    if (st == MT_OK && num_rates > 8u) {
        st = put_ie(&w, MT_WLAN_EID_EXT_SUPP_RATES, rates + 8u, (size_t)num_rates - 8u);
    }

    if (st == MT_OK && !has_ie(extra_ies, extra_ies_len, MT_WLAN_EID_RSN, 0u)) {
        size_t rsn_len = 0u;
        st = mt7921u_build_rsn_element(profile, ap, w.buf + w.pos, w.cap - w.pos, &rsn_len);
        w.pos += rsn_len;
    }
    if (st == MT_OK && profile->use_h2e && !has_ie(extra_ies, extra_ies_len, MT_WLAN_EID_RSNX, 0u)) {
        const uint8_t rsnx = 0x20u; /* SAE hash-to-element */
        st = put_ie(&w, MT_WLAN_EID_RSNX, &rsnx, 1u);
    }
    if (st == MT_OK && profile->use_ht && !has_ie(extra_ies, extra_ies_len, MT_WLAN_EID_HT_CAPABILITY, 0u)) {
        uint8_t ht[26];
        mt7921u_build_own_ht_cap(nic, band, ht);
        st = put_ie(&w, MT_WLAN_EID_HT_CAPABILITY, ht, sizeof(ht));
    }
    if (st == MT_OK && (profile->use_vht || profile->use_he) &&
        !has_ie(extra_ies, extra_ies_len, MT_WLAN_EID_EXT_CAPABILITY, 0u)) {
        uint8_t ext[8];
        memset(ext, 0, sizeof(ext));
        ext[7] = 0x40u; /* operating mode notification */
        st = put_ie(&w, MT_WLAN_EID_EXT_CAPABILITY, ext, sizeof(ext));
    }
    if (st == MT_OK && profile->use_vht && !has_ie(extra_ies, extra_ies_len, MT_WLAN_EID_VHT_CAPABILITY, 0u)) {
        uint8_t vht[12];
        mt7921u_build_own_vht_cap(nic, vht);
        st = put_ie(&w, MT_WLAN_EID_VHT_CAPABILITY, vht, sizeof(vht));
    }
    if (st == MT_OK && profile->use_he &&
        !has_ie(extra_ies, extra_ies_len, MT_WLAN_EID_EXTENSION, MT_WLAN_EID_EXT_HE_CAPABILITY)) {
        uint8_t he[MT_AP_HE_CAP_MAX];
        size_t he_len = mt7921u_build_own_he_cap(nic, band, he);
        st = put_ext_ie(&w, MT_WLAN_EID_EXT_HE_CAPABILITY, he, he_len);
        if (st == MT_OK && band == MT_BAND_6GHZ) {
            /* MPDU start spacing 4 us (5), A-MPDU exponent 7, MPDU length 11454 (2) */
            uint8_t cap6[2];
            mt_put_le16(cap6, (uint16_t)(5u | (7u << 3) | (2u << 6) | (3u << 9)));
            st = put_ext_ie(&w, MT_WLAN_EID_EXT_HE_6GHZ_CAPAB, cap6, sizeof(cap6));
        }
    }

    /* Elements supplied by the OS; mandatory order is only a recommendation for receivers. */
    if (st == MT_OK && extra_ies != NULL && extra_ies_len > 0u) {
        if (w.pos + extra_ies_len > w.cap) {
            st = MT_ERR_BUFFER_TOO_SMALL;
        } else {
            memcpy(w.buf + w.pos, extra_ies, extra_ies_len);
            w.pos += extra_ies_len;
        }
    }
    if (st == MT_OK && profile->use_wmm) {
        const uint8_t wmm[7] = { 0x00u, 0x50u, 0xf2u, 0x02u, 0x00u, 0x01u, 0x00u };
        st = put_ie(&w, MT_WLAN_EID_VENDOR, wmm, sizeof(wmm));
    }
    if (st == MT_OK) {
        *out_len = w.pos;
    }
    return st;
}
