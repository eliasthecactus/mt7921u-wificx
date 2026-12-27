/*
 * SPDX-License-Identifier: BSD-3-Clause
 * Portable 2.4/5/6 GHz channel catalog and radio capability profile builder
 * mapping MT7921U GET_NIC_CAPAB responses to WiFiCx Band/PHY/Station capabilities.
 */

#ifndef MT7921U_RADIO_CAPS_H
#define MT7921U_RADIO_CAPS_H

#include "types.h"
#include "mcu.h"

#define MT_MAX_BANDS                  3u
#define MT_MAX_PHYS                   6u
#define MT_MAX_CHANNELS_PER_BAND      64u
#define MT_MAX_BAND_WIDTHS            4u
#define MT_MAX_CIPHER_PAIRS           8u

typedef enum mt_band_id {
    MT_BAND_2GHZ = 0,
    MT_BAND_5GHZ = 1,
    MT_BAND_6GHZ = 2
} mt_band_id_t;

typedef enum mt_phy_type {
    MT_PHY_HRDSSS_B = 0, /* 802.11b */
    MT_PHY_ERP_G    = 1, /* 802.11g */
    MT_PHY_OFDM_A   = 2, /* 802.11a */
    MT_PHY_HT_N     = 3, /* 802.11n */
    MT_PHY_VHT_AC   = 4, /* 802.11ac */
    MT_PHY_HE_AX    = 5  /* 802.11ax */
} mt_phy_type_t;

typedef struct mt_channel_def {
    uint8_t channel_num;
    uint16_t center_freq_mhz;
    bool dfs_required;
    bool passive_only;
} mt_channel_def_t;

typedef struct mt_band_profile {
    mt_band_id_t band_id;
    bool enabled;
    uint32_t num_channels;
    mt_channel_def_t channels[MT_MAX_CHANNELS_PER_BAND];
    uint32_t num_phy_types;
    mt_phy_type_t phy_types[MT_MAX_PHYS];
    uint32_t num_channel_widths_mhz;
    uint32_t channel_widths_mhz[MT_MAX_BAND_WIDTHS];
} mt_band_profile_t;

typedef struct mt_phy_profile {
    mt_phy_type_t phy_type;
    uint8_t max_tx_streams;
    uint8_t max_rx_streams;
    bool ldpc_supported;
    bool stbc_supported;
    uint32_t max_mpdu_bytes;
} mt_phy_profile_t;

typedef struct mt7921u_radio_profile {
    uint32_t num_bands;
    mt_band_profile_t bands[MT_MAX_BANDS];
    uint32_t num_phys;
    mt_phy_profile_t phys[MT_MAX_PHYS];
    bool supports_wpa3_sae;
    bool supports_mfp;
    bool supports_gcmp_256;
    uint8_t alpha2[2];
} mt7921u_radio_profile_t;

/*
 * Build a complete 2.4/5/6 GHz radio & PHY capability profile from decoded
 * MT7921U GET_NIC_CAPAB hardware capabilities. `alpha2` is the configured country; NULL or an
 * unknown one selects world rules (no 6 GHz, passive scanning at 5 GHz).
 */
mt_status_t mt7921u_build_radio_profile(
    const mt7921u_nic_capab_t *nic_cap,
    const uint8_t *alpha2,
    mt7921u_radio_profile_t *out_profile
);

/* The channel in the profile, or NULL if the country does not allow it. */
const mt_channel_def_t *mt7921u_find_channel(
    const mt7921u_radio_profile_t *profile,
    mt_band_id_t band,
    uint8_t channel_num
);

/*
 * Transmit power limit of the profile's country in units of 0.5 dBm. It also covers the centres
 * of wide channels, and is lower where the law asks for power control that this driver lacks.
 */
int8_t mt7921u_max_tx_power(const mt7921u_radio_profile_t *profile, mt_band_id_t band, uint8_t channel_num);

/* Compute center frequency in MHz for a channel number in the given band (0 if invalid). */
uint16_t mt7921u_channel_to_freq_mhz(mt_band_id_t band, uint8_t channel_num);

#endif /* MT7921U_RADIO_CAPS_H */
