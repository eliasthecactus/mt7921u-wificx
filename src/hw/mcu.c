/*
 * SPDX-License-Identifier: BSD-3-Clause
 * Connac2 MCU TXD/UNI-TXD command framing, RXD parser, and GET_NIC_CAPAB decoder.
 */

#include "mt7921u/mcu.h"
#include "mt7921u/mac_desc.h"
#include "mt7921u/mlme.h"
#include "mt7921u/radio_caps.h"
#include "mt7921u/regs.h"
#include "mt7921u/scan.h"
#include "mt7921u/usb_proto.h"
#include "mt7921u/wdi_tlv.h"

#include <string.h>

uint8_t mt7921u_mcu_next_seq(mt7921u_mcu_seq_t *seq_gen)
{
    if (seq_gen == NULL) {
        return 1u;
    }
    uint8_t seq = (uint8_t)((seq_gen->current + 1u) & 0x0fu);
    if (seq == 0u) {
        seq = 1u;
    }
    seq_gen->current = seq;
    return seq;
}

mt_status_t mt7921u_mcu_build_usb_cmd(
    mt7921u_mcu_seq_t *seq_gen,
    uint32_t cmd,
    const uint8_t *body,
    size_t body_len,
    uint8_t *out_buf,
    size_t out_cap,
    size_t *out_len,
    uint8_t *out_seq,
    uint8_t *out_ep
)
{
    if (out_buf == NULL || out_len == NULL) {
        return MT_ERR_INVALID_ARG;
    }
    if (body_len > 0u && body == NULL) {
        return MT_ERR_INVALID_ARG;
    }

    uint8_t seq = mt7921u_mcu_next_seq(seq_gen);
    if (out_seq != NULL) {
        *out_seq = seq;
    }

    /* FW_SCATTER bypasses MCU TXD header and goes straight over MT_EP_OUT_AC_BE */
    if (cmd == MT_MCU_CMD(MT_MCU_CMD_FW_SCATTER)) {
        if (out_ep != NULL) {
            *out_ep = (uint8_t)MT_EP_OUT_AC_BE;
        }
        return mt7921u_usb_wrap_bulk_tx(body, body_len, out_buf, out_cap, out_len);
    }

    if (out_ep != NULL) {
        *out_ep = (uint8_t)MT_EP_OUT_INBAND_CMD;
    }

    bool is_uni = (cmd & MT_MCU_CMD_FIELD_UNI) != 0u;
    size_t hdr_len = is_uni ? sizeof(mt7921u_mcu_uni_txd_t) : sizeof(mt7921u_mcu_txd_t);
    size_t payload_len = hdr_len + body_len;

    if (payload_len > 0xffffu) {
        return MT_ERR_INVALID_ARG;
    }

    size_t total_len = mt7921u_usb_calc_bulk_tx_size(payload_len);
    if (out_cap < total_len) {
        return MT_ERR_BUFFER_TOO_SMALL;
    }

    /* Zero full buffer so padding and reserved fields are deterministic */
    memset(out_buf, 0, total_len);

    /* 4-byte USB header */
    uint32_t usb_hdr = mt_field_prep(MT_USB_HDR_TX_BYTES_MASK, (uint32_t)payload_len);
    mt_put_le32(out_buf, usb_hdr);

    uint8_t *pkt = out_buf + MT_USB_HDR_SIZE;
    uint32_t txd0 = mt_field_prep(MT_TXD0_TX_BYTES, (uint32_t)payload_len) |
                    mt_field_prep(MT_TXD0_PKT_FMT, MT_TX_TYPE_CMD) |
                    mt_field_prep(MT_TXD0_Q_IDX, MT_TX_MCU_PORT_RX_Q0);
    uint32_t txd1 = MT_TXD1_LONG_FORMAT |
                    mt_field_prep(MT_TXD1_HDR_FORMAT, MT_HDR_FORMAT_CMD);

    uint8_t mcu_cid = (uint8_t)mt_field_get(MT_MCU_CMD_FIELD_ID, cmd);

    if (is_uni) {
        mt7921u_mcu_uni_txd_t *uni = (mt7921u_mcu_uni_txd_t *)pkt;
        mt_put_le32(uni->txd + 0, txd0);
        mt_put_le32(uni->txd + 4, txd1);
        mt_put_le16(uni->len_le, (uint16_t)(payload_len - sizeof(uni->txd)));
        mt_put_le16(uni->cid_le, (uint16_t)mcu_cid);
        uni->pkt_type = MT_MCU_PKT_ID;
        uni->seq = seq;
        uni->s2d_index = MT_MCU_S2D_H2N;
        uni->option = (cmd & MT_MCU_CMD_FIELD_QUERY)
            ? (uint8_t)MT_MCU_UNI_OPT_QUERY_ACK
            : (uint8_t)MT_MCU_UNI_OPT_EXT_ACK;
    } else {
        mt7921u_mcu_txd_t *txd = (mt7921u_mcu_txd_t *)pkt;
        mt_put_le32(txd->txd + 0, txd0);
        mt_put_le32(txd->txd + 4, txd1);
        mt_put_le16(txd->len_le, (uint16_t)(payload_len - sizeof(txd->txd)));
        mt_put_le16(txd->pq_id_le, MT_MCU_PQ_ID(MT_TX_PORT_IDX_MCU, MT_TX_MCU_PORT_RX_Q0));
        txd->cid = mcu_cid;
        txd->pkt_type = MT_MCU_PKT_ID;
        txd->seq = seq;
        txd->ext_cid = (uint8_t)mt_field_get(MT_MCU_CMD_FIELD_EXT_ID, cmd);

        if (txd->ext_cid != 0u || (cmd & MT_MCU_CMD_FIELD_CE) != 0u) {
            txd->set_query = (cmd & MT_MCU_CMD_FIELD_QUERY) ? MT_MCU_Q_QUERY : MT_MCU_Q_SET;
            txd->ext_cid_ack = (txd->ext_cid != 0u) ? 1u : 0u;
        } else {
            txd->set_query = MT_MCU_Q_NA;
        }

        txd->s2d_index = (cmd & MT_MCU_CMD_FIELD_WA) ? MT_MCU_S2D_H2C : MT_MCU_S2D_H2N;
    }

    if (body_len > 0u) {
        memcpy(pkt + hdr_len, body, body_len);
    }

    *out_len = total_len;
    return MT_OK;
}

mt_status_t mt7921u_mcu_build_patch_sem_cmd(
    mt7921u_mcu_seq_t *seq_gen,
    bool acquire,
    uint8_t *out_buf,
    size_t out_cap,
    size_t *out_len,
    uint8_t *out_seq
)
{
    uint8_t body[4];
    mt_put_le32(body, acquire ? MT_PATCH_SEM_GET : MT_PATCH_SEM_RELEASE);
    return mt7921u_mcu_build_usb_cmd(
        seq_gen,
        MT_MCU_CMD(MT_MCU_CMD_PATCH_SEM_CONTROL),
        body,
        sizeof(body),
        out_buf,
        out_cap,
        out_len,
        out_seq,
        NULL
    );
}

mt_status_t mt7921u_mcu_build_init_download_cmd(
    mt7921u_mcu_seq_t *seq_gen,
    uint32_t target_addr,
    uint32_t region_len,
    uint32_t dl_mode,
    bool use_patch_start_cmd,
    uint8_t *out_buf,
    size_t out_cap,
    size_t *out_len,
    uint8_t *out_seq
)
{
    uint8_t body[12];
    mt_put_le32(body + 0, target_addr);
    mt_put_le32(body + 4, region_len);
    mt_put_le32(body + 8, dl_mode);

    uint32_t cmd = use_patch_start_cmd
        ? MT_MCU_CMD(MT_MCU_CMD_PATCH_START_REQ)
        : MT_MCU_CMD(MT_MCU_CMD_TARGET_ADDRESS_LEN_REQ);

    return mt7921u_mcu_build_usb_cmd(
        seq_gen,
        cmd,
        body,
        sizeof(body),
        out_buf,
        out_cap,
        out_len,
        out_seq,
        NULL
    );
}

mt_status_t mt7921u_mcu_build_patch_finish_cmd(
    mt7921u_mcu_seq_t *seq_gen,
    uint8_t *out_buf,
    size_t out_cap,
    size_t *out_len,
    uint8_t *out_seq
)
{
    uint8_t body[4] = { 0u, 0u, 0u, 0u };
    return mt7921u_mcu_build_usb_cmd(
        seq_gen,
        MT_MCU_CMD(MT_MCU_CMD_PATCH_FINISH_REQ),
        body,
        sizeof(body),
        out_buf,
        out_cap,
        out_len,
        out_seq,
        NULL
    );
}

mt_status_t mt7921u_mcu_build_fw_start_cmd(
    mt7921u_mcu_seq_t *seq_gen,
    uint32_t override_addr,
    uint32_t option,
    uint8_t *out_buf,
    size_t out_cap,
    size_t *out_len,
    uint8_t *out_seq
)
{
    uint8_t body[8];
    mt_put_le32(body + 0, option);
    mt_put_le32(body + 4, override_addr);
    return mt7921u_mcu_build_usb_cmd(
        seq_gen,
        MT_MCU_CMD(MT_MCU_CMD_FW_START_REQ),
        body,
        sizeof(body),
        out_buf,
        out_cap,
        out_len,
        out_seq,
        NULL
    );
}

mt_status_t mt7921u_mcu_parse_rxd(
    uint32_t cmd,
    const uint8_t *buf,
    size_t buf_len,
    uint8_t expected_seq,
    mt7921u_mcu_resp_view_t *out_view
)
{
    if (buf == NULL || out_view == NULL) {
        return MT_ERR_INVALID_ARG;
    }

    bool short_patch_resp =
        (cmd == MT_MCU_CMD(MT_MCU_CMD_PATCH_SEM_CONTROL)) ||
        (cmd == MT_MCU_CMD(MT_MCU_CMD_PATCH_FINISH_REQ));

    size_t hdr_size = short_patch_resp ? (sizeof(mt7921u_mcu_rxd_t) - 4u) : sizeof(mt7921u_mcu_rxd_t);
    size_t min_len = short_patch_resp ? (hdr_size + 1u) : hdr_size;
    if (buf_len < min_len) {
        return MT_ERR_BAD_FORMAT;
    }

    const mt7921u_mcu_rxd_t *rxd = (const mt7921u_mcu_rxd_t *)buf;
    if (expected_seq != 0u && rxd->seq != expected_seq) {
        return MT_ERR_SEQ_MISMATCH;
    }

    memset(out_view, 0, sizeof(*out_view));
    out_view->eid = rxd->eid;
    out_view->seq = rxd->seq;
    out_view->option = rxd->option;
    if (!short_patch_resp) {
        out_view->ext_eid = rxd->ext_eid;
        out_view->s2d_index = rxd->s2d_index;
    }
    out_view->payload = buf + hdr_size;
    out_view->payload_len = buf_len - hdr_size;
    return MT_OK;
}

mt_status_t mt7921u_mcu_parse_nic_capab(
    const uint8_t *payload,
    size_t payload_len,
    mt7921u_nic_capab_t *out_cap
)
{
    if (payload == NULL || out_cap == NULL) {
        return MT_ERR_INVALID_ARG;
    }
    if (payload_len < 4u) {
        return MT_ERR_BAD_FORMAT;
    }

    memset(out_cap, 0, sizeof(*out_cap));

    uint16_t n_element = mt_get_le16(payload);
    size_t pos = 4u;

    for (uint16_t i = 0; i < n_element; i++) {
        if (payload_len - pos < 8u) {
            return MT_ERR_BAD_FORMAT;
        }
        uint32_t tlv_type = mt_get_le32(payload + pos);
        uint32_t tlv_len = mt_get_le32(payload + pos + 4u);
        pos += 8u;

        if ((size_t)tlv_len > payload_len - pos) {
            return MT_ERR_BAD_FORMAT;
        }

        const uint8_t *v = payload + pos;
        switch (tlv_type) {
        case MT_NIC_CAP_MAC_ADDR:
            if (tlv_len >= 6u) {
                memcpy(out_cap->mac_addr, v, 6u);
                out_cap->has_mac_addr = true;
            }
            break;

        case MT_NIC_CAP_6G:
            if (tlv_len >= 1u) {
                out_cap->has_6ghz = (v[0] != 0u);
            }
            break;

        case MT_NIC_CAP_PHY:
            if (tlv_len >= 11u) {
                out_cap->has_ht = (v[0] != 0u);
                out_cap->has_vht = (v[1] != 0u);
                out_cap->max_bw = v[3];
                out_cap->nss = v[4];
                if (out_cap->nss > 0u && out_cap->nss <= 4u) {
                    out_cap->antenna_mask = (uint8_t)((1u << out_cap->nss) - 1u);
                }
                out_cap->tx_ldpc = (v[6] != 0u);
                out_cap->rx_ldpc = (v[7] != 0u);
                out_cap->tx_stbc = (v[8] != 0u);
                out_cap->rx_stbc = (v[9] != 0u);
                out_cap->has_2ghz = ((v[10] & MT_BIT(0)) != 0u);
                out_cap->has_5ghz = ((v[10] & MT_BIT(1)) != 0u);
                if (tlv_len >= 12u) {
                    out_cap->has_he = (v[11] != 0u);
                }
            }
            break;

        case MT_NIC_CAP_CHIP_CAP:
            if (tlv_len >= 8u) {
                out_cap->chip_cap = mt_get_le64(v);
            }
            break;

        default:
            break;
        }

        pos += (size_t)tlv_len;
    }

    return MT_OK;
}

mt_status_t mt7921u_mcu_build_set_eeprom_cmd(
    mt7921u_mcu_seq_t *seq_gen,
    uint8_t *out_buf,
    size_t out_cap,
    size_t *out_len,
    uint8_t *out_seq
)
{
    uint8_t body[4];
    body[0] = (uint8_t)MT_EE_MODE_EFUSE;
    body[1] = (uint8_t)MT_EE_FORMAT_WHOLE;
    body[2] = 0u;
    body[3] = 0u;

    return mt7921u_mcu_build_usb_cmd(
        seq_gen,
        MT_MCU_EXT_CMD(MT_MCU_EXT_CMD_EFUSE_BUFFER_MODE),
        body,
        sizeof(body),
        out_buf,
        out_cap,
        out_len,
        out_seq,
        NULL
    );
}

mt_status_t mt7921u_mcu_build_mac_enable_cmd(
    mt7921u_mcu_seq_t *seq_gen,
    uint8_t band_idx,
    bool enable,
    uint8_t *out_buf,
    size_t out_cap,
    size_t *out_len,
    uint8_t *out_seq
)
{
    uint8_t body[4];
    body[0] = enable ? 1u : 0u;
    body[1] = band_idx;
    body[2] = 0u;
    body[3] = 0u;

    return mt7921u_mcu_build_usb_cmd(
        seq_gen,
        MT_MCU_EXT_CMD(MT_MCU_EXT_CMD_MAC_INIT_CTRL),
        body,
        sizeof(body),
        out_buf,
        out_cap,
        out_len,
        out_seq,
        NULL
    );
}

mt_status_t mt7921u_mcu_build_radio_led_cmd(
    mt7921u_mcu_seq_t *seq_gen,
    uint8_t ctrl_id,
    uint8_t *out_buf,
    size_t out_cap,
    size_t *out_len,
    uint8_t *out_seq
)
{
    uint8_t body[4] = { ctrl_id, 0u, 0u, 0u };
    return mt7921u_mcu_build_usb_cmd(
        seq_gen,
        MT_MCU_EXT_CMD(MT_MCU_EXT_CMD_ID_RADIO_ON_OFF_CTRL),
        body,
        sizeof(body),
        out_buf,
        out_cap,
        out_len,
        out_seq,
        NULL
    );
}

mt_status_t mt7921u_mcu_build_ps_profile_cmd(
    mt7921u_mcu_seq_t *seq_gen,
    uint8_t bss_idx,
    uint8_t ps_state,
    uint8_t *out_buf,
    size_t out_cap,
    size_t *out_len,
    uint8_t *out_seq
)
{
    uint8_t body[2];
    body[0] = bss_idx;
    body[1] = ps_state;

    return mt7921u_mcu_build_usb_cmd(
        seq_gen,
        MT_MCU_CE_CMD(MT_MCU_CE_CMD_SET_PS_PROFILE),
        body,
        sizeof(body),
        out_buf,
        out_cap,
        out_len,
        out_seq,
        NULL
    );
}

mt_status_t mt7921u_mcu_build_rx_filter_cmd(
    mt7921u_mcu_seq_t *seq_gen,
    uint32_t fif,
    uint8_t bit_op,
    uint32_t bit_map,
    uint8_t *out_buf,
    size_t out_cap,
    size_t *out_len,
    uint8_t *out_seq
)
{
    /* Matches mt7921_mcu_set_rxfilter 68-byte body layout */
    uint8_t body[68];
    memset(body, 0, sizeof(body));
    body[4] = (fif != 0u) ? 1u : 2u;
    mt_put_le32(body + 8u, fif);
    mt_put_le32(body + 12u, bit_map);
    body[16] = bit_op;

    return mt7921u_mcu_build_usb_cmd(
        seq_gen,
        MT_MCU_CE_CMD(MT_MCU_CE_CMD_SET_RX_FILTER),
        body,
        sizeof(body),
        out_buf,
        out_cap,
        out_len,
        out_seq,
        NULL
    );
}

mt_status_t mt7921u_mcu_build_dev_info_cmd(
    mt7921u_mcu_seq_t *seq_gen,
    uint8_t omac_idx,
    uint8_t band_idx,
    const uint8_t mac_addr[6],
    bool enable,
    uint8_t *out_buf,
    size_t out_cap,
    size_t *out_len,
    uint8_t *out_seq
)
{
    if (mac_addr == NULL) {
        return MT_ERR_INVALID_ARG;
    }

    /* 4-byte hdr + 12-byte DEV_INFO_ACTIVE TLV (matches mt76_connac_mcu_uni_add_dev) */
    uint8_t body[16];
    memset(body, 0, sizeof(body));
    body[0] = omac_idx;
    body[1] = band_idx;

    mt_put_le16(body + 4u, (uint16_t)MT_DEV_INFO_ACTIVE);
    mt_put_le16(body + 6u, 12u);
    body[8] = enable ? 1u : 0u;
    body[9] = 0u; /* link_idx */
    memcpy(body + 10u, mac_addr, 6u);

    return mt7921u_mcu_build_usb_cmd(
        seq_gen,
        MT_MCU_UNI_CMD(MT_MCU_UNI_CMD_DEV_INFO_UPDATE),
        body,
        sizeof(body),
        out_buf,
        out_cap,
        out_len,
        out_seq,
        NULL
    );
}

mt_status_t mt7921u_mcu_build_channel_domain_cmd(
    mt7921u_mcu_seq_t *seq_gen,
    const mt7921u_radio_profile_t *profile,
    uint8_t *out_buf,
    size_t out_cap,
    size_t *out_len,
    uint8_t *out_seq
)
{
    if (profile == NULL || out_buf == NULL || out_len == NULL) {
        return MT_ERR_INVALID_ARG;
    }

    /* 12-byte channel domain header + 8 bytes per channel */
    uint8_t body[12u + (MT_MAX_BANDS * MT_MAX_CHANNELS_PER_BAND * 8u)];
    memset(body, 0, sizeof(body));

    body[0] = profile->alpha2[0];
    body[1] = profile->alpha2[1];
    body[4] = 0u; /* bw_2g: 20/40 MHz */
    body[5] = 3u; /* bw_5g: 20/40/80/160 MHz */
    body[6] = 3u; /* bw_6g: 20/40/80/160 MHz */

    uint8_t n_2ch = 0u;
    uint8_t n_5ch = 0u;
    uint8_t n_6ch = 0u;
    size_t pos = 12u;

    /* Connac2 expects channels grouped in order: 2.4 GHz, then 5 GHz, then 6 GHz */
    for (uint32_t want_band = 0u; want_band < MT_MAX_BANDS; want_band++) {
        for (uint32_t b = 0u; b < profile->num_bands; b++) {
            const mt_band_profile_t *bp = &profile->bands[b];
            if (!bp->enabled || (uint32_t)bp->band_id != want_band) {
                continue;
            }
            for (uint32_t c = 0u; c < bp->num_channels; c++) {
                const mt_channel_def_t *ch = &bp->channels[c];
                uint32_t flags = 0u;
                if (ch->passive_only) {
                    flags |= MT_BIT(1); /* NO_IR */
                }
                if (ch->dfs_required) {
                    flags |= MT_BIT(3); /* RADAR */
                }
                mt_put_le16(body + pos + 0u, (uint16_t)ch->channel_num);
                mt_put_le16(body + pos + 2u, 0u);
                mt_put_le32(body + pos + 4u, flags);
                pos += 8u;

                if (want_band == (uint32_t)MT_BAND_2GHZ) {
                    n_2ch++;
                } else if (want_band == (uint32_t)MT_BAND_5GHZ) {
                    n_5ch++;
                } else {
                    n_6ch++;
                }
            }
        }
    }

    body[8] = n_2ch;
    body[9] = n_5ch;
    body[10] = n_6ch;

    return mt7921u_mcu_build_usb_cmd(
        seq_gen,
        MT_MCU_CE_CMD(MT_MCU_CE_CMD_SET_CHAN_DOMAIN),
        body,
        pos,
        out_buf,
        out_cap,
        out_len,
        out_seq,
        NULL
    );
}

uint32_t mt7921u_wdi_filter_to_fif(uint32_t wdi_pkt_filter)
{
    uint32_t fif = MT7921_FILTER_ENABLE;

    if ((wdi_pkt_filter & (MT_WDI_PKT_FILTER_PROMISCUOUS | MT_WDI_PKT_FILTER_80211_RAW_MGMT)) != 0u) {
        fif |= MT7921_FILTER_OTHER_BSS;
    }
    if ((wdi_pkt_filter & MT_WDI_PKT_FILTER_80211_RAW_DATA) != 0u) {
        fif |= MT7921_FILTER_CONTROL;
    }

    return fif;
}

MT7921U_PACKED_BEGIN

typedef struct mt7921u_scan_ssid_raw {
    uint8_t ssid_len_le[4];
    uint8_t ssid[32];
} mt7921u_scan_ssid_raw_t;

typedef struct mt7921u_scan_channel_raw {
    uint8_t band; /* 1: 2.4GHz, 2: 5GHz, 3: 6GHz */
    uint8_t channel_num;
} mt7921u_scan_channel_raw_t;

/* Exact 1186-byte Connac2 hardware scan request (matches mt76_connac_hw_scan_req) */
typedef struct mt7921u_hw_scan_req_raw {
    uint8_t seq_num;
    uint8_t bss_idx;
    uint8_t scan_type;
    uint8_t ssid_type;
    uint8_t ssids_num;
    uint8_t probe_req_num;
    uint8_t scan_func;
    uint8_t version;
    mt7921u_scan_ssid_raw_t ssids[4];
    uint8_t probe_delay_time_le[2];
    uint8_t channel_dwell_time_le[2];
    uint8_t timeout_value_le[2];
    uint8_t channel_type;
    uint8_t channels_num;
    mt7921u_scan_channel_raw_t channels[32];
    uint8_t ies_len_le[2];
    uint8_t ies[600];
    uint8_t ext_channels_num;
    uint8_t ext_ssids_num;
    uint8_t channel_min_dwell_time_le[2];
    mt7921u_scan_channel_raw_t ext_channels[32];
    mt7921u_scan_ssid_raw_t ext_ssids[6];
    uint8_t bssid[6];
    uint8_t random_mac[6];
    uint8_t pad[63];
    uint8_t ssid_type_ext;
} mt7921u_hw_scan_req_raw_t;

MT7921U_PACKED_END

MT7921U_STATIC_ASSERT(sizeof(mt7921u_hw_scan_req_raw_t) == 1186, "hw_scan_req must be 1186 bytes");

static uint8_t band_to_connac_scan_band(mt_band_id_t band)
{
    switch (band) {
    case MT_BAND_2GHZ:
        return 1u;
    case MT_BAND_6GHZ:
        return 3u;
    case MT_BAND_5GHZ:
    default:
        return 2u;
    }
}

mt_status_t mt7921u_mcu_build_hw_scan_cmd(
    mt7921u_mcu_seq_t *seq_gen,
    const mt7921u_scan_req_params_t *scan_req,
    uint8_t *out_buf,
    size_t out_cap,
    size_t *out_len,
    uint8_t *out_seq
)
{
    if (scan_req == NULL || out_buf == NULL || out_len == NULL) {
        return MT_ERR_INVALID_ARG;
    }

    mt7921u_hw_scan_req_raw_t req;
    memset(&req, 0, sizeof(req));

    req.seq_num = (uint8_t)((scan_req->seq_num & 0x7fu) | ((scan_req->band_idx & 0x01u) << 7u));
    req.bss_idx = scan_req->bss_idx;
    req.scan_type = scan_req->active_scan ? 1u : 0u;
    req.probe_req_num = scan_req->active_scan ? 2u : 0u;
    req.version = 1u;
    req.scan_func = (uint8_t)MT_SCAN_FUNC_SPLIT_SCAN;

    if (scan_req->use_random_mac) {
        req.scan_func |= (uint8_t)MT_SCAN_FUNC_RANDOM_MAC;
        memcpy(req.random_mac, scan_req->random_mac, 6u);
    }

    uint32_t n_ssids = 0u;
    for (uint32_t i = 0u; i < scan_req->num_ssids && i < MT_SCAN_MAX_SSIDS; i++) {
        uint8_t slen = scan_req->ssids[i].len;
        if (slen == 0u || slen > MT_IEEE80211_MAX_SSID_LEN) {
            continue;
        }
        mt_put_le32(req.ssids[n_ssids].ssid_len_le, (uint32_t)slen);
        memcpy(req.ssids[n_ssids].ssid, scan_req->ssids[i].ssid, slen);
        n_ssids++;
    }

    if (n_ssids > 0u) {
        req.ssid_type = (uint8_t)MT_BIT(2);
        req.ssid_type_ext = (uint8_t)MT_BIT(0);
        req.ssids_num = (uint8_t)n_ssids;
    } else {
        req.ssid_type = (uint8_t)MT_BIT(0); /* Wildcard SSID */
        req.ssid_type_ext = 0u;
        req.ssids_num = 0u;
    }

    uint16_t dwell = scan_req->active_scan ? scan_req->active_dwell_ms : scan_req->passive_dwell_ms;
    mt_put_le16(req.channel_dwell_time_le, dwell);
    mt_put_le16(req.channel_min_dwell_time_le, dwell);

    if (scan_req->num_channels == 0u || scan_req->num_channels > MT_SCAN_MAX_CHANNELS) {
        req.channel_type = 0u; /* Full channel domain */
        req.channels_num = 0u;
        req.ext_channels_num = 0u;
    } else {
        req.channel_type = 4u; /* Explicit channel list */
        req.channels_num = (scan_req->num_channels > 32u) ? 32u : (uint8_t)scan_req->num_channels;
        req.ext_channels_num = (scan_req->num_channels > 32u)
            ? (uint8_t)(scan_req->num_channels - 32u)
            : 0u;

        for (uint32_t i = 0u; i < scan_req->num_channels; i++) {
            mt7921u_scan_channel_raw_t *dst = (i < 32u)
                ? &req.channels[i]
                : &req.ext_channels[i - 32u];
            dst->band = band_to_connac_scan_band(scan_req->channels[i].band);
            dst->channel_num = scan_req->channels[i].channel_num;
        }
    }

    uint32_t total_timeout = (uint32_t)dwell * ((scan_req->num_channels > 0u) ? scan_req->num_channels : 32u);
    if (total_timeout > 0xffffu) {
        total_timeout = 0xffffu;
    }
    mt_put_le16(req.timeout_value_le, (uint16_t)total_timeout);

    return mt7921u_mcu_build_usb_cmd(
        seq_gen,
        MT_MCU_CE_CMD(MT_MCU_CE_CMD_START_HW_SCAN),
        (const uint8_t *)&req,
        sizeof(req),
        out_buf,
        out_cap,
        out_len,
        out_seq,
        NULL
    );
}

mt_status_t mt7921u_mcu_build_cancel_hw_scan_cmd(
    mt7921u_mcu_seq_t *seq_gen,
    uint8_t scan_seq_num,
    uint8_t *out_buf,
    size_t out_cap,
    size_t *out_len,
    uint8_t *out_seq
)
{
    uint8_t body[4] = { scan_seq_num, 0u, 0u, 0u };
    return mt7921u_mcu_build_usb_cmd(
        seq_gen,
        MT_MCU_CE_CMD(MT_MCU_CE_CMD_CANCEL_HW_SCAN),
        body,
        sizeof(body),
        out_buf,
        out_cap,
        out_len,
        out_seq,
        NULL
    );
}

mt_status_t mt7921u_mcu_parse_scan_done_event(
    const uint8_t *payload,
    size_t payload_len,
    mt7921u_scan_done_info_t *out_info
)
{
    if (payload == NULL || out_info == NULL) {
        return MT_ERR_INVALID_ARG;
    }
    if (payload_len < 12u) {
        return MT_ERR_BAD_FORMAT;
    }

    memset(out_info, 0, sizeof(*out_info));
    out_info->seq_num = payload[0];
    out_info->complete_channel_num = payload[4];
    out_info->current_state = payload[5];
    out_info->beacon_scan_num = mt_get_le32(payload + 8u);
    return MT_OK;
}

mt_status_t mt7921u_mcu_build_channel_switch_cmd(
    mt7921u_mcu_seq_t *seq_gen,
    const mt7921u_chan_switch_params_t *params,
    uint8_t *out_buf,
    size_t out_cap,
    size_t *out_len,
    uint8_t *out_seq
)
{
    if (params == NULL || out_buf == NULL || out_len == NULL) {
        return MT_ERR_INVALID_ARG;
    }

    /* Exact 76-byte body matching mt7921_mcu_set_chan_info */
    uint8_t body[76];
    memset(body, 0, sizeof(body));
    body[0] = params->control_ch;
    body[1] = params->center_ch;
    body[2] = params->bw;
    body[3] = params->tx_streams;
    body[4] = params->rx_streams;
    body[5] = params->switch_reason;
    body[6] = params->band_idx;
    body[7] = 0u; /* center_ch2 */
    body[10] = params->channel_band;

    return mt7921u_mcu_build_usb_cmd(
        seq_gen,
        MT_MCU_EXT_CMD(MT_MCU_EXT_CMD_CHANNEL_SWITCH),
        body,
        sizeof(body),
        out_buf,
        out_cap,
        out_len,
        out_seq,
        NULL
    );
}

MT7921U_PACKED_BEGIN

typedef struct mt7921u_bss_basic_tlv_raw {
    uint8_t tag_le[2];
    uint8_t len_le[2];
    uint8_t active;
    uint8_t omac_idx;
    uint8_t hw_bss_idx;
    uint8_t band_idx;
    uint8_t conn_type_le[4];
    uint8_t conn_state;
    uint8_t wmm_idx;
    uint8_t bssid[6];
    uint8_t bmc_tx_wlan_idx_le[2];
    uint8_t bcn_interval_le[2];
    uint8_t dtim_period;
    uint8_t phymode;
    uint8_t sta_idx_le[2];
    uint8_t nonht_basic_phy_le[2];
    uint8_t phymode_ext;
    uint8_t link_idx;
} mt7921u_bss_basic_tlv_raw_t;

typedef struct mt7921u_bss_qos_tlv_raw {
    uint8_t tag_le[2];
    uint8_t len_le[2];
    uint8_t qos;
    uint8_t pad[3];
} mt7921u_bss_qos_tlv_raw_t;

typedef struct mt7921u_sta_req_hdr_raw {
    uint8_t bss_idx;
    uint8_t wlan_idx_lo;
    uint8_t tlv_num_le[2];
    uint8_t is_tlv_append;
    uint8_t muar_idx;
    uint8_t wlan_idx_hi;
    uint8_t rsv;
} mt7921u_sta_req_hdr_raw_t;

typedef struct mt7921u_sta_rec_basic_raw {
    uint8_t tag_le[2];
    uint8_t len_le[2];
    uint8_t conn_type_le[4];
    uint8_t conn_state;
    uint8_t qos;
    uint8_t aid_le[2];
    uint8_t peer_addr[6];
    uint8_t extra_info_le[2];
} mt7921u_sta_rec_basic_raw_t;

typedef struct mt7921u_sta_rec_state_raw {
    uint8_t tag_le[2];
    uint8_t len_le[2];
    uint8_t flags_le[4];
    uint8_t state;
    uint8_t vht_opmode;
    uint8_t action;
    uint8_t rsv;
} mt7921u_sta_rec_state_raw_t;

typedef struct mt7921u_sec_key_raw {
    uint8_t cipher_id;
    uint8_t cipher_len;
    uint8_t key_id;
    uint8_t key_len;
    uint8_t key[32];
} mt7921u_sec_key_raw_t;

typedef struct mt7921u_sta_rec_sec_raw {
    uint8_t tag_le[2];
    uint8_t len_le[2];
    uint8_t add;
    uint8_t n_cipher;
    uint8_t rsv[2];
    mt7921u_sec_key_raw_t key[2];
} mt7921u_sta_rec_sec_raw_t;

MT7921U_PACKED_END

MT7921U_STATIC_ASSERT(sizeof(mt7921u_bss_basic_tlv_raw_t) == 32, "bss_basic_tlv must be 32 bytes");
MT7921U_STATIC_ASSERT(sizeof(mt7921u_bss_qos_tlv_raw_t) == 8, "bss_qos_tlv must be 8 bytes");
MT7921U_STATIC_ASSERT(sizeof(mt7921u_sta_req_hdr_raw_t) == 8, "sta_req_hdr must be 8 bytes");
MT7921U_STATIC_ASSERT(sizeof(mt7921u_sta_rec_basic_raw_t) == 20, "sta_rec_basic must be 20 bytes");
MT7921U_STATIC_ASSERT(sizeof(mt7921u_sta_rec_state_raw_t) == 12, "sta_rec_state must be 12 bytes");
MT7921U_STATIC_ASSERT(sizeof(mt7921u_sec_key_raw_t) == 36, "sec_key must be 36 bytes");
MT7921U_STATIC_ASSERT(sizeof(mt7921u_sta_rec_sec_raw_t) == 80, "sta_rec_sec must be 80 bytes");

mt_status_t mt7921u_mcu_build_uni_bss_info_cmd(
    mt7921u_mcu_seq_t *seq_gen,
    const mt7921u_uni_bss_params_t *params,
    uint8_t *out_buf,
    size_t out_cap,
    size_t *out_len,
    uint8_t *out_seq
)
{
    if (params == NULL || out_buf == NULL || out_len == NULL) {
        return MT_ERR_INVALID_ARG;
    }

    uint8_t body[4u + sizeof(mt7921u_bss_basic_tlv_raw_t) + sizeof(mt7921u_bss_qos_tlv_raw_t)];
    memset(body, 0, sizeof(body));
    body[0] = params->bss_idx;

    mt7921u_bss_basic_tlv_raw_t *basic = (mt7921u_bss_basic_tlv_raw_t *)(body + 4u);
    mt_put_le16(basic->tag_le, (uint16_t)MT_UNI_BSS_INFO_BASIC);
    mt_put_le16(basic->len_le, (uint16_t)sizeof(*basic));
    basic->active = params->active ? 1u : 0u;
    basic->omac_idx = params->omac_idx;
    basic->hw_bss_idx = params->omac_idx;
    basic->band_idx = params->band_idx;
    mt_put_le32(basic->conn_type_le, MT_CONNECTION_INFRA_STA);
    basic->conn_state = params->conn_state;
    basic->wmm_idx = params->wmm_idx;
    memcpy(basic->bssid, params->bssid, 6u);
    mt_put_le16(basic->bmc_tx_wlan_idx_le, params->bmc_wlan_idx);
    mt_put_le16(basic->bcn_interval_le, params->beacon_interval_tu);
    basic->dtim_period = (params->dtim_period > 0u) ? params->dtim_period : 1u;
    basic->phymode = params->phymode;
    mt_put_le16(basic->sta_idx_le, params->sta_wlan_idx);
    mt_put_le16(basic->nonht_basic_phy_le, (params->band_idx == 0u) ? 0x03u : 0x01u);
    basic->phymode_ext = params->phymode_ext;
    basic->link_idx = 0u;

    mt7921u_bss_qos_tlv_raw_t *qos = (mt7921u_bss_qos_tlv_raw_t *)(body + 4u + sizeof(*basic));
    mt_put_le16(qos->tag_le, (uint16_t)MT_UNI_BSS_INFO_QBSS);
    mt_put_le16(qos->len_le, (uint16_t)sizeof(*qos));
    qos->qos = params->qos_enabled ? 1u : 0u;

    return mt7921u_mcu_build_usb_cmd(
        seq_gen,
        MT_MCU_UNI_CMD(MT_MCU_UNI_CMD_BSS_INFO_UPDATE),
        body,
        sizeof(body),
        out_buf,
        out_cap,
        out_len,
        out_seq,
        NULL
    );
}

mt_status_t mt7921u_mcu_build_uni_sta_rec_cmd(
    mt7921u_mcu_seq_t *seq_gen,
    const mt7921u_uni_sta_params_t *params,
    uint8_t *out_buf,
    size_t out_cap,
    size_t *out_len,
    uint8_t *out_seq
)
{
    if (params == NULL || out_buf == NULL || out_len == NULL) {
        return MT_ERR_INVALID_ARG;
    }

    uint8_t body[sizeof(mt7921u_sta_req_hdr_raw_t) +
                 sizeof(mt7921u_sta_rec_basic_raw_t) +
                 sizeof(mt7921u_sta_rec_state_raw_t)];
    memset(body, 0, sizeof(body));

    mt7921u_sta_req_hdr_raw_t *hdr = (mt7921u_sta_req_hdr_raw_t *)body;
    hdr->bss_idx = params->bss_idx;
    hdr->wlan_idx_lo = (uint8_t)(params->wlan_idx & 0xffu);
    hdr->wlan_idx_hi = (uint8_t)((params->wlan_idx >> 8u) & 0x07u);
    mt_put_le16(hdr->tlv_num_le, 2u);
    hdr->is_tlv_append = 1u;

    mt7921u_sta_rec_basic_raw_t *basic =
        (mt7921u_sta_rec_basic_raw_t *)(body + sizeof(*hdr));
    mt_put_le16(basic->tag_le, (uint16_t)MT_STA_REC_BASIC);
    mt_put_le16(basic->len_le, (uint16_t)sizeof(*basic));
    mt_put_le32(basic->conn_type_le, MT_CONNECTION_INFRA_STA);
    basic->conn_state = params->enable ? params->conn_state : (uint8_t)MT_CONN_STATE_DISCONNECT;
    basic->qos = params->qos_enabled ? 1u : 0u;
    mt_put_le16(basic->aid_le, params->aid);
    memcpy(basic->peer_addr, params->peer_addr, 6u);
    uint16_t extra = (uint16_t)MT_BIT(0); /* EXTRA_INFO_VER */
    if (params->is_new) {
        extra |= (uint16_t)MT_BIT(1); /* EXTRA_INFO_NEW */
    }
    mt_put_le16(basic->extra_info_le, extra);

    mt7921u_sta_rec_state_raw_t *st =
        (mt7921u_sta_rec_state_raw_t *)(body + sizeof(*hdr) + sizeof(*basic));
    mt_put_le16(st->tag_le, (uint16_t)MT_STA_REC_STATE);
    mt_put_le16(st->len_le, (uint16_t)sizeof(*st));
    st->state = params->enable ? 2u : 0u; /* STA_STATE_ASSOC vs NONE */

    return mt7921u_mcu_build_usb_cmd(
        seq_gen,
        MT_MCU_UNI_CMD(MT_MCU_UNI_CMD_STA_REC_UPDATE),
        body,
        sizeof(body),
        out_buf,
        out_cap,
        out_len,
        out_seq,
        NULL
    );
}

mt_status_t mt7921u_mcu_build_uni_sta_key_cmd(
    mt7921u_mcu_seq_t *seq_gen,
    uint8_t bss_idx,
    uint16_t wlan_idx,
    const mt7921u_cipher_key_params_t *key_params,
    const uint8_t *cached_gtk_16,
    uint8_t cached_gtk_id,
    uint8_t *out_buf,
    size_t out_cap,
    size_t *out_len,
    uint8_t *out_seq
)
{
    if (key_params == NULL || out_buf == NULL || out_len == NULL) {
        return MT_ERR_INVALID_ARG;
    }
    if (key_params->is_install && (key_params->key_len == 0u || key_params->key_len > 32u)) {
        return MT_ERR_INVALID_ARG;
    }

    uint8_t body[sizeof(mt7921u_sta_req_hdr_raw_t) + sizeof(mt7921u_sta_rec_sec_raw_t)];
    memset(body, 0, sizeof(body));

    mt7921u_sta_req_hdr_raw_t *hdr = (mt7921u_sta_req_hdr_raw_t *)body;
    hdr->bss_idx = bss_idx;
    hdr->wlan_idx_lo = (uint8_t)(wlan_idx & 0xffu);
    hdr->wlan_idx_hi = (uint8_t)((wlan_idx >> 8u) & 0x07u);
    mt_put_le16(hdr->tlv_num_le, 1u);
    hdr->is_tlv_append = 1u;

    mt7921u_sta_rec_sec_raw_t *sec = (mt7921u_sta_rec_sec_raw_t *)(body + sizeof(*hdr));
    mt_put_le16(sec->tag_le, (uint16_t)MT_STA_REC_KEY_V2);
    mt_put_le16(sec->len_le, (uint16_t)sizeof(*sec));
    /* In Connac2 STA_REC_KEY_V2: add=0 installs key, add=1 deletes key (matches Linux SET_KEY=0 / DISABLE_KEY=1) */
    sec->add = key_params->is_install ? 0u : 1u;

    if (key_params->is_install) {
        if (key_params->cipher_id == MT_MCU_CIPHER_NONE) {
            return MT_ERR_UNSUPPORTED;
        }

        if (key_params->cipher_id == MT_MCU_CIPHER_BIP_CMAC_128 && cached_gtk_16 != NULL) {
            /* MT7921 requires paired GTK in slot 0 + BIP-CMAC-128 in slot 1 */
            sec->key[0].cipher_id = (uint8_t)MT_MCU_CIPHER_AES_CCMP;
            sec->key[0].cipher_len = (uint8_t)sizeof(mt7921u_sec_key_raw_t);
            sec->key[0].key_id = cached_gtk_id;
            sec->key[0].key_len = 16u;
            memcpy(sec->key[0].key, cached_gtk_16, 16u);

            sec->key[1].cipher_id = (uint8_t)MT_MCU_CIPHER_BIP_CMAC_128;
            sec->key[1].cipher_len = (uint8_t)sizeof(mt7921u_sec_key_raw_t);
            sec->key[1].key_id = key_params->key_id;
            sec->key[1].key_len = 16u;
            memcpy(sec->key[1].key, key_params->key, 16u);
            sec->n_cipher = 2u;
        } else {
            sec->key[0].cipher_id = key_params->cipher_id;
            sec->key[0].cipher_len = (uint8_t)sizeof(mt7921u_sec_key_raw_t);
            sec->key[0].key_id = key_params->key_id;
            sec->key[0].key_len = key_params->key_len;
            memcpy(sec->key[0].key, key_params->key, key_params->key_len);

            if (key_params->cipher_id == MT_MCU_CIPHER_TKIP && key_params->key_len == 32u) {
                /* Connac2 swaps TKIP TX/RX MIC halves */
                memcpy(sec->key[0].key + 16u, key_params->key + 24u, 8u);
                memcpy(sec->key[0].key + 24u, key_params->key + 16u, 8u);
            }
            sec->n_cipher = 1u;
        }
    }

    return mt7921u_mcu_build_usb_cmd(
        seq_gen,
        MT_MCU_UNI_CMD(MT_MCU_UNI_CMD_STA_REC_UPDATE),
        body,
        sizeof(body),
        out_buf,
        out_cap,
        out_len,
        out_seq,
        NULL
    );
}

MT7921U_PACKED_BEGIN

typedef struct mt7921u_sta_rec_ba_raw {
    uint8_t tag_le[2];
    uint8_t len_le[2];
    uint8_t tid;
    uint8_t ba_type;
    uint8_t amsdu;
    uint8_t ba_en;
    uint8_t ssn_le[2];
    uint8_t winsize_le[2];
} mt7921u_sta_rec_ba_raw_t;

typedef struct mt7921u_hif_ctrl_raw {
    uint8_t hif_type;
    uint8_t pad[3];
    uint8_t tag_le[2];
    uint8_t len_le[2];
    uint8_t suspend;
    uint8_t tlv_pad[7];
} mt7921u_hif_ctrl_raw_t;

MT7921U_PACKED_END

MT7921U_STATIC_ASSERT(sizeof(mt7921u_sta_rec_ba_raw_t) == 12, "sta_rec_ba must be 12 bytes");
MT7921U_STATIC_ASSERT(sizeof(mt7921u_hif_ctrl_raw_t) == 16, "hif_ctrl must be 16 bytes");

mt_status_t mt7921u_mcu_build_uni_sta_ba_cmd(
    mt7921u_mcu_seq_t *seq_gen,
    uint8_t bss_idx,
    uint16_t wlan_idx,
    uint8_t tid,
    bool is_tx_originator,
    bool enable,
    bool amsdu,
    uint16_t ssn,
    uint16_t win_size,
    uint8_t *out_buf,
    size_t out_cap,
    size_t *out_len,
    uint8_t *out_seq
)
{
    if (out_buf == NULL || out_len == NULL) {
        return MT_ERR_INVALID_ARG;
    }

    uint8_t body[sizeof(mt7921u_sta_req_hdr_raw_t) + sizeof(mt7921u_sta_rec_ba_raw_t)];
    memset(body, 0, sizeof(body));

    mt7921u_sta_req_hdr_raw_t *hdr = (mt7921u_sta_req_hdr_raw_t *)body;
    hdr->bss_idx = bss_idx;
    hdr->wlan_idx_lo = (uint8_t)(wlan_idx & 0xffu);
    hdr->wlan_idx_hi = (uint8_t)((wlan_idx >> 8u) & 0x07u);
    mt_put_le16(hdr->tlv_num_le, 1u);
    hdr->is_tlv_append = 1u;

    mt7921u_sta_rec_ba_raw_t *ba = (mt7921u_sta_rec_ba_raw_t *)(body + sizeof(*hdr));
    mt_put_le16(ba->tag_le, (uint16_t)MT_STA_REC_BA);
    mt_put_le16(ba->len_le, (uint16_t)sizeof(*ba));
    ba->tid = (uint8_t)(tid & 0x07u);
    ba->ba_type = is_tx_originator ? (uint8_t)MT_BA_TYPE_ORIGINATOR : (uint8_t)MT_BA_TYPE_RECIPIENT;
    ba->amsdu = amsdu ? 1u : 0u;
    ba->ba_en = enable ? 1u : 0u;
    mt_put_le16(ba->ssn_le, ssn);
    mt_put_le16(ba->winsize_le, win_size);

    return mt7921u_mcu_build_usb_cmd(
        seq_gen,
        MT_MCU_UNI_CMD(MT_MCU_UNI_CMD_STA_REC_UPDATE),
        body,
        sizeof(body),
        out_buf,
        out_cap,
        out_len,
        out_seq,
        NULL
    );
}

mt_status_t mt7921u_mcu_build_hif_suspend_cmd(
    mt7921u_mcu_seq_t *seq_gen,
    bool suspend,
    uint8_t *out_buf,
    size_t out_cap,
    size_t *out_len,
    uint8_t *out_seq
)
{
    if (out_buf == NULL || out_len == NULL) {
        return MT_ERR_INVALID_ARG;
    }

    mt7921u_hif_ctrl_raw_t req;
    memset(&req, 0, sizeof(req));
    req.hif_type = (uint8_t)MT_HIF_TYPE_USB;
    mt_put_le16(req.tag_le, 0u); /* UNI_HIF_CTRL_BASIC */
    mt_put_le16(req.len_le, 12u);
    req.suspend = suspend ? 1u : 0u;

    return mt7921u_mcu_build_usb_cmd(
        seq_gen,
        MT_MCU_UNI_CMD(MT_MCU_UNI_CMD_HIF_CTRL),
        (const uint8_t *)&req,
        sizeof(req),
        out_buf,
        out_cap,
        out_len,
        out_seq,
        NULL
    );
}
