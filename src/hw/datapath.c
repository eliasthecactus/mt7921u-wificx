/*
 * SPDX-License-Identifier: BSD-3-Clause
 * Portable 802.3 datapath engine, WMM QoS mapper, privacy filter, and RX staging ring.
 */

#include "mt7921u/datapath.h"

#include <string.h>

mt_usb_out_ep_t mt7921u_tid_to_usb_ep(uint8_t tid)
{
    switch (tid & 0x07u) {
    case 1u:
    case 2u:
        return MT_EP_OUT_AC_BK;
    case 4u:
    case 5u:
        return MT_EP_OUT_AC_VI;
    case 6u:
    case 7u:
        return MT_EP_OUT_AC_VO;
    case 0u:
    case 3u:
    default:
        return MT_EP_OUT_AC_BE;
    }
}

uint8_t mt7921u_tid_to_lmac_q(uint8_t tid)
{
    switch (tid & 0x07u) {
    case 1u:
    case 2u:
        return MT_LMAC_Q_BK;
    case 4u:
    case 5u:
        return MT_LMAC_Q_VI;
    case 6u:
    case 7u:
        return MT_LMAC_Q_VO;
    case 0u:
    case 3u:
    default:
        return MT_LMAC_Q_BE;
    }
}

size_t mt7921u_usb_tx_size(size_t frame_len)
{
    return mt7921u_usb_calc_bulk_tx_size(MT_USB_TXD_SIZE + frame_len);
}

/* USB header in front and zero padding behind a TXD + frame of `frame_len` bytes. */
static void finish_usb_frame(uint8_t *buf, size_t frame_len, size_t total_len)
{
    const size_t payload_len = MT_USB_TXD_SIZE + frame_len;
    mt_put_le32(buf, mt_field_prep(MT_USB_HDR_TX_BYTES_MASK, (uint32_t)payload_len));
    const size_t tail = MT_USB_HDR_SIZE + payload_len;
    memset(buf + tail, 0, total_len - tail);
}

mt_status_t mt7921u_finish_usb_data_tx(
    uint8_t *buf,
    size_t cap,
    size_t eth_len,
    const mt7921u_data_tx_opts_t *opts,
    size_t *out_len,
    mt_usb_out_ep_t *out_ep
)
{
    if (buf == NULL || opts == NULL || out_len == NULL || out_ep == NULL ||
        eth_len < MT_ETH_HDR_LEN || eth_len > MT_DATAPATH_MAX_FRAME_LEN) {
        return MT_ERR_INVALID_ARG;
    }
    const size_t total_len = mt7921u_usb_tx_size(eth_len);
    if (cap < total_len) {
        return MT_ERR_BUFFER_TOO_SMALL;
    }

    const uint8_t *eth = buf + MT_USB_TX_HEADROOM;
    const uint8_t tid = opts->qos ? (uint8_t)(opts->tid & 0x07u) : 0u;
    mt7921u_txd_params_t txp;
    memset(&txp, 0, sizeof(txp));
    txp.frame_len = (uint16_t)eth_len;
    txp.wlan_idx = opts->wlan_idx;
    txp.q_idx = mt7921u_tid_to_lmac_q(tid);
    txp.own_mac_idx = opts->own_mac_idx;
    txp.tid = tid;
    txp.frame_type = 2u;                  /* data */
    txp.sub_type = opts->qos ? 8u : 0u;   /* QoS data or plain data */
    txp.hdr_format = MT_HDR_FORMAT_802_3;
    txp.is_ethertype = mt_get_be16(eth + 12u) >= MT_ETH_TYPE_MIN;
    txp.protect_frame = opts->protect;
    txp.hw_amsdu = opts->hw_amsdu && opts->qos;

    mt_status_t st = mt7921u_encode_txd(&txp, buf + MT_USB_HDR_SIZE);
    if (st != MT_OK) {
        return st;
    }
    finish_usb_frame(buf, eth_len, total_len);
    *out_len = total_len;
    *out_ep = mt7921u_tid_to_usb_ep(tid);
    return MT_OK;
}

mt_status_t mt7921u_build_usb_mgmt_tx(
    const uint8_t *frame,
    size_t frame_len,
    const mt7921u_mgmt_tx_opts_t *opts,
    uint8_t *out_buf,
    size_t out_cap,
    size_t *out_len,
    mt_usb_out_ep_t *out_ep
)
{
    if (frame == NULL || opts == NULL || out_buf == NULL || out_len == NULL || out_ep == NULL ||
        frame_len < 24u || frame_len > 2304u) {
        return MT_ERR_INVALID_ARG;
    }
    const size_t total_len = mt7921u_usb_tx_size(frame_len);
    if (out_cap < total_len) {
        return MT_ERR_BUFFER_TOO_SMALL;
    }

    const uint16_t fc = mt_get_le16(frame);
    mt7921u_txd_params_t txp;
    memset(&txp, 0, sizeof(txp));
    txp.frame_len = (uint16_t)frame_len;
    txp.wlan_idx = opts->wlan_idx;
    txp.q_idx = MT_LMAC_Q_ALTX0;
    txp.own_mac_idx = opts->own_mac_idx;
    txp.frame_type = (uint8_t)((fc >> 2u) & 0x3u);
    txp.sub_type = (uint8_t)((fc >> 4u) & 0xfu);
    txp.hdr_format = MT_HDR_FORMAT_802_11;
    txp.hdr_len = 24u;
    txp.is_multicast = (frame[4] & 0x01u) != 0u;
    txp.protect_frame = opts->protect;
    txp.fixed_rate = true;
    txp.is_2ghz = opts->is_2ghz;
    txp.num_antennas = opts->num_antennas;
    /* ADDBA request: category 3, action 0; the TID is in the parameter set. */
    if (txp.sub_type == 13u && frame_len >= 24u + 9u && frame[24] == 3u && frame[25] == 0u) {
        txp.add_ba_req = true;
        txp.tid = (uint8_t)((mt_get_le16(frame + 24u + 3u) >> 2u) & 0x07u);
    }

    mt_status_t st = mt7921u_encode_txd(&txp, out_buf + MT_USB_HDR_SIZE);
    if (st != MT_OK) {
        return st;
    }
    uint8_t *dst = out_buf + MT_USB_TX_HEADROOM;
    memcpy(dst, frame, frame_len);
    if (opts->protect) {
        dst[1] |= 0x40u; /* Protected Frame */
    }
    finish_usb_frame(out_buf, frame_len, total_len);
    *out_len = total_len;
    *out_ep = MT_EP_OUT_AC_VO;
    return MT_OK;
}

bool mt7921u_rx_accept_plaintext(
    uint16_t ethertype,
    bool is_multicast,
    bool key_installed,
    const mt_wdi_privacy_exemption_list_t *exemptions
)
{
    if (exemptions != NULL) {
        const uint32_t want = is_multicast ? MT_WDI_EXEMPT_PACKET_MULTICAST : MT_WDI_EXEMPT_PACKET_UNICAST;
        for (uint32_t i = 0u; i < exemptions->count && i < MT_WDI_MAX_PRIVACY_EXEMPTIONS; i++) {
            const mt_wdi_privacy_exemption_t *ex = &exemptions->entries[i];
            if (ex->ether_type != ethertype || (ex->packet_type & want) == 0u) {
                continue;
            }
            if (ex->action_type == MT_WDI_EXEMPT_ALWAYS ||
                (ex->action_type == MT_WDI_EXEMPT_ON_KEY_MAPPING_UNAVAIL && !key_installed)) {
                return true;
            }
        }
    }
    return !key_installed && ethertype == MT_ETH_TYPE_EAPOL;
}

static const uint8_t g_rfc1042[6] = { 0xaau, 0xaau, 0x03u, 0x00u, 0x00u, 0x00u };
static const uint8_t g_bridge_tunnel[6] = { 0xaau, 0xaau, 0x03u, 0x00u, 0x00u, 0xf8u };

mt_status_t mt7921u_rx_to_ethernet(
    const uint8_t *payload,
    size_t payload_len,
    const mt7921u_rxd_info_t *info,
    uint8_t *out_eth,
    size_t out_cap,
    size_t *out_len
)
{
    if (payload == NULL || info == NULL || out_eth == NULL || out_len == NULL) {
        return MT_ERR_INVALID_ARG;
    }
    if (info->is_fragment) {
        return MT_ERR_UNSUPPORTED;
    }

    if (info->hdr_translated_8023) {
        if (payload_len < MT_ETH_HDR_LEN) {
            return MT_ERR_BAD_FORMAT;
        }
        /* After a VLAN tag the hardware inserts two extra bytes holding the data length. */
        if (info->hdr_trans_error && payload_len >= 20u && mt_get_be16(payload + 12u) == 0x8100u) {
            const size_t total = payload_len - 2u;
            if (total > out_cap) {
                return MT_ERR_BUFFER_TOO_SMALL;
            }
            memcpy(out_eth, payload, 16u);
            memcpy(out_eth + 16u, payload + 18u, payload_len - 18u);
            *out_len = total;
            return MT_OK;
        }
        if (payload_len > out_cap) {
            return MT_ERR_BUFFER_TOO_SMALL;
        }
        memcpy(out_eth, payload, payload_len);
        *out_len = payload_len;
        return MT_OK;
    }

    /* Native 802.11 data frame, already decrypted and without IV and MIC. */
    if (payload_len < 24u) {
        return MT_ERR_BAD_FORMAT;
    }
    const uint16_t fc = mt_get_le16(payload);
    if (((fc >> 2u) & 0x3u) != 2u || (fc & 0x0040u) != 0u) {
        return MT_ERR_UNSUPPORTED; /* not data, or a null-function subtype */
    }
    const bool to_ds = (fc & 0x0100u) != 0u;
    const bool from_ds = (fc & 0x0200u) != 0u;
    if (to_ds || !from_ds) {
        return MT_ERR_UNSUPPORTED; /* a station receives only from-DS frames */
    }
    size_t hdr = 24u;
    if ((fc & 0x0080u) != 0u) {
        hdr += 2u;
        if ((fc & 0x8000u) != 0u) {
            hdr += 4u; /* HT control */
        }
    }
    if (info->is_amsdu) {
        hdr += 2u; /* alignment bytes the hardware leaves between header and subframe */
    }
    if (payload_len < hdr + 8u) {
        return MT_ERR_BAD_FORMAT;
    }

    const uint8_t *llc = payload + hdr;
    size_t body_len = payload_len - hdr;
    memcpy(out_eth, payload + 4u, 6u);        /* DA = address 1 */
    memcpy(out_eth + 6u, payload + 16u, 6u);  /* SA = address 3 */
    const uint16_t type = mt_get_be16(llc + 6u);
    const bool snap = (memcmp(llc, g_rfc1042, 6u) == 0 && type != 0x80f3u && type != 0x8137u) ||
                      memcmp(llc, g_bridge_tunnel, 6u) == 0;
    size_t pos = 12u;
    if (snap) {
        llc += 6u;
        body_len -= 6u;
    } else {
        if (out_cap < 14u || body_len >= MT_ETH_TYPE_MIN) {
            return MT_ERR_BUFFER_TOO_SMALL;
        }
        mt_put_be16(out_eth + 12u, (uint16_t)body_len);
        pos = 14u;
    }
    if (pos + body_len > out_cap) {
        return MT_ERR_BUFFER_TOO_SMALL;
    }
    memcpy(out_eth + pos, llc, body_len);
    *out_len = pos + body_len;
    return MT_OK;
}
