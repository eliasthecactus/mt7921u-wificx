/*
 * SPDX-License-Identifier: BSD-3-Clause
 * 2.4/5/6 GHz channel catalog and MT7921U radio capability builder.
 */

#include "mt7921u/radio_caps.h"

#include <string.h>

static const uint8_t g_5ghz_channels[] = {
    /* UNII-1 */
    36, 40, 44, 48,
    /* UNII-2A (DFS) */
    52, 56, 60, 64,
    /* UNII-2C (DFS) */
    100, 104, 108, 112, 116, 120, 124, 128, 132, 136, 140, 144,
    /* UNII-3 */
    149, 153, 157, 161, 165
};

/* Primary 6 GHz channels (UNII-5..8 20 MHz grid, 59 channels; PSCs are 5, 21, 37, ...) */
static const uint8_t g_6ghz_channels[] = {
    1,   5,   9,  13,  17,  21,  25,  29,  33,  37,  41,  45,  49,  53,  57,
    61,  65,  69,  73,  77,  81,  85,  89,  93,  97, 101, 105, 109, 113, 117,
    121, 125, 129, 133, 137, 141, 145, 149, 153, 157, 161, 165, 169, 173, 177,
    181, 185, 189, 193, 197, 201, 205, 209, 213, 217, 221, 225, 229, 233
};

static bool is_5ghz_dfs_channel(uint8_t ch)
{
    return (ch >= 52u && ch <= 144u);
}

/*
 * Coarse regulatory rules. They are deliberately conservative: wherever active scanning is not
 * clearly allowed the channel stays passive, so the station transmits there only after it heard
 * an access point. Countries that are not listed get the world rules ("00").
 */
typedef struct reg_rule {
    uint8_t last_2g_active;   /* channels above it, up to 13, are passive (0 = not allowed) */
    bool ch_12_13;
    bool ch_144;
    bool unii3;
    bool active_5g;           /* non-DFS 5 GHz channels may be probed */
    uint8_t last_6g;          /* highest 6 GHz channel, 0 = band not allowed */
    uint8_t max_dbm[6];       /* 2.4 GHz, channels 36 to 48, 52 to 64, 100 to 144, from 149, 6 GHz */
} reg_rule_t;

static const reg_rule_t g_reg_world = { 11u, true, true, true, false, 0u, { 20u, 20u, 20u, 20u, 20u, 12u } };
static const reg_rule_t g_reg_etsi = { 13u, true, false, false, true, 93u, { 20u, 23u, 20u, 26u, 13u, 23u } };
static const reg_rule_t g_reg_fcc = { 11u, false, true, true, true, 233u, { 30u, 23u, 23u, 23u, 30u, 12u } };
static const reg_rule_t g_reg_japan = { 13u, true, true, false, true, 93u, { 20u, 23u, 20u, 23u, 13u, 23u } };

static const char g_etsi_countries[] =
    "ATBEBGCHCYCZDEDKEEESFIFRGBGRHRHUIEISITLILTLULVMTNLNOPLPTROSESISK";

static const reg_rule_t *find_rule(const uint8_t alpha2[2])
{
    if (alpha2[0] == 'U' && alpha2[1] == 'S') {
        return &g_reg_fcc;
    }
    if (alpha2[0] == 'J' && alpha2[1] == 'P') {
        return &g_reg_japan;
    }
    for (size_t i = 0u; i + 2u < sizeof(g_etsi_countries); i += 2u) {
        if ((uint8_t)g_etsi_countries[i] == alpha2[0] && (uint8_t)g_etsi_countries[i + 1u] == alpha2[1]) {
            return &g_reg_etsi;
        }
    }
    return NULL;
}

const mt_channel_def_t *mt7921u_find_channel(
    const mt7921u_radio_profile_t *profile,
    mt_band_id_t band,
    uint8_t channel_num
)
{
    for (uint32_t b = 0u; profile != NULL && b < profile->num_bands; b++) {
        const mt_band_profile_t *bp = &profile->bands[b];
        for (uint32_t i = 0u; bp->band_id == band && i < bp->num_channels; i++) {
            if (bp->channels[i].channel_num == channel_num) {
                return &bp->channels[i];
            }
        }
    }
    return NULL;
}

int8_t mt7921u_max_tx_power(const mt7921u_radio_profile_t *profile, mt_band_id_t band, uint8_t channel_num)
{
    const reg_rule_t *rule = (profile != NULL) ? find_rule(profile->alpha2) : NULL;
    if (rule == NULL) {
        rule = &g_reg_world;
    }
    uint32_t range = 0u;
    if (band == MT_BAND_6GHZ) {
        range = 5u;
    } else if (band == MT_BAND_5GHZ) {
        /* 50 is the centre of 36 to 64, where the lower limit counts */
        range = (channel_num < 50u) ? 1u : (channel_num < 100u) ? 2u : (channel_num < 149u) ? 3u : 4u;
    }
    return (int8_t)(2u * rule->max_dbm[range]);
}

uint16_t mt7921u_channel_to_freq_mhz(mt_band_id_t band, uint8_t channel_num)
{
    switch (band) {
    case MT_BAND_2GHZ:
        if (channel_num >= 1u && channel_num <= 13u) {
            return (uint16_t)(2407u + (uint16_t)channel_num * 5u);
        }
        if (channel_num == 14u) {
            return 2484u;
        }
        return 0u;

    case MT_BAND_5GHZ:
        if (channel_num >= 36u && channel_num <= 177u) {
            return (uint16_t)(5000u + (uint16_t)channel_num * 5u);
        }
        return 0u;

    case MT_BAND_6GHZ:
        if (channel_num >= 1u && channel_num <= 233u) {
            return (uint16_t)(5950u + (uint16_t)channel_num * 5u);
        }
        return 0u;

    default:
        return 0u;
    }
}

static void add_phy_if_present(
    mt7921u_radio_profile_t *prof,
    mt_phy_type_t phy_type,
    uint8_t nss,
    bool ldpc,
    bool stbc,
    uint32_t max_mpdu
)
{
    if (prof->num_phys >= MT_MAX_PHYS) {
        return;
    }
    mt_phy_profile_t *p = &prof->phys[prof->num_phys++];
    p->phy_type = phy_type;
    p->max_tx_streams = nss;
    p->max_rx_streams = nss;
    p->ldpc_supported = ldpc;
    p->stbc_supported = stbc;
    p->max_mpdu_bytes = max_mpdu;
}

mt_status_t mt7921u_build_radio_profile(
    const mt7921u_nic_capab_t *nic_cap,
    const uint8_t *alpha2,
    mt7921u_radio_profile_t *out_profile
)
{
    if (nic_cap == NULL || out_profile == NULL) {
        return MT_ERR_INVALID_ARG;
    }

    memset(out_profile, 0, sizeof(*out_profile));

    const reg_rule_t *rule = (alpha2 != NULL) ? find_rule(alpha2) : NULL;
    out_profile->alpha2[0] = (rule != NULL) ? alpha2[0] : (uint8_t)'0';
    out_profile->alpha2[1] = (rule != NULL) ? alpha2[1] : (uint8_t)'0';
    if (rule == NULL) {
        rule = &g_reg_world;
    }
    out_profile->supports_wpa3_sae = true;
    out_profile->supports_mfp = true;
    out_profile->supports_gcmp_256 = nic_cap->has_he;

    uint8_t nss = (nic_cap->nss > 0u && nic_cap->nss <= 4u) ? nic_cap->nss : 2u;
    bool has_2g = nic_cap->has_2ghz || (!nic_cap->has_2ghz && !nic_cap->has_5ghz);
    bool has_5g = nic_cap->has_5ghz;
    bool has_6g = nic_cap->has_6ghz;

    /* 1. Build global PHY list */
    if (has_2g) {
        add_phy_if_present(out_profile, MT_PHY_HRDSSS_B, 1u, false, false, 2304u);
        add_phy_if_present(out_profile, MT_PHY_ERP_G, 1u, false, false, 2304u);
    }
    if (has_5g) {
        add_phy_if_present(out_profile, MT_PHY_OFDM_A, 1u, false, false, 2304u);
    }
    if (nic_cap->has_ht) {
        add_phy_if_present(out_profile, MT_PHY_HT_N, nss, nic_cap->tx_ldpc || nic_cap->rx_ldpc,
                           nic_cap->tx_stbc || nic_cap->rx_stbc, 7935u);
    }
    if (nic_cap->has_vht && has_5g) {
        add_phy_if_present(out_profile, MT_PHY_VHT_AC, nss, nic_cap->tx_ldpc || nic_cap->rx_ldpc,
                           nic_cap->tx_stbc || nic_cap->rx_stbc, 11454u);
    }
    if (nic_cap->has_he) {
        add_phy_if_present(out_profile, MT_PHY_HE_AX, nss, nic_cap->tx_ldpc || nic_cap->rx_ldpc,
                           nic_cap->tx_stbc || nic_cap->rx_stbc, 11454u);
    }

    /* 2. Build 2.4 GHz band */
    if (has_2g) {
        mt_band_profile_t *b = &out_profile->bands[out_profile->num_bands++];
        b->band_id = MT_BAND_2GHZ;
        b->enabled = true;

        for (uint8_t ch = 1u; ch <= (rule->ch_12_13 ? 13u : 11u); ch++) {
            mt_channel_def_t *c = &b->channels[b->num_channels++];
            c->channel_num = ch;
            c->center_freq_mhz = mt7921u_channel_to_freq_mhz(MT_BAND_2GHZ, ch);
            c->dfs_required = false;
            c->passive_only = (ch > rule->last_2g_active);
        }

        b->phy_types[b->num_phy_types++] = MT_PHY_HRDSSS_B;
        b->phy_types[b->num_phy_types++] = MT_PHY_ERP_G;
        if (nic_cap->has_ht) {
            b->phy_types[b->num_phy_types++] = MT_PHY_HT_N;
        }
        if (nic_cap->has_he) {
            b->phy_types[b->num_phy_types++] = MT_PHY_HE_AX;
        }

        b->channel_widths_mhz[b->num_channel_widths_mhz++] = 20u;
    }

    /* 3. Build 5 GHz band */
    if (has_5g) {
        mt_band_profile_t *b = &out_profile->bands[out_profile->num_bands++];
        b->band_id = MT_BAND_5GHZ;
        b->enabled = true;

        for (size_t i = 0; i < MT_ARRAY_SIZE(g_5ghz_channels); i++) {
            uint8_t ch = g_5ghz_channels[i];
            if ((ch == 144u && !rule->ch_144) || (ch >= 149u && !rule->unii3)) {
                continue;
            }
            mt_channel_def_t *c = &b->channels[b->num_channels++];
            c->channel_num = ch;
            c->center_freq_mhz = mt7921u_channel_to_freq_mhz(MT_BAND_5GHZ, ch);
            c->dfs_required = is_5ghz_dfs_channel(ch);
            c->passive_only = c->dfs_required || !rule->active_5g;
        }

        b->phy_types[b->num_phy_types++] = MT_PHY_OFDM_A;
        if (nic_cap->has_ht) {
            b->phy_types[b->num_phy_types++] = MT_PHY_HT_N;
        }
        if (nic_cap->has_vht) {
            b->phy_types[b->num_phy_types++] = MT_PHY_VHT_AC;
        }
        if (nic_cap->has_he) {
            b->phy_types[b->num_phy_types++] = MT_PHY_HE_AX;
        }

        b->channel_widths_mhz[b->num_channel_widths_mhz++] = 20u;
        b->channel_widths_mhz[b->num_channel_widths_mhz++] = 40u;
        b->channel_widths_mhz[b->num_channel_widths_mhz++] = 80u;
        if (nic_cap->max_bw >= 3u) {
            b->channel_widths_mhz[b->num_channel_widths_mhz++] = 160u;
        }
    }

    /* 4. Build 6 GHz band (Wi-Fi 6E, HE only) */
    if (has_6g && nic_cap->has_he && rule->last_6g != 0u) {
        mt_band_profile_t *b = &out_profile->bands[out_profile->num_bands++];
        b->band_id = MT_BAND_6GHZ;
        b->enabled = true;

        for (size_t i = 0; i < MT_ARRAY_SIZE(g_6ghz_channels); i++) {
            uint8_t ch = g_6ghz_channels[i];
            if (ch > rule->last_6g) {
                break;
            }
            mt_channel_def_t *c = &b->channels[b->num_channels++];
            c->channel_num = ch;
            c->center_freq_mhz = mt7921u_channel_to_freq_mhz(MT_BAND_6GHZ, ch);
            c->dfs_required = false;
            /* Non-PSC channels default to passive scan unless RNR-assisted */
            c->passive_only = (((ch - 5u) % 16u) != 0u);
        }

        b->phy_types[b->num_phy_types++] = MT_PHY_HE_AX;
        b->channel_widths_mhz[b->num_channel_widths_mhz++] = 20u;
        b->channel_widths_mhz[b->num_channel_widths_mhz++] = 40u;
        b->channel_widths_mhz[b->num_channel_widths_mhz++] = 80u;
        if (nic_cap->max_bw >= 3u) {
            b->channel_widths_mhz[b->num_channel_widths_mhz++] = 160u;
        }
    }

    return MT_OK;
}
