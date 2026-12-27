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
            txd->set_query = (uint8_t)((cmd & MT_MCU_CMD_FIELD_QUERY) ? MT_MCU_Q_QUERY : MT_MCU_Q_SET);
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
            break; /* use what has arrived; the caller checks what it cannot do without */
        }
        uint32_t tlv_type = mt_get_le32(payload + pos);
        uint32_t tlv_len = mt_get_le32(payload + pos + 4u);
        pos += 8u;

        if ((size_t)tlv_len > payload_len - pos) {
            break;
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
    body[4] = 0u; /* bw_2g: 20/40 MHz, codes 3 below: 20/40/80/160 MHz */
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

    /* NDIS promiscuous mode on a station covers its own BSS only, which needs no extra filter. */
    if ((wdi_pkt_filter & MT_WDI_PKT_FILTER_80211_RAW_MGMT) != 0u) {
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
    for (uint32_t i = 0u; i < scan_req->num_ssids && i < MT_SCAN_MAX_SSIDS && scan_req->active_scan; i++) {
        uint8_t slen = scan_req->ssids[i].len;
        if (slen == 0u || slen > MT_IEEE80211_MAX_SSID_LEN) {
            continue;
        }
        mt_put_le32(req.ssids[n_ssids].ssid_len_le, (uint32_t)slen);
        memcpy(req.ssids[n_ssids].ssid, scan_req->ssids[i].ssid, slen);
        n_ssids++;
    }
    req.ssids_num = (uint8_t)n_ssids;
    req.ssid_type = (n_ssids > 0u) ? (uint8_t)MT_BIT(2) : (uint8_t)MT_BIT(0);
    req.ssid_type_ext = (n_ssids > 0u) ? (uint8_t)MT_BIT(0) : 0u;
    if (n_ssids > 0u && scan_req->wildcard_ssid) {
        req.ssid_type |= (uint8_t)MT_BIT(0);
    }

    if (scan_req->has_bssid) {
        memcpy(req.bssid, scan_req->bssid, 6u);
    } else {
        memset(req.bssid, 0xff, 6u);
    }

    /*
     * The dwell times stay 0: the firmware then picks its own for active and passive channels.
     * One explicit value would apply to both kinds, and the OS values are only hints.
     */

    if (scan_req->num_channels == 0u || scan_req->num_channels > MT_ARRAY_SIZE(req.channels) + MT_ARRAY_SIZE(req.ext_channels)) {
        req.channel_type = 0u; /* every channel of the programmed channel domain */
    } else {
        req.channel_type = 4u; /* explicit channel list */
        req.channels_num = (scan_req->num_channels > 32u) ? 32u : (uint8_t)scan_req->num_channels;
        req.ext_channels_num = (uint8_t)(scan_req->num_channels - req.channels_num);
        for (uint32_t i = 0u; i < scan_req->num_channels; i++) {
            mt7921u_scan_channel_raw_t *dst = (i < 32u) ? &req.channels[i] : &req.ext_channels[i - 32u];
            dst->band = band_to_connac_scan_band(scan_req->channels[i].band);
            dst->channel_num = scan_req->channels[i].channel_num;
        }
    }

    /* Extra probe request elements; the firmware adds SSID, rates and DS parameter itself. */
    if (scan_req->active_scan && scan_req->ies_len > 0u && scan_req->ies_len <= sizeof(req.ies)) {
        memcpy(req.ies, scan_req->ies, scan_req->ies_len);
        mt_put_le16(req.ies_len_le, scan_req->ies_len);
    }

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
    bool set_rx_path,
    uint8_t *out_buf,
    size_t out_cap,
    size_t *out_len,
    uint8_t *out_seq
)
{
    if (params == NULL || out_buf == NULL || out_len == NULL) {
        return MT_ERR_INVALID_ARG;
    }

    /*
     * Both commands share one layout. rx_streams is a mask for SET_RX_PATH but a count for
     * CHANNEL_SWITCH. 19 fixed bytes are followed by 57 reserved ones.
     */
    uint8_t body[76];
    memset(body, 0, sizeof(body));
    body[0] = params->control_ch;
    body[1] = params->center_ch;
    body[2] = params->bw;
    body[3] = params->tx_streams;
    body[4] = (uint8_t)(set_rx_path ? (1u << params->rx_streams) - 1u : params->rx_streams);
    body[5] = params->switch_reason;
    body[6] = params->band_idx;
    body[7] = 0u; /* center_ch2 */
    body[10] = params->channel_band;

    return mt7921u_mcu_build_usb_cmd(
        seq_gen,
        set_rx_path ? MT_MCU_EXT_CMD(MT_MCU_EXT_CMD_SET_RX_PATH) : MT_MCU_EXT_CMD(MT_MCU_EXT_CMD_CHANNEL_SWITCH),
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

typedef struct mt7921u_hif_ctrl_raw {
    uint8_t hif_type;
    uint8_t pad[3];
    uint8_t tag_le[2];
    uint8_t len_le[2];
    uint8_t suspend;
    uint8_t tlv_pad[7];
} mt7921u_hif_ctrl_raw_t;

MT7921U_PACKED_END

MT7921U_STATIC_ASSERT(sizeof(mt7921u_hif_ctrl_raw_t) == 16, "hif_ctrl must be 16 bytes");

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

mt_status_t mt7921u_mcu_check_response(uint32_t cmd, const uint8_t *payload, size_t payload_len)
{
    if ((cmd & MT_MCU_CMD_FIELD_UNI) == 0u || payload == NULL) {
        return MT_OK;
    }
    /* Unified commands answer with { u8 cid, u8 pad[3], le32 status }. */
    if (payload_len < 8u) {
        return MT_OK;
    }
    if (payload[0] != (uint8_t)mt_field_get(MT_MCU_CMD_FIELD_ID, cmd)) {
        return MT_ERR_SEQ_MISMATCH;
    }
    return (mt_get_le32(payload + 4u) == 0u) ? MT_OK : MT_ERR_FW_REJECTED;
}

bool mt7921u_mcu_is_unsolicited(const mt7921u_mcu_resp_view_t *view)
{
    if (view == NULL || view->seq == 0u || (view->option & MT_MCU_OPTION_UNSOLICITED) != 0u) {
        return true;
    }
    switch (view->eid) {
    case MT_MCU_EVENT_LP_INFO:
    case MT_MCU_EVENT_SCAN_DONE:
    case MT_MCU_EVENT_TX_DONE:
    case MT_MCU_EVENT_BSS_BEACON_LOSS:
    case MT_MCU_EVENT_SCHED_SCAN_DONE:
    case MT_MCU_EVENT_DBG_MSG:
    case MT_MCU_EVENT_RSSI_NOTIFY:
    case MT_MCU_EVENT_COREDUMP:
        return true;
    default:
        return false;
    }
}

mt_status_t mt7921u_mcu_build_edca_cmd(
    mt7921u_mcu_seq_t *seq_gen,
    uint8_t bss_idx,
    uint8_t wmm_idx,
    bool qos,
    const mt_wmm_ac_t *wmm,
    uint8_t *out_buf,
    size_t out_cap,
    size_t *out_len,
    uint8_t *out_seq
)
{
    if (wmm == NULL) {
        return MT_ERR_INVALID_ARG;
    }
    /* Four 10-byte records in ACI order (BE, BK, VI, VO), then bss_idx, qos, wmm_idx, pad. */
    uint8_t body[44];
    memset(body, 0, sizeof(body));
    for (size_t i = 0u; i < 4u; i++) {
        uint8_t *e = body + (i * 10u);
        mt_put_le16(e + 0u, (uint16_t)((1u << wmm[i].ecw_min) - 1u));
        mt_put_le16(e + 2u, (uint16_t)((1u << wmm[i].ecw_max) - 1u));
        mt_put_le16(e + 4u, wmm[i].txop_32us);
        mt_put_le16(e + 6u, wmm[i].aifsn);
    }
    body[40] = bss_idx;
    body[41] = qos ? 1u : 0u;
    body[42] = wmm_idx;
    return mt7921u_mcu_build_usb_cmd(seq_gen, MT_MCU_CE_CMD(MT_MCU_CE_CMD_SET_EDCA_PARMS), body, sizeof(body),
                                     out_buf, out_cap, out_len, out_seq, NULL);
}

mt_status_t mt7921u_mcu_build_rts_threshold_cmd(
    mt7921u_mcu_seq_t *seq_gen,
    uint32_t len_threshold,
    uint8_t *out_buf,
    size_t out_cap,
    size_t *out_len,
    uint8_t *out_seq
)
{
    /* prot_idx 1 = RTS, band 0, then the length and packet thresholds */
    uint8_t body[12];
    memset(body, 0, sizeof(body));
    body[0] = 1u;
    mt_put_le32(body + 4u, len_threshold);
    mt_put_le32(body + 8u, 2u);
    return mt7921u_mcu_build_usb_cmd(seq_gen, MT_MCU_EXT_CMD(MT_MCU_EXT_CMD_PROTECT_CTRL), body, sizeof(body),
                                     out_buf, out_cap, out_len, out_seq, NULL);
}

mt_status_t mt7921u_mcu_build_bss_abort_cmd(mt7921u_mcu_seq_t *seq_gen, uint8_t bss_idx, MT_MCU_OUT_PARAMS)
{
    const uint8_t body[4] = { bss_idx, 0u, 0u, 0u };
    return mt7921u_mcu_build_usb_cmd(seq_gen, MT_MCU_CE_CMD(MT_MCU_CE_CMD_SET_BSS_ABORT), body, sizeof(body),
                                     out_buf, out_cap, out_len, out_seq, NULL);
}

mt_status_t mt7921u_mcu_build_chip_config_cmd(mt7921u_mcu_seq_t *seq_gen, const char *text, MT_MCU_OUT_PARAMS)
{
    /* id, type, response type, data size and a reserved field, all zero, then the text */
    uint8_t body[8u + 320u];
    const size_t len = (text != NULL) ? strlen(text) : 0u;
    if (len == 0u || len >= sizeof(body) - 8u) {
        return MT_ERR_INVALID_ARG;
    }
    memset(body, 0, sizeof(body));
    memcpy(body + 8u, text, len);
    return mt7921u_mcu_build_usb_cmd(seq_gen, MT_MCU_CE_CMD(MT_MCU_CE_CMD_CHIP_CONFIG), body, sizeof(body),
                                     out_buf, out_cap, out_len, out_seq, NULL);
}

mt_status_t mt7921u_mcu_build_reg_read_cmd(mt7921u_mcu_seq_t *seq_gen, uint32_t addr, MT_MCU_OUT_PARAMS)
{
    uint8_t body[8] = { 0u };
    mt_put_le32(body, addr);
    return mt7921u_mcu_build_usb_cmd(seq_gen, MT_MCU_CE_QUERY(MT_MCU_CE_CMD_REG_READ), body, sizeof(body),
                                     out_buf, out_cap, out_len, out_seq, NULL);
}

/* All centres of 20, 40, 80 and 160 MHz channels, as the firmware expects them */
static const uint8_t g_power_2ghz[] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14 };
static const uint8_t g_power_5ghz[] = {
    36,  38,  40,  42,  44,  46,  48,  50,  52,  54,  56,  58,  60,  62,  64,  100, 102, 104, 106, 108,
    110, 112, 114, 116, 118, 120, 122, 124, 126, 128, 132, 134, 136, 138, 140, 142, 144, 149, 151, 153,
    155, 157, 159, 161, 165, 169, 173, 177
};
static const uint8_t g_power_6ghz[] = {
    1,   3,   5,   7,   9,   11,  13,  15,  17,  19,  21,  23,  25,  27,  29,  33,  35,  37,  39,  41,
    43,  45,  47,  49,  51,  53,  55,  57,  59,  61,  65,  67,  69,  71,  73,  75,  77,  79,  81,  83,
    85,  87,  89,  91,  93,  97,  99,  101, 103, 105, 107, 109, 111, 113, 115, 117, 119, 121, 123, 125,
    129, 131, 133, 135, 137, 139, 141, 143, 145, 147, 149, 151, 153, 155, 157, 161, 163, 165, 167, 169,
    171, 173, 175, 177, 179, 181, 183, 185, 187, 189, 193, 195, 197, 199, 201, 203, 205, 207, 209, 211,
    213, 215, 217, 219, 221, 225, 227, 229, 233
};

mt_status_t mt7921u_mcu_build_tx_power_cmd(
    mt7921u_mcu_seq_t *seq_gen, const mt7921u_nic_capab_t *nic, const struct mt7921u_radio_profile *profile,
    uint8_t band, uint32_t batch, MT_MCU_OUT_PARAMS)
{
    enum { HDR = 44, RECORD = 162, PER_BATCH = 8, VHT_START = 4 + 8 + 17, VHT_BLOCK = 12 };
    const uint8_t *list = NULL;
    size_t count = 0u;

    if (nic == NULL || profile == NULL) {
        return MT_ERR_INVALID_ARG;
    }
    if (band == (uint8_t)MT_BAND_2GHZ && nic->has_2ghz) {
        list = g_power_2ghz;
        count = sizeof(g_power_2ghz);
    } else if (band == (uint8_t)MT_BAND_5GHZ && nic->has_5ghz) {
        list = g_power_5ghz;
        count = sizeof(g_power_5ghz);
    } else if (band == (uint8_t)MT_BAND_6GHZ && nic->has_6ghz) {
        list = g_power_6ghz;
        count = sizeof(g_power_6ghz);
    }
    const size_t first = (size_t)batch * PER_BATCH;
    if (first >= count) {
        return MT_ERR_UNSUPPORTED;
    }
    const size_t n = (count - first < PER_BATCH) ? count - first : PER_BATCH;
    const uint8_t last_band = nic->has_6ghz ? (uint8_t)MT_BAND_6GHZ
                            : nic->has_5ghz ? (uint8_t)MT_BAND_5GHZ : (uint8_t)MT_BAND_2GHZ;

    uint8_t body[HDR + (PER_BATCH * RECORD)];
    memset(body, 0, HDR);
    body[4] = (uint8_t)n;
    body[5] = (uint8_t)(band + 1u);
    body[6] = (band == last_band && first + n == count) ? 1u : 0u; /* the last message of all */
    memcpy(body + 8u, profile->alpha2, 2u);

    for (size_t i = 0u; i < n; i++) {
        /* Channel, then the limit of each rate: CCK, OFDM, HT, four VHT widths, seven HE unit sizes */
        uint8_t *r = body + HDR + (i * RECORD);
        const uint8_t ch = list[first + i];
        r[0] = ch;
        memset(r + 1u, (uint8_t)mt7921u_max_tx_power(profile, (mt_band_id_t)band, ch), RECORD - 1u);
        if (band != (uint8_t)MT_BAND_2GHZ) {
            memset(r + 1u, 127, 4u); /* no CCK there */
        }
        for (size_t w = 0u; w < 4u; w++) {
            memset(r + 1u + VHT_START + (w * VHT_BLOCK) + 10u, 127, 2u); /* only 10 VHT rates */
        }
    }
    return mt7921u_mcu_build_usb_cmd(seq_gen, MT_MCU_CE_CMD(MT_MCU_CE_CMD_SET_RATE_TX_POWER), body,
                                     HDR + (n * RECORD), out_buf, out_cap, out_len, out_seq, NULL);
}
