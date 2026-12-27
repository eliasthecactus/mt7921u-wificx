/*
 * SPDX-License-Identifier: BSD-3-Clause
 * Unified MCU commands that describe the BSS and its stations: BSS_INFO, STA_REC (with the
 * nested WTBL entry), hardware keys and block-ack sessions.
 */

#include "mt7921u/mcu.h"
#include "mt7921u/ap_caps.h"
#include "mt7921u/mlme.h"

#include <string.h>

/* TLV writer for `{ le16 tag, le16 len, body }` records. Errors are sticky. */
typedef struct tlv_buf {
    uint8_t *buf;
    size_t cap;
    size_t pos;
    uint16_t count;
    bool overflow;
    uint8_t sink[64]; /* absorbs writes after an overflow */
} tlv_buf_t;

/* Append a zeroed TLV of `len` bytes including its header; returns it, or the sink on overflow. */
static uint8_t *tlv_add(tlv_buf_t *b, uint16_t tag, size_t len)
{
    if (b->overflow || b->pos + len > b->cap || len > sizeof(b->sink)) {
        b->overflow = true;
        return b->sink;
    }
    uint8_t *t = b->buf + b->pos;
    memset(t, 0, len);
    mt_put_le16(t, tag);
    mt_put_le16(t + 2u, (uint16_t)len);
    b->pos += len;
    b->count++;
    return t;
}

static mt_status_t send_uni(mt7921u_mcu_seq_t *seq_gen, uint32_t id, const uint8_t *body, size_t len, MT_MCU_OUT_PARAMS)
{
    return mt7921u_mcu_build_usb_cmd(seq_gen, MT_MCU_UNI_CMD(id), body, len, out_buf, out_cap, out_len, out_seq, NULL);
}

/* ------------------------------------------------------------------ */
/* BSS_INFO                                                            */
/* ------------------------------------------------------------------ */

static uint8_t phy_mode(const mt7921u_assoc_profile_t *p)
{
    uint32_t m = 0u;
    if (p->chandef.band == MT_BAND_2GHZ) {
        m = MT_PHY_MODE_B | MT_PHY_MODE_G | (p->use_ht ? MT_PHY_MODE_GN : 0u) | (p->use_he ? MT_PHY_MODE_AX_24G : 0u);
    } else {
        m = MT_PHY_MODE_A | (p->use_ht ? MT_PHY_MODE_AN : 0u) | (p->use_vht ? MT_PHY_MODE_AC : 0u) |
            (p->use_he ? MT_PHY_MODE_AX_5G : 0u);
    }
    return (uint8_t)m;
}

/* Capability set in PHY_TYPE_BIT_* form: DSSS 0, ERP 1, OFDM 3, HT 4, VHT 5, HE 6 */
static uint8_t phy_type_bits(const mt7921u_assoc_profile_t *p)
{
    uint32_t m = (p->chandef.band == MT_BAND_2GHZ) ? (MT_BIT(0) | MT_BIT(1)) : MT_BIT(3);
    m |= (p->use_ht ? MT_BIT(4) : 0u) | (p->use_vht ? MT_BIT(5) : 0u) | (p->use_he ? MT_BIT(6) : 0u);
    return (uint8_t)m;
}

static void bss_begin(tlv_buf_t *b, uint8_t *body, size_t cap, uint8_t bss_idx)
{
    memset(body, 0, 4u);
    body[0] = bss_idx;
    b->buf = body;
    b->cap = cap;
    b->pos = 4u;
    b->count = 0u;
    b->overflow = false;
}

static bool link_valid(const mt7921u_link_params_t *link)
{
    return link != NULL && link->ap != NULL && link->profile != NULL && link->nic != NULL;
}

mt_status_t mt7921u_mcu_build_bss_init_cmd(
    mt7921u_mcu_seq_t *seq_gen, uint16_t bmc_wlan_idx, bool enable, MT_MCU_OUT_PARAMS)
{
    uint8_t body[36];
    tlv_buf_t b;
    bss_begin(&b, body, sizeof(body), 0u);

    uint8_t *t = tlv_add(&b, MT_UNI_BSS_INFO_BASIC, 32u);
    t[4] = enable ? 1u : 0u;
    mt_put_le32(t + 8u, MT_CONNECTION_INFRA_STA);
    t[12] = 1u; /* not connected */
    mt_put_le16(t + 20u, bmc_wlan_idx);
    mt_put_le16(t + 26u, bmc_wlan_idx);
    return send_uni(seq_gen, MT_MCU_UNI_CMD_BSS_INFO_UPDATE, body, b.pos, out_buf, out_cap, out_len, out_seq);
}

mt_status_t mt7921u_mcu_build_bss_basic_cmd(
    mt7921u_mcu_seq_t *seq_gen, const mt7921u_link_params_t *link, bool connected, MT_MCU_OUT_PARAMS)
{
    if (link == NULL || (connected && !link_valid(link))) {
        return MT_ERR_INVALID_ARG;
    }
    uint8_t body[64];
    tlv_buf_t b;
    bss_begin(&b, body, sizeof(body), link->bss_idx);

    uint8_t *t = tlv_add(&b, MT_UNI_BSS_INFO_BASIC, 32u);
    t[4] = 1u; /* the BSS entry itself stays active; conn_state below tells the link state */
    t[5] = link->omac_idx;
    t[6] = link->omac_idx;
    t[7] = link->band_idx;
    mt_put_le32(t + 8u, MT_CONNECTION_INFRA_STA);
    t[12] = (uint8_t)(connected ? 0u : 1u); /* conn_state: 0 = connected, 1 = disconnected */
    t[13] = link->wmm_idx;
    memcpy(t + 14u, link->bssid, 6u);
    /* Broadcast TX index and "station" index are both the interface's own entry. */
    mt_put_le16(t + 20u, link->bmc_wlan_idx);
    mt_put_le16(t + 26u, link->bmc_wlan_idx);
    if (link_valid(link)) {
        mt_put_le16(t + 22u, (link->ap->beacon_interval_tu != 0u) ? link->ap->beacon_interval_tu : 100u);
        t[24] = (link->ap->dtim_period != 0u) ? link->ap->dtim_period : 1u;
        t[25] = phy_mode(link->profile);
        mt_put_le16(t + 28u, phy_type_bits(link->profile));
        if (link->profile->chandef.band == MT_BAND_6GHZ && link->profile->use_he) {
            t[30] = (uint8_t)MT_PHY_MODE_EXT_AX_6G;
        }
    }

    uint8_t *q = tlv_add(&b, MT_UNI_BSS_INFO_QBSS, 8u);
    q[4] = (connected && link->profile->use_wmm) ? 1u : 0u;
    return send_uni(seq_gen, MT_MCU_UNI_CMD_BSS_INFO_UPDATE, body, b.pos, out_buf, out_cap, out_len, out_seq);
}

mt_status_t mt7921u_mcu_build_bss_he_cmd(
    mt7921u_mcu_seq_t *seq_gen, const mt7921u_link_params_t *link, MT_MCU_OUT_PARAMS)
{
    if (!link_valid(link)) {
        return MT_ERR_INVALID_ARG;
    }
    if (!link->profile->use_he || link->ap->he_op_len < 4u) {
        return MT_ERR_UNSUPPORTED;
    }
    uint8_t body[32];
    tlv_buf_t b;
    bss_begin(&b, body, sizeof(body), link->bss_idx);

    /* HE operation parameters: default PE duration bits 2:0, TXOP RTS threshold bits 13:4 */
    const uint8_t *op = link->ap->he_op;
    const uint16_t params = mt_get_le16(op);
    const uint8_t pe = (uint8_t)(params & 0x7u);
    const uint16_t rts = (uint16_t)((params >> 4u) & 0x3ffu);

    uint8_t *t = tlv_add(&b, MT_UNI_BSS_INFO_HE_BASIC, 16u);
    mt_put_le16(t + 4u, (rts != 0u) ? rts : 1023u);
    t[6] = (pe != 0u) ? pe : 4u;
    uint8_t he[MT_AP_HE_CAP_MAX];
    const size_t he_len = mt7921u_build_own_he_cap(link->nic, link->profile->chandef.band, he);
    memcpy(t + 8u, he + 19u, 2u); /* TX MCS map, 80 MHz */
    if ((he[6] & 0x08u) != 0u && he_len >= 25u) {
        memcpy(t + 10u, he + 23u, 2u); /* TX MCS map, 160 MHz */
    }

    uint8_t *c = tlv_add(&b, MT_UNI_BSS_INFO_BSS_COLOR, 8u);
    c[4] = ((op[3] & 0x80u) == 0u) ? 1u : 0u; /* bit 7: colour disabled */
    c[5] = op[3] & 0x3fu;
    return send_uni(seq_gen, MT_MCU_UNI_CMD_BSS_INFO_UPDATE, body, b.pos, out_buf, out_cap, out_len, out_seq);
}

mt_status_t mt7921u_mcu_build_bss_rlm_cmd(
    mt7921u_mcu_seq_t *seq_gen, const mt7921u_link_params_t *link, MT_MCU_OUT_PARAMS)
{
    if (!link_valid(link)) {
        return MT_ERR_INVALID_ARG;
    }
    const mt7921u_chandef_t *c = &link->profile->chandef;
    const uint8_t nss = (link->nic->nss == 1u) ? 1u : 2u;
    uint8_t body[24];
    tlv_buf_t b;
    bss_begin(&b, body, sizeof(body), link->bss_idx);

    uint8_t *t = tlv_add(&b, MT_UNI_BSS_INFO_RLM, 16u);
    t[4] = c->primary_ch;
    t[5] = c->center_ch;
    t[7] = c->bw;
    t[8] = nss;                           /* TX: stream count */
    t[9] = (uint8_t)((1u << nss) - 1u);   /* RX: antenna mask */
    t[10] = 1u;                           /* short slot time */
    t[11] = (c->bw == MT_CMD_CBW_20MHZ) ? 0u : 4u; /* HT operation: any channel width */
    if (c->bw != MT_CMD_CBW_20MHZ) {
        /*
         * Secondary channel above (1) or below (3). Primaries are grouped in 40 MHz pairs, so
         * the position inside the block decides, not the distance to its centre.
         */
        static const int half[4] = { 0, 2, 6, 14 };
        const int index = ((int)c->primary_ch - ((int)c->center_ch - half[c->bw & 3u])) / 4;
        t[12] = ((index & 1) == 0) ? 1u : 3u;
    }
    t[13] = (c->band == MT_BAND_6GHZ) ? 3u : (uint8_t)c->band;
    return send_uni(seq_gen, MT_MCU_UNI_CMD_BSS_INFO_UPDATE, body, b.pos, out_buf, out_cap, out_len, out_seq);
}

mt_status_t mt7921u_mcu_build_bss_bcnft_cmd(
    mt7921u_mcu_seq_t *seq_gen, const mt7921u_link_params_t *link, MT_MCU_OUT_PARAMS)
{
    if (!link_valid(link)) {
        return MT_ERR_INVALID_ARG;
    }
    uint8_t body[16];
    tlv_buf_t b;
    bss_begin(&b, body, sizeof(body), link->bss_idx);
    uint8_t *t = tlv_add(&b, MT_UNI_BSS_INFO_BCNFT, 8u);
    mt_put_le16(t + 4u, (link->ap->beacon_interval_tu != 0u) ? link->ap->beacon_interval_tu : 100u);
    t[6] = (link->ap->dtim_period != 0u) ? link->ap->dtim_period : 1u;
    return send_uni(seq_gen, MT_MCU_UNI_CMD_BSS_INFO_UPDATE, body, b.pos, out_buf, out_cap, out_len, out_seq);
}

/* ------------------------------------------------------------------ */
/* STA_REC                                                             */
/* ------------------------------------------------------------------ */

static void sta_begin(tlv_buf_t *b, uint8_t *body, size_t cap, uint8_t bss_idx, uint16_t wlan_idx, uint8_t muar_idx)
{
    memset(body, 0, 8u);
    body[0] = bss_idx;
    body[1] = (uint8_t)(wlan_idx & 0xffu);
    body[4] = 1u; /* TLVs are appended */
    body[5] = muar_idx;
    body[6] = (uint8_t)(wlan_idx >> 8u);
    b->buf = body;
    b->cap = cap;
    b->pos = 8u;
    b->count = 0u;
    b->overflow = false;
}

/* Start the nested WTBL request; the caller appends TLVs to `nested` and calls wtbl_end. */
static size_t wtbl_begin(tlv_buf_t *b, tlv_buf_t *nested, uint16_t wlan_idx, uint8_t operation)
{
    const size_t start = b->pos;
    uint8_t *t = tlv_add(b, MT_STA_REC_WTBL, 12u);
    t[4] = (uint8_t)(wlan_idx & 0xffu);
    t[5] = operation;
    t[8] = (uint8_t)(wlan_idx >> 8u);
    *nested = *b;
    nested->count = 0u;
    return start;
}

static void wtbl_end(tlv_buf_t *b, const tlv_buf_t *nested, size_t start)
{
    b->overflow = b->overflow || nested->overflow;
    if (!b->overflow) {
        b->pos = nested->pos;
        mt_put_le16(b->buf + start + 2u, (uint16_t)(b->pos - start));
        mt_put_le16(b->buf + start + 6u, nested->count);
    }
}

static mt_status_t sta_send(mt7921u_mcu_seq_t *seq_gen, tlv_buf_t *b, MT_MCU_OUT_PARAMS)
{
    if (b->overflow) {
        return MT_ERR_BUFFER_TOO_SMALL;
    }
    mt_put_le16(b->buf + 2u, b->count);
    return send_uni(seq_gen, MT_MCU_UNI_CMD_STA_REC_UPDATE, b->buf, b->pos, out_buf, out_cap, out_len, out_seq);
}

static void sta_basic(tlv_buf_t *b, uint32_t conn_type, bool enable, bool newly, bool qos, uint16_t aid, const uint8_t mac[6])
{
    uint8_t *t = tlv_add(b, MT_STA_REC_BASIC, 20u);
    mt_put_le32(t + 4u, conn_type);
    t[8] = enable ? (uint8_t)MT_CONN_STATE_PORT_SECURE : (uint8_t)MT_CONN_STATE_DISCONNECT;
    t[9] = qos ? 1u : 0u;
    mt_put_le16(t + 10u, aid);
    memcpy(t + 12u, mac, 6u);
    mt_put_le16(t + 18u, (uint16_t)(MT_BIT(0) | (newly ? MT_BIT(1) : 0u)));
}

/*
 * Bitmaps over the hardware rate table: at 2.4 GHz bits 0-3 are CCK and 4-11 OFDM, elsewhere
 * bits 0-7 are OFDM.
 */
static void rate_masks(const mt7921u_ap_caps_t *ap, mt_band_id_t band, uint16_t *supported, uint16_t *basic)
{
    static const uint8_t table[12] = { 2u, 4u, 11u, 22u, 12u, 18u, 24u, 36u, 48u, 72u, 96u, 108u };
    const uint32_t skip = (band == MT_BAND_2GHZ) ? 0u : 4u;
    uint32_t s = 0u;
    uint32_t bmask = 0u;
    for (uint32_t i = 0u; i < ap->num_rates; i++) {
        for (uint32_t r = skip; r < MT_ARRAY_SIZE(table); r++) {
            if ((ap->rates[i] & 0x7fu) == table[r]) {
                s |= MT_BIT(r - skip);
                if ((ap->rates[i] & 0x80u) != 0u) {
                    bmask |= MT_BIT(r - skip);
                }
            }
        }
    }
    if (s == 0u) {
        s = (band == MT_BAND_2GHZ) ? 0x0fffu : 0x00ffu; /* an AP without a rate element: assume all */
    }
    *supported = (uint16_t)s;
    *basic = (uint16_t)bmask;
}

static uint32_t he_cap_bits(const uint8_t *mac, const uint8_t *phy)
{
    static const struct {
        uint8_t is_phy;
        uint8_t byte;
        uint8_t mask;
        uint8_t bit;
    } map[] = {
        { 0u, 0u, 0x01u, 0u },  { 0u, 4u, 0x04u, 1u },  { 0u, 2u, 0x08u, 2u },  { 0u, 3u, 0x02u, 3u },
        { 0u, 4u, 0x40u, 4u },  { 1u, 1u, 0x20u, 6u },  { 1u, 9u, 0x02u, 7u },  { 1u, 6u, 0x20u, 8u },
        { 1u, 2u, 0x04u, 9u },  { 1u, 2u, 0x08u, 10u }, { 1u, 7u, 0x40u, 11u }, { 1u, 7u, 0x80u, 12u },
        { 1u, 1u, 0x40u, 13u }, { 1u, 7u, 0x04u, 14u }, { 1u, 8u, 0x10u, 15u }, { 1u, 8u, 0x01u, 16u },
        { 1u, 2u, 0x02u, 17u }, { 1u, 0u, 0x60u, 18u }, { 1u, 9u, 0x04u, 19u }, { 1u, 9u, 0x08u, 20u }
    };
    uint32_t cap = 0u;
    for (size_t i = 0u; i < MT_ARRAY_SIZE(map); i++) {
        const uint8_t v = (map[i].is_phy != 0u) ? phy[map[i].byte] : mac[map[i].byte];
        if ((v & map[i].mask) != 0u) {
            cap |= MT_BIT(map[i].bit);
        }
    }
    return cap;
}

static void sta_he(tlv_buf_t *b, const mt7921u_link_params_t *link, uint8_t state)
{
    const uint8_t *cap = link->ap->he_cap; /* MAC (6), PHY (11), RX/TX MCS maps */
    const uint8_t *mac = cap;
    const uint8_t *phy = cap + 6u;
    const bool bw160 = link->profile->chandef.bw == MT_CMD_CBW_160MHZ && link->ap->he_cap_len >= 25u;

    uint8_t *t = tlv_add(b, MT_STA_REC_HE, 28u);
    mt_put_le32(t + 4u, he_cap_bits(mac, phy));
    t[8] = (uint8_t)((mac[1] >> 2u) & 0x3u);
    t[9] = (uint8_t)((mac[3] >> 3u) & 0x3u);
    t[10] = (uint8_t)((phy[0] >> 1u) & 0x7fu);
    t[11] = (uint8_t)((phy[1] >> 4u) & 0x1u);
    t[12] = phy[3] & 0x3u;
    t[13] = (uint8_t)((phy[3] >> 2u) & 0x1u);
    t[14] = (uint8_t)((phy[3] >> 3u) & 0x3u);
    t[15] = (uint8_t)((phy[3] >> 5u) & 0x1u);
    t[16] = (uint8_t)(phy[8] >> 6u);
    t[17] = phy[1] & 0x0fu;
    t[18] = 2u; /* 16 us packet extension */
    memcpy(t + 20u, cap + 17u, 2u);
    if (bw160) {
        memcpy(t + 22u, cap + 21u, 2u);
    }

    uint8_t *v = tlv_add(b, MT_STA_REC_HE_V2, 28u);
    memcpy(v + 4u, mac, 6u);
    memcpy(v + 10u, phy, 11u);
    v[21] = 2u;
    memcpy(v + 22u, cap + 17u, 2u);
    if (bw160) {
        memcpy(v + 24u, cap + 21u, 2u);
    }

    if (link->profile->chandef.band == MT_BAND_6GHZ && state == MT_STA_STATE_ASSOC) {
        uint8_t *g = tlv_add(b, MT_STA_REC_HE_6G, 8u);
        mt_put_le16(g + 4u, link->ap->he_6ghz_capab);
    }
}

mt_status_t mt7921u_mcu_build_sta_rec_cmd(
    mt7921u_mcu_seq_t *seq_gen, const mt7921u_link_params_t *link, bool enable, bool newly, uint8_t state,
    MT_MCU_OUT_PARAMS)
{
    if (link == NULL || (enable && !link_valid(link))) {
        return MT_ERR_INVALID_ARG;
    }
    uint8_t body[400];
    tlv_buf_t b;
    sta_begin(&b, body, sizeof(body), link->bss_idx, link->sta_wlan_idx, link->omac_idx);
    sta_basic(&b, MT_CONNECTION_INFRA_AP, enable, newly, enable && link->profile->use_wmm, link->aid, link->bssid);

    tlv_buf_t n;
    if (!enable) {
        size_t start = wtbl_begin(&b, &n, link->sta_wlan_idx, MT_WTBL_RESET_AND_SET);
        wtbl_end(&b, &n, start);
        return sta_send(seq_gen, &b, out_buf, out_cap, out_len, out_seq);
    }

    const mt7921u_ap_caps_t *ap = link->ap;
    const mt7921u_assoc_profile_t *p = link->profile;
    const uint16_t ht_info = mt_get_le16(ap->ht_cap);
    const uint32_t vht_info = mt_get_le32(ap->vht_cap);
    const bool he6 = p->use_he && p->chandef.band == MT_BAND_6GHZ;

    if (p->use_ht) {
        uint8_t *t = tlv_add(&b, MT_STA_REC_HT, 8u);
        mt_put_le16(t + 4u, ht_info);
    }
    if (p->use_vht) {
        uint8_t *t = tlv_add(&b, MT_STA_REC_VHT, 16u);
        mt_put_le32(t + 4u, vht_info);
        memcpy(t + 8u, ap->vht_cap + 4u, 2u);  /* RX MCS map */
        memcpy(t + 10u, ap->vht_cap + 8u, 2u); /* TX MCS map */
    }
    if (p->use_ht || p->use_he) {
        const uint32_t mpdu = he6 ? ((uint32_t)(ap->he_6ghz_capab >> 6u) & 0x3u) : (p->use_vht ? (vht_info & 0x3u) : 0u);
        uint8_t *t = tlv_add(&b, MT_STA_REC_HW_AMSDU, 8u);
        t[4] = 8u;                         /* MSDUs per A-MSDU */
        t[5] = (mpdu >= 1u) ? 1u : 0u;     /* the AP takes MPDUs of 7991 bytes or more */
        t[6] = 1u;
    }
    if (p->use_he) {
        sta_he(&b, link, state);
    }

    uint16_t supported;
    uint16_t basic;
    rate_masks(ap, p->chandef.band, &supported, &basic);

    uint8_t *phy = tlv_add(&b, MT_STA_REC_PHY, 12u);
    mt_put_le16(phy + 4u, basic);
    phy[6] = phy_type_bits(p);
    phy[7] = p->use_ht ? (ap->ht_cap[2] & 0x1fu) : 0u; /* A-MPDU factor and density as in the element */
    phy[9] = (uint8_t)(220 + (2 * (int)link->rssi_dbm)); /* RCPI */

    uint8_t *ra = tlv_add(&b, MT_STA_REC_RA, 16u);
    const uint32_t legacy = (p->chandef.band == MT_BAND_2GHZ)
        ? (((uint32_t)(supported >> 4u) << 6u) | (supported & 0xfu))
        : ((uint32_t)supported << 6u); /* OFDM in bits 13:6, CCK in bits 3:0 */
    mt_put_le16(ra + 4u, (uint16_t)legacy);
    if (p->use_ht) {
        memcpy(ra + 6u, ap->ht_cap + 3u, (link->nic->nss == 1u) ? 1u : 2u);
    }

    uint8_t *st = tlv_add(&b, MT_STA_REC_STATE, 12u);
    st[8] = state;
    if (p->use_vht) {
        st[9] = (uint8_t)(p->chandef.bw | (uint32_t)(p->nss - 1u) << 4u);
    }

    size_t start = wtbl_begin(&b, &n, link->sta_wlan_idx, MT_WTBL_RESET_AND_SET);
    uint8_t *g = tlv_add(&n, MT_WTBL_GENERIC, 20u);
    memcpy(g + 4u, link->bssid, 6u);
    g[10] = link->omac_idx;
    g[13] = p->use_wmm ? 1u : 0u;
    mt_put_le16(g + 16u, link->aid);
    uint8_t *rx = tlv_add(&n, MT_WTBL_RX, 12u);
    rx[5] = 1u;
    rx[6] = 1u;
    rx[7] = 1u;
    uint8_t *ht = tlv_add(&n, MT_WTBL_HDR_TRANS, 8u);
    ht[4] = 1u; /* to-DS on transmit, translation on receive */
    if (p->use_ht || he6) {
        uint8_t *h = tlv_add(&n, MT_WTBL_HT, 12u);
        uint8_t af = he6 ? (uint8_t)((ap->he_6ghz_capab >> 3u) & 0x7u) : (ap->ht_cap[2] & 0x3u);
        const uint8_t vht_af = p->use_vht ? (uint8_t)((vht_info >> 23u) & 0x7u) : 0u;
        h[4] = 1u;
        h[5] = p->use_ht ? (uint8_t)(ht_info & 0x1u) : 0u;
        h[6] = (vht_af > af) ? vht_af : af;
        h[7] = he6 ? (uint8_t)(ap->he_6ghz_capab & 0x7u) : (uint8_t)((ap->ht_cap[2] >> 2u) & 0x7u);
    }
    if (p->use_vht || he6) {
        uint8_t *v = tlv_add(&n, MT_WTBL_VHT, 12u);
        v[4] = p->use_vht ? (uint8_t)((vht_info >> 4u) & 0x1u) : 0u;
        v[6] = 1u;
    }
    uint8_t *sm = tlv_add(&n, MT_WTBL_SMPS, 8u);
    sm[4] = (p->use_ht && ((ht_info >> 2u) & 0x3u) == 1u) ? 1u : 0u; /* dynamic SM power save */
    wtbl_end(&b, &n, start);
    return sta_send(seq_gen, &b, out_buf, out_cap, out_len, out_seq);
}

mt_status_t mt7921u_mcu_build_bmc_sta_rec_cmd(
    mt7921u_mcu_seq_t *seq_gen, const mt7921u_link_params_t *link, bool enable, MT_MCU_OUT_PARAMS)
{
    if (link == NULL) {
        return MT_ERR_INVALID_ARG;
    }
    uint8_t body[128];
    tlv_buf_t b;
    sta_begin(&b, body, sizeof(body), link->bss_idx, link->bmc_wlan_idx, 0x0eu);

    tlv_buf_t n;
    size_t start = wtbl_begin(&b, &n, link->bmc_wlan_idx, MT_WTBL_RESET_AND_SET);
    if (enable) {
        uint8_t *g = tlv_add(&n, MT_WTBL_GENERIC, 20u);
        memcpy(g + 4u, link->bssid, 6u);
        g[10] = 0x0eu;
        uint8_t *rx = tlv_add(&n, MT_WTBL_RX, 12u);
        rx[5] = 1u;
        rx[6] = 1u;
        rx[7] = 1u;
        uint8_t *ht = tlv_add(&n, MT_WTBL_HDR_TRANS, 8u);
        ht[4] = 1u;
    }
    wtbl_end(&b, &n, start);
    return sta_send(seq_gen, &b, out_buf, out_cap, out_len, out_seq);
}

/* ------------------------------------------------------------------ */
/* Keys and block ack                                                  */
/* ------------------------------------------------------------------ */

static void put_sec_key(uint8_t *k, uint8_t cipher, uint8_t key_id, const uint8_t *key, uint8_t key_len)
{
    k[0] = cipher;
    k[1] = 36u; /* size of this record */
    k[2] = key_id;
    k[3] = key_len;
    memcpy(k + 4u, key, key_len);
}

mt_status_t mt7921u_mcu_build_key_cmd(
    mt7921u_mcu_seq_t *seq_gen, uint8_t bss_idx, uint16_t wlan_idx,
    const mt7921u_cipher_key_params_t *key, const mt7921u_cipher_key_params_t *gtk,
    MT_MCU_OUT_PARAMS)
{
    if (key == NULL) {
        return MT_ERR_INVALID_ARG;
    }
    /* Header 8, TLV header 4, { add, n_cipher, rsv[2] }, then up to two 36-byte key records. */
    uint8_t body[8u + 8u + (2u * 36u)];
    memset(body, 0, sizeof(body));
    body[0] = bss_idx;
    body[1] = (uint8_t)(wlan_idx & 0xffu);
    mt_put_le16(body + 2u, 1u);
    body[4] = 1u;
    body[5] = (key->key_type == MT_KEY_PAIRWISE) ? 0u : 0x0eu;
    body[6] = (uint8_t)(wlan_idx >> 8u);

    uint8_t *t = body + 8u;
    size_t len = 8u;
    mt_put_le16(t, MT_STA_REC_KEY_V2);
    if (!key->is_install) {
        t[4] = 1u; /* 0 = set, 1 = disable */
    } else {
        if (key->cipher_id == MT_MCU_CIPHER_NONE || key->key_len == 0u || key->key_len > 32u) {
            return MT_ERR_INVALID_ARG;
        }
        if (key->cipher_id == MT_MCU_CIPHER_BIP_CMAC_128) {
            if (gtk == NULL || gtk->key_len == 0u || gtk->key_len > 32u) {
                return MT_ERR_INVALID_ARG;
            }
            put_sec_key(t + 8u, gtk->cipher_id, gtk->key_id, gtk->key, gtk->key_len);
            put_sec_key(t + 44u, key->cipher_id, 0u, key->key, key->key_len);
            t[5] = 2u;
            len = 80u;
        } else {
            put_sec_key(t + 8u, key->cipher_id, key->key_id, key->key, key->key_len);
            t[5] = 1u;
            len = 44u;
        }
    }
    mt_put_le16(t + 2u, (uint16_t)len);
    mt_status_t st = send_uni(seq_gen, MT_MCU_UNI_CMD_STA_REC_UPDATE, body, 8u + len, out_buf, out_cap, out_len, out_seq);
    memset(body, 0, sizeof(body));
    return st;
}

mt_status_t mt7921u_mcu_build_wtbl_ba_cmd(mt7921u_mcu_seq_t *seq_gen, const mt7921u_ba_params_t *ba, MT_MCU_OUT_PARAMS)
{
    if (ba == NULL) {
        return MT_ERR_INVALID_ARG;
    }
    uint8_t body[64];
    tlv_buf_t b;
    tlv_buf_t n;
    sta_begin(&b, body, sizeof(body), ba->bss_idx, ba->wlan_idx, 0u);
    size_t start = wtbl_begin(&b, &n, ba->wlan_idx, MT_WTBL_SET);
    uint8_t *t = tlv_add(&n, MT_WTBL_BA, 28u);
    t[4] = ba->tid;
    if (ba->is_tx) {
        t[5] = MT_BA_TYPE_ORIGINATOR;
        mt_put_le16(t + 8u, ba->enable ? ba->ssn : 0u);
        t[10] = ba->enable ? 1u : 0u;
    } else {
        t[5] = MT_BA_TYPE_RECIPIENT;
        memcpy(t + 14u, ba->peer_addr, 6u);
        t[20] = ba->tid;
        t[21] = 0u; /* reset the scoreboard that matches MAC address and TID */
        t[22] = 1u;
    }
    mt_put_le16(t + 12u, ba->enable ? ba->win_size : 0u);
    wtbl_end(&b, &n, start);
    return sta_send(seq_gen, &b, out_buf, out_cap, out_len, out_seq);
}

mt_status_t mt7921u_mcu_build_sta_ba_cmd(mt7921u_mcu_seq_t *seq_gen, const mt7921u_ba_params_t *ba, MT_MCU_OUT_PARAMS)
{
    if (ba == NULL || ba->tid > 7u) {
        return MT_ERR_INVALID_ARG;
    }
    uint8_t body[32];
    tlv_buf_t b;
    sta_begin(&b, body, sizeof(body), ba->bss_idx, ba->wlan_idx, 0u);
    uint8_t *t = tlv_add(&b, MT_STA_REC_BA, 12u);
    t[4] = ba->tid;
    t[5] = ba->is_tx ? (uint8_t)MT_BA_TYPE_ORIGINATOR : (uint8_t)MT_BA_TYPE_RECIPIENT;
    t[6] = ba->amsdu ? 1u : 0u;
    t[7] = (uint8_t)(ba->enable ? MT_BIT(ba->tid) : 0u); /* a bitmap of TIDs, not a flag */
    mt_put_le16(t + 8u, ba->ssn);
    mt_put_le16(t + 10u, ba->win_size);
    return sta_send(seq_gen, &b, out_buf, out_cap, out_len, out_seq);
}
