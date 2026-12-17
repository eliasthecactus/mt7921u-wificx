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
    /* LMAC AC queues: AC0=BE/BK mapping matches Connac2 MT_LMAC_AC00..AC03 */
    switch (tid & 0x07u) {
    case 1u:
    case 2u:
        return 1u; /* BK */
    case 4u:
    case 5u:
        return 2u; /* VI */
    case 6u:
    case 7u:
        return 3u; /* VO */
    case 0u:
    case 3u:
    default:
        return 0u; /* BE */
    }
}

bool mt7921u_eth_should_encrypt(
    const uint8_t *eth_frame,
    size_t eth_len,
    bool link_encrypted,
    const mt_wdi_privacy_exemption_list_t *exemptions
)
{
    if (!link_encrypted || eth_frame == NULL || eth_len < MT_ETH_HDR_LEN) {
        return false;
    }

    uint16_t ethertype = mt_get_be16(eth_frame + 12u);
    bool is_mcast = ((eth_frame[0] & 0x01u) != 0u);

    /* Always keep 802.1X EAPOL (4-way handshake) exempt until explicitly protected */
    if (ethertype == MT_ETH_TYPE_EAPOL && exemptions == NULL) {
        return false;
    }

    if (exemptions != NULL) {
        for (uint32_t i = 0u; i < exemptions->count && i < MT_WDI_MAX_PRIVACY_EXEMPTIONS; i++) {
            const mt_wdi_privacy_exemption_t *ex = &exemptions->entries[i];
            if (ex->ether_type != ethertype) {
                continue;
            }
            if (ex->exempt_action_type == MT_WDI_EXEMPT_ALWAYS) {
                bool type_match = (ex->exempt_packet_type == MT_WDI_EXEMPT_PACKET_BOTH) ||
                                  (is_mcast && ex->exempt_packet_type == MT_WDI_EXEMPT_PACKET_MULTICAST) ||
                                  (!is_mcast && ex->exempt_packet_type == MT_WDI_EXEMPT_PACKET_UNICAST);
                if (type_match) {
                    return false;
                }
            }
        }
    }

    return true;
}

mt_status_t mt7921u_build_usb_data_tx(
    const uint8_t *eth_frame,
    size_t eth_len,
    const mt7921u_data_tx_opts_t *opts,
    uint8_t *out_buf,
    size_t out_cap,
    size_t *out_len,
    mt_usb_out_ep_t *out_ep
)
{
    if (eth_frame == NULL || opts == NULL || out_buf == NULL || out_len == NULL) {
        return MT_ERR_INVALID_ARG;
    }
    if (eth_len < MT_ETH_HDR_LEN || eth_len > MT_DATAPATH_MAX_FRAME_LEN) {
        return MT_ERR_INVALID_ARG;
    }

    size_t payload_len = MT_USB_TXD_SIZE + eth_len;
    size_t total_len = mt7921u_usb_calc_bulk_tx_size(payload_len);
    if (out_cap < total_len) {
        return MT_ERR_BUFFER_TOO_SMALL;
    }

    uint8_t tid = (uint8_t)(opts->tid & 0x07u);
    mt7921u_txd_params_t txp;
    memset(&txp, 0, sizeof(txp));
    txp.frame_len = (uint16_t)eth_len;
    txp.wlan_idx = opts->wlan_idx;
    txp.q_idx = mt7921u_tid_to_lmac_q(tid);
    txp.own_mac_idx = opts->own_mac_idx;
    txp.tid = tid;
    txp.pid = opts->pid;
    txp.hdr_format = MT_HDR_FORMAT_802_3;
    txp.is_multicast = ((eth_frame[0] & 0x01u) != 0u);
    txp.protect_frame = mt7921u_eth_should_encrypt(eth_frame, eth_len, opts->link_encrypted, opts->exemptions);
    txp.no_ack = txp.is_multicast;
    txp.checksum_offload = opts->checksum_offload;

    /* Write 4-byte LE USB header */
    uint32_t usb_hdr = mt_field_prep(MT_USB_HDR_TX_BYTES_MASK, (uint32_t)payload_len);
    mt_put_le32(out_buf, usb_hdr);

    /* Write 64-byte Connac2 TXD directly into out_buf + 4 */
    mt_status_t st = mt7921u_encode_txd(&txp, out_buf + MT_USB_HDR_SIZE);
    if (st != MT_OK) {
        return st;
    }

    /* Copy Ethernet frame payload */
    memcpy(out_buf + MT_USB_HDR_SIZE + MT_USB_TXD_SIZE, eth_frame, eth_len);

    /* Zero pad to 4-byte boundary + 4 zero terminator bytes */
    size_t tail_start = MT_USB_HDR_SIZE + payload_len;
    memset(out_buf + tail_start, 0, total_len - tail_start);

    *out_len = total_len;
    if (out_ep != NULL) {
        *out_ep = mt7921u_tid_to_usb_ep(tid);
    }
    return MT_OK;
}

void mt7921u_rx_ring_init(mt7921u_rx_staging_ring_t *ring)
{
    if (ring != NULL) {
        memset(ring, 0, sizeof(*ring));
    }
}

mt_status_t mt7921u_rx_ring_push(mt7921u_rx_staging_ring_t *ring, const uint8_t *frame, size_t len)
{
    if (ring == NULL || frame == NULL || len == 0u || len > MT_DATAPATH_MAX_FRAME_LEN) {
        return MT_ERR_INVALID_ARG;
    }
    if (ring->count >= MT_RX_STAGING_RING_CAP) {
        return MT_ERR_NO_MEM;
    }

    mt7921u_rx_frame_slot_t *slot = &ring->slots[ring->head];
    slot->len = (uint16_t)len;
    memcpy(slot->data, frame, len);

    ring->head = (ring->head + 1u) % MT_RX_STAGING_RING_CAP;
    ring->count++;
    return MT_OK;
}

mt_status_t mt7921u_rx_ring_pop(mt7921u_rx_staging_ring_t *ring, uint8_t *out_buf, size_t out_cap, size_t *out_len)
{
    if (ring == NULL || out_buf == NULL || out_len == NULL) {
        return MT_ERR_INVALID_ARG;
    }
    if (ring->count == 0u) {
        return MT_ERR_BAD_FORMAT;
    }

    const mt7921u_rx_frame_slot_t *slot = &ring->slots[ring->tail];
    if (out_cap < slot->len) {
        return MT_ERR_BUFFER_TOO_SMALL;
    }

    memcpy(out_buf, slot->data, slot->len);
    *out_len = slot->len;

    ring->tail = (ring->tail + 1u) % MT_RX_STAGING_RING_CAP;
    ring->count--;
    return MT_OK;
}

uint32_t mt7921u_rx_ring_count(const mt7921u_rx_staging_ring_t *ring)
{
    return (ring != NULL) ? ring->count : 0u;
}
