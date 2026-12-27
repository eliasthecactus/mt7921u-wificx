/*
 * SPDX-License-Identifier: BSD-3-Clause
 * Connac2 (MT7921U) TXD (TXWI) encoder and RXD descriptor decoder.
 */

#include "mt7921u/mac_desc.h"

#include <string.h>

int8_t mt7921u_rcpi_to_rssi_dbm(uint8_t rcpi)
{
    int32_t rssi = ((int32_t)rcpi - 220) / 2;
    if (rssi < -128) {
        rssi = -128;
    } else if (rssi > 127) {
        rssi = 127;
    }
    return (int8_t)rssi;
}

int8_t mt7921u_rxd_best_rssi(const mt7921u_rxd_info_t *info)
{
    int8_t best = -127;
    if (info != NULL && info->has_rssi) {
        for (size_t i = 0u; i < MT_ARRAY_SIZE(info->chain_rssi_dbm); i++) {
            /* Unused chains report RCPI 0 or 0xff, outside the range of a real signal. */
            int8_t v = info->chain_rssi_dbm[i];
            if (v > best && v < 0) {
                best = v;
            }
        }
    }
    return best;
}

/* 802.11b/g rates in units of 500 kbps, and what the chip calls them */
static const struct {
    uint8_t rate;
    uint8_t mode;
    uint8_t idx;
} g_rates[] = {
    { 2u, MT_TX_RATE_MODE_CCK, 0u },    { 4u, MT_TX_RATE_MODE_CCK, 1u },
    { 11u, MT_TX_RATE_MODE_CCK, 2u },   { 22u, MT_TX_RATE_MODE_CCK, 3u },
    { 12u, MT_TX_RATE_MODE_OFDM, 11u }, { 18u, MT_TX_RATE_MODE_OFDM, 15u },
    { 24u, MT_TX_RATE_MODE_OFDM, 10u }, { 36u, MT_TX_RATE_MODE_OFDM, 14u },
    { 48u, MT_TX_RATE_MODE_OFDM, 9u },  { 72u, MT_TX_RATE_MODE_OFDM, 13u },
    { 96u, MT_TX_RATE_MODE_OFDM, 8u },  { 108u, MT_TX_RATE_MODE_OFDM, 12u },
};
#define NUM_CCK_RATES 4u

uint16_t mt7921u_lowest_basic_rate(const uint8_t *rates, size_t num_rates, bool is_2ghz)
{
    const size_t first = is_2ghz ? 0u : NUM_CCK_RATES;
    size_t best = MT_ARRAY_SIZE(g_rates);

    for (uint8_t basic = 0x80u; rates != NULL && best == MT_ARRAY_SIZE(g_rates); basic = 0u) {
        for (size_t i = first; i < best; i++) {
            for (size_t j = 0u; j < num_rates; j++) {
                if ((rates[j] & 0x7fu) == g_rates[i].rate && (rates[j] & basic) == basic) {
                    best = i;
                    break;
                }
            }
        }
        if (basic == 0u) {
            break; /* no basic rate, and no usable one either */
        }
    }
    if (best == MT_ARRAY_SIZE(g_rates)) {
        best = first;
    }
    return (uint16_t)(mt_field_prep(MT_TX_RATE_MODE, g_rates[best].mode) |
                      mt_field_prep(MT_TX_RATE_IDX, g_rates[best].idx));
}

mt_status_t mt7921u_encode_txd(
    const mt7921u_txd_params_t *params,
    uint8_t out_txd[MT_USB_TXD_SIZE]
)
{
    if (params == NULL || out_txd == NULL) {
        return MT_ERR_INVALID_ARG;
    }

    uint32_t total_tx_bytes = (uint32_t)params->frame_len + MT_USB_TXD_SIZE;
    if (total_tx_bytes > 0xffffu) {
        return MT_ERR_INVALID_ARG;
    }

    memset(out_txd, 0, MT_USB_TXD_SIZE);

    const bool is_8023 = (params->hdr_format == MT_HDR_FORMAT_802_3);

    /* DW0: total TX bytes (TXWI + payload), packet format, queue index. USB uses store-and-forward. */
    uint32_t dw0 = mt_field_prep(MT_TXD0_TX_BYTES, total_tx_bytes) |
                   mt_field_prep(MT_TXD0_PKT_FMT, MT_TX_PKT_SF) |
                   mt_field_prep(MT_TXD0_Q_IDX, params->q_idx);

    /* DW1: long format, own MAC, TID, header format, WLAN index. Bit 15 is shared with HDR_INFO. */
    uint32_t dw1 = MT_TXD1_LONG_FORMAT |
                   mt_field_prep(MT_TXD1_WLAN_IDX, params->wlan_idx) |
                   mt_field_prep(MT_TXD1_OWN_MAC, params->own_mac_idx) |
                   mt_field_prep(MT_TXD1_TID, params->tid) |
                   mt_field_prep(MT_TXD1_HDR_FORMAT, (uint32_t)params->hdr_format);
    if (is_8023) {
        if (params->is_ethertype) {
            dw1 |= MT_TXD1_ETH_802_3;
        }
    } else {
        dw1 |= mt_field_prep(MT_TXD1_HDR_INFO, (uint32_t)params->hdr_len / 2u);
    }

    /* DW2: frame type/subtype */
    uint32_t dw2 = mt_field_prep(MT_TXD2_FRAME_TYPE, params->frame_type) |
                   mt_field_prep(MT_TXD2_SUB_TYPE, params->sub_type);
    if (!is_8023 && params->is_multicast) {
        dw2 |= MT_TXD2_MULTICAST;
    }

    /* DW3: retry limit, protection, no-ack */
    uint32_t dw3 = mt_field_prep(MT_TXD3_REM_TX_COUNT, 15u);
    if (params->protect_frame) {
        dw3 |= MT_TXD3_PROTECT_FRAME;
    }
    if (params->no_ack) {
        dw3 |= MT_TXD3_NO_ACK;
    }

    /* DW5: PID and TX status reporting */
    uint32_t dw5 = mt_field_prep(MT_TXD5_PID, params->pid);
    if (params->request_tx_status) {
        dw5 |= MT_TXD5_TX_STATUS_HOST;
    }
    if (params->add_ba_req) {
        dw5 |= MT_TXD5_ADD_BA;
    }

    uint32_t dw6 = 0u;
    uint32_t dw7 = params->hw_amsdu ? MT_TXD7_HW_AMSDU : 0u;
    uint32_t dw8 = 0u;
    if (is_8023) {
        dw7 |= mt_field_prep(MT_TXD7_TYPE, params->frame_type) |
               mt_field_prep(MT_TXD7_SUB_TYPE, params->sub_type);
    } else {
        dw8 |= mt_field_prep(MT_TXD8_L_TYPE, params->frame_type) |
               mt_field_prep(MT_TXD8_L_SUB_TYPE, params->sub_type);
    }

    if (params->fixed_rate) {
        dw2 |= MT_TXD2_FIX_RATE | MT_TXD2_HTC_VLD;
        dw3 |= MT_TXD3_BA_DISABLE;
        dw6 |= MT_TXD6_FIXED_BW | mt_field_prep(MT_TXD6_TX_RATE, params->rate);
        dw7 &= ~MT_TXD7_HW_AMSDU;
        if (params->num_antennas > 1u) {
            dw7 |= mt_field_prep(MT_TXD7_SPE_IDX, MT_TXD7_SPE_2ANT);
        }
    }

    mt_put_le32(out_txd +  0u, dw0);
    mt_put_le32(out_txd +  4u, dw1);
    mt_put_le32(out_txd +  8u, dw2);
    mt_put_le32(out_txd + 12u, dw3);
    mt_put_le32(out_txd + 20u, dw5);
    mt_put_le32(out_txd + 24u, dw6);
    mt_put_le32(out_txd + 28u, dw7);
    mt_put_le32(out_txd + 32u, dw8);

    return MT_OK;
}

mt_status_t mt7921u_parse_rxd(
    const uint8_t *buf,
    size_t buf_len,
    mt7921u_rxd_info_t *out_info
)
{
    if (buf == NULL || out_info == NULL) {
        return MT_ERR_INVALID_ARG;
    }
    if (buf_len < MT_RXD_BASE_SIZE) {
        return MT_ERR_BAD_FORMAT;
    }

    memset(out_info, 0, sizeof(*out_info));

    uint32_t dw0 = mt_get_le32(buf + 0u);
    uint32_t dw1 = mt_get_le32(buf + 4u);
    uint32_t dw2 = mt_get_le32(buf + 8u);
    uint32_t dw3 = mt_get_le32(buf + 12u);
    uint32_t dw4 = mt_get_le32(buf + 16u);

    uint32_t total_len = mt_field_get(MT_RXD0_LENGTH, dw0);
    uint32_t pkt_type = mt_field_get(MT_RXD0_PKT_TYPE, dw0);
    uint32_t pkt_flag = mt_field_get(MT_RXD0_PKT_FLAG, dw0);

    if (total_len < MT_RXD_BASE_SIZE || total_len > buf_len) {
        return MT_ERR_BAD_FORMAT;
    }

    if (pkt_type == MT_RX_PKT_RX_EVENT && pkt_flag == 0x1u) {
        pkt_type = MT_RX_PKT_NORMAL_MCU;
    }

    out_info->pkt_type = (mt_rx_pkt_type_t)pkt_type;
    out_info->total_len = (uint16_t)total_len;

    /* Non-normal packets (MCU events, TXS, notifications) carry payload right after DW0..DW5 */
    if (pkt_type != MT_RX_PKT_NORMAL && pkt_type != MT_RX_PKT_NORMAL_MCU) {
        out_info->payload_offset = MT_RXD_BASE_SIZE;
        out_info->payload_len = total_len - MT_RXD_BASE_SIZE;
        return MT_OK;
    }

    if ((dw2 & (MT_RXD2_NORMAL_MAX_LEN_ERR | MT_RXD2_NORMAL_AMSDU_ERR)) != 0u ||
        (dw1 & MT_RXD1_NORMAL_BAND_IDX) != 0u) {
        return MT_ERR_BAD_FORMAT;
    }
    if ((dw2 & MT_RXD2_NORMAL_HDR_TRANS) != 0u && (dw1 & MT_RXD1_NORMAL_CM) != 0u) {
        return MT_ERR_BAD_FORMAT; /* translated although the cipher did not match */
    }

    out_info->wlan_idx = (uint16_t)mt_field_get(MT_RXD1_NORMAL_WLAN_IDX, dw1);
    out_info->band_idx = (uint8_t)mt_field_get(MT_RXD1_NORMAL_BAND_IDX, dw1);
    out_info->sec_mode = (uint8_t)mt_field_get(MT_RXD1_NORMAL_SEC_MODE, dw1);
    out_info->fcs_error = ((dw1 & MT_RXD1_NORMAL_FCS_ERR) != 0u);
    out_info->mic_error = ((dw1 & (MT_RXD1_NORMAL_TKIP_MIC_ERR | MT_RXD1_NORMAL_ICV_ERR)) != 0u);
    out_info->key_id = (uint8_t)mt_field_get(MT_RXD1_NORMAL_KEY_ID, dw1);
    /* BIP protects the integrity of a frame, which keeps its number for the host to check. */
    const bool security_ok = (out_info->sec_mode != 0u) &&
                             ((dw1 & (MT_RXD1_NORMAL_CM | MT_RXD1_NORMAL_CLM)) == 0u);
    out_info->bip_verified = security_ok && out_info->sec_mode == MT_SEC_MODE_BIP_CMAC_128;
    out_info->decrypted = security_ok && !out_info->bip_verified;

    out_info->bssid_idx = (uint8_t)mt_field_get(MT_RXD2_NORMAL_BSSID, dw2);
    out_info->tid = (uint8_t)mt_field_get(MT_RXD2_NORMAL_TID, dw2);
    out_info->hdr_translated_8023 = ((dw2 & MT_RXD2_NORMAL_HDR_TRANS) != 0u);
    out_info->hdr_trans_error = ((dw2 & MT_RXD2_NORMAL_HDR_TRANS_ERR) != 0u);
    out_info->is_fragment = ((dw2 & MT_RXD2_NORMAL_FRAG) != 0u);
    out_info->non_ampdu = ((dw2 & MT_RXD2_NORMAL_NON_AMPDU) != 0u);

    /* 6 GHz channels are reported as 181 + (channel - 1) / 4. */
    const uint32_t ch_freq = mt_field_get(MT_RXD3_NORMAL_CH_FREQ, dw3);
    if (ch_freq > 180u) {
        out_info->is_6ghz = true;
        out_info->channel_num = (uint8_t)(((ch_freq - 181u) * 4u) + 1u);
    } else {
        out_info->is_5ghz = (ch_freq > 14u);
        out_info->channel_num = (uint8_t)ch_freq;
    }

    const uint32_t amsdu = mt_field_get(MT_RXD4_NORMAL_PAYLOAD_FMT, dw4);
    out_info->is_amsdu = (amsdu != 0u);
    out_info->amsdu_first = (amsdu == MT_RXD4_FIRST_AMSDU_FRAME);
    out_info->amsdu_last = (amsdu == MT_RXD4_LAST_AMSDU_FRAME);

    size_t offset = MT_RXD_BASE_SIZE;

    /* Optional RXD groups appear in Connac2 order: Group 4, Group 1, Group 2, Group 3, Group 5 */
    if ((dw1 & MT_RXD1_NORMAL_GROUP_4) != 0u) {
        if (offset + 16u > total_len) {
            return MT_ERR_BAD_FORMAT;
        }
        out_info->has_fc = true;
        out_info->frame_control = mt_get_le16(buf + offset);
        out_info->seq_ctrl = mt_get_le16(buf + offset + 8u);
        out_info->qos_ctrl = mt_get_le16(buf + offset + 10u);
        offset += 16u; /* 4 DW */
    }
    if ((dw1 & MT_RXD1_NORMAL_GROUP_1) != 0u) {
        if (offset + 16u > total_len) {
            return MT_ERR_BAD_FORMAT;
        }
        out_info->has_pn = true;
        out_info->pn = (uint64_t)mt_get_le32(buf + offset) |
                       ((uint64_t)mt_get_le16(buf + offset + 4u) << 32u);
        offset += 16u; /* 4 DW */
    }
    if ((dw1 & MT_RXD1_NORMAL_GROUP_2) != 0u) {
        if (offset + 8u > total_len) {
            return MT_ERR_BAD_FORMAT;
        }
        out_info->timestamp_us = mt_get_le32(buf + offset);
        offset += 8u; /* 2 DW */
    }
    if ((dw1 & MT_RXD1_NORMAL_GROUP_3) != 0u) {
        if (offset + 8u > total_len) {
            return MT_ERR_BAD_FORMAT;
        }
        uint32_t rxv1 = mt_get_le32(buf + offset + 4u);
        offset += 8u; /* 2 DW P-RXV */

        if ((dw1 & MT_RXD1_NORMAL_GROUP_5) != 0u) {
            if (offset + 72u > total_len) {
                return MT_ERR_BAD_FORMAT;
            }
            /* Group 5 has 6 DW C-RXV + 12 DW RCPI/ext */
            rxv1 = mt_get_le32(buf + offset + 24u);
            offset += 72u; /* 18 DW */
        }

        out_info->has_rssi = true;
        out_info->chain_rssi_dbm[0] = mt7921u_rcpi_to_rssi_dbm((uint8_t)mt_field_get(MT_PRXV_RCPI0, rxv1));
        out_info->chain_rssi_dbm[1] = mt7921u_rcpi_to_rssi_dbm((uint8_t)mt_field_get(MT_PRXV_RCPI1, rxv1));
        out_info->chain_rssi_dbm[2] = mt7921u_rcpi_to_rssi_dbm((uint8_t)mt_field_get(MT_PRXV_RCPI2, rxv1));
        out_info->chain_rssi_dbm[3] = mt7921u_rcpi_to_rssi_dbm((uint8_t)mt_field_get(MT_PRXV_RCPI3, rxv1));
    }

    size_t remove_pad = (size_t)mt_field_get(MT_RXD2_NORMAL_HDR_OFFSET, dw2) * 2u;
    if (offset + remove_pad > total_len) {
        return MT_ERR_BAD_FORMAT;
    }
    offset += remove_pad;

    out_info->payload_offset = offset;
    out_info->payload_len = total_len - offset;

    /* A data frame that kept its 802.11 header brings these fields itself. */
    const uint8_t *hdr = buf + offset;
    if (!out_info->hdr_translated_8023 && out_info->payload_len >= 24u && (hdr[0] & 0x0cu) == 0x08u) {
        out_info->has_fc = true;
        out_info->frame_control = mt_get_le16(hdr);
        out_info->seq_ctrl = mt_get_le16(hdr + 22u);
        out_info->qos_ctrl = ((hdr[0] & 0x80u) != 0u && out_info->payload_len >= 26u) ? mt_get_le16(hdr + 24u) : 0u;
    }
    if (out_info->has_fc) {
        out_info->tid = ((out_info->frame_control & 0x0080u) != 0u) ? (uint8_t)(out_info->qos_ctrl & 0x0fu) : 0u;
    }
    return MT_OK;
}
