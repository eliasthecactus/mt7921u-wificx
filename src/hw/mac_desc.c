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

    /* DW0: total TX bytes (TXWI + payload), packet format, queue index */
    uint32_t dw0 = mt_field_prep(MT_TXD0_TX_BYTES, total_tx_bytes) |
                   mt_field_prep(MT_TXD0_PKT_FMT, MT_TX_PKT_CT) |
                   mt_field_prep(MT_TXD0_Q_IDX, params->q_idx);
    if (params->hdr_format == MT_HDR_FORMAT_802_3) {
        /* 802.3 Ethernet header ethertype sits at 12 bytes = 6 half-words */
        dw0 |= mt_field_prep(MT_TXD0_ETH_TYPE_OFFSET, 6u);
    }

    /* DW1: long format, own MAC, TID, header format, WLAN index */
    uint32_t dw1 = MT_TXD1_LONG_FORMAT |
                   mt_field_prep(MT_TXD1_WLAN_IDX, params->wlan_idx) |
                   mt_field_prep(MT_TXD1_OWN_MAC, params->own_mac_idx) |
                   mt_field_prep(MT_TXD1_TID, params->tid) |
                   mt_field_prep(MT_TXD1_HDR_FORMAT, (uint32_t)params->hdr_format);
    if (params->hdr_format == MT_HDR_FORMAT_802_3) {
        dw1 |= MT_TXD1_ETH_802_3;
    }

    /* DW2: frame type/subtype, multicast flag */
    uint32_t dw2 = mt_field_prep(MT_TXD2_FRAME_TYPE, params->frame_type) |
                   mt_field_prep(MT_TXD2_SUB_TYPE, params->sub_type);
    if (params->is_multicast) {
        dw2 |= MT_TXD2_MULTICAST;
    }

    /* DW3: retry limit, protection, no-ack */
    uint32_t dw3 = mt_field_prep(MT_TXD3_REM_TX_COUNT, 0x1fu);
    if (params->protect_frame) {
        dw3 |= MT_TXD3_PROTECT_FRAME;
    }
    if (params->no_ack) {
        dw3 |= MT_TXD3_NO_ACK;
    }

    /* DW5: PID and TX status reporting */
    uint32_t dw5 = mt_field_prep(MT_TXD5_PID, params->pid);
    if (params->request_tx_status) {
        dw5 |= MT_TXD5_TX_STATUS_MCU | MT_TXD5_TX_STATUS_FMT;
    }

    /* DW7: checksum offload & frame type mirror */
    uint32_t dw7 = mt_field_prep(MT_TXD7_TYPE, params->frame_type) |
                   mt_field_prep(MT_TXD7_SUB_TYPE, params->sub_type);
    if (params->checksum_offload && params->hdr_format == MT_HDR_FORMAT_802_3) {
        dw7 |= MT_TXD7_IP_SUM | MT_TXD7_UDP_TCP_SUM;
    }

    mt_put_le32(out_txd +  0u, dw0);
    mt_put_le32(out_txd +  4u, dw1);
    mt_put_le32(out_txd +  8u, dw2);
    mt_put_le32(out_txd + 12u, dw3);
    mt_put_le32(out_txd + 20u, dw5);
    mt_put_le32(out_txd + 28u, dw7);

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

    if ((dw2 & MT_RXD2_NORMAL_MAX_LEN_ERR) != 0u) {
        return MT_ERR_BAD_FORMAT;
    }

    out_info->wlan_idx = (uint16_t)mt_field_get(MT_RXD1_NORMAL_WLAN_IDX, dw1);
    out_info->band_idx = (uint8_t)mt_field_get(MT_RXD1_NORMAL_BAND_IDX, dw1);
    out_info->sec_mode = (uint8_t)mt_field_get(MT_RXD1_NORMAL_SEC_MODE, dw1);
    out_info->fcs_error = ((dw1 & MT_RXD1_NORMAL_FCS_ERR) != 0u);
    out_info->mic_error = ((dw1 & MT_RXD1_NORMAL_TKIP_MIC_ERR) != 0u);
    out_info->decrypted = (out_info->sec_mode != 0u) &&
                          ((dw1 & (MT_RXD1_NORMAL_CM | MT_RXD1_NORMAL_CLM)) == 0u);

    out_info->bssid_idx = (uint8_t)mt_field_get(MT_RXD2_NORMAL_BSSID, dw2);
    out_info->tid = (uint8_t)mt_field_get(MT_RXD2_NORMAL_TID, dw2);
    out_info->hdr_translated_8023 = ((dw2 & MT_RXD2_NORMAL_HDR_TRANS) != 0u);
    out_info->channel_num = (uint8_t)mt_field_get(MT_RXD3_NORMAL_CH_FREQ, dw3);
    out_info->is_amsdu = (mt_field_get(MT_RXD4_NORMAL_PAYLOAD_FMT, dw4) != 0u);

    size_t offset = MT_RXD_BASE_SIZE;

    /* Optional RXD groups appear in Connac2 order: Group 4, Group 1, Group 2, Group 3, Group 5 */
    if ((dw1 & MT_RXD1_NORMAL_GROUP_4) != 0u) {
        offset += 16u; /* 4 DW */
        if (offset > total_len) {
            return MT_ERR_BAD_FORMAT;
        }
    }
    if ((dw1 & MT_RXD1_NORMAL_GROUP_1) != 0u) {
        offset += 16u; /* 4 DW */
        if (offset > total_len) {
            return MT_ERR_BAD_FORMAT;
        }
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
    return MT_OK;
}
