/*
 * SPDX-License-Identifier: BSD-3-Clause
 * Portable 802.3 datapath engine, WMM QoS mapping, privacy-exemption filter,
 * and fixed-capacity RX staging ring for NetAdapterCx integration.
 */

#ifndef MT7921U_DATAPATH_H
#define MT7921U_DATAPATH_H

#include "types.h"
#include "mac_desc.h"
#include "usb_proto.h"
#include "wdi_tlv.h"

#define MT_ETH_HDR_LEN             14u
#define MT_ETH_TYPE_EAPOL          0x888eu
#define MT_DATAPATH_MAX_FRAME_LEN  1600u
#define MT_RX_STAGING_RING_CAP     64u

typedef struct mt7921u_datapath_stats {
    uint64_t tx_packets;
    uint64_t tx_bytes;
    uint64_t tx_errors;
    uint64_t rx_packets;
    uint64_t rx_bytes;
    uint64_t rx_drops;
} mt7921u_datapath_stats_t;

typedef struct mt7921u_rx_frame_slot {
    uint16_t len;
    uint8_t data[MT_DATAPATH_MAX_FRAME_LEN];
} mt7921u_rx_frame_slot_t;

typedef struct mt7921u_rx_staging_ring {
    uint32_t head;
    uint32_t tail;
    uint32_t count;
    mt7921u_rx_frame_slot_t slots[MT_RX_STAGING_RING_CAP];
} mt7921u_rx_staging_ring_t;

typedef struct mt7921u_data_tx_opts {
    uint16_t wlan_idx;
    uint8_t own_mac_idx;
    uint8_t tid;
    uint8_t pid;
    bool link_encrypted;
    bool checksum_offload;
    const mt_wdi_privacy_exemption_list_t *exemptions;
} mt7921u_data_tx_opts_t;

/* Map 802.11 WMM TID (0..7) to MT7921U USB Bulk-OUT endpoint & LMAC AC queue */
mt_usb_out_ep_t mt7921u_tid_to_usb_ep(uint8_t tid);
uint8_t mt7921u_tid_to_lmac_q(uint8_t tid);

/* Return true if an 802.3 Ethernet frame should be hardware-encrypted */
bool mt7921u_eth_should_encrypt(
    const uint8_t *eth_frame,
    size_t eth_len,
    bool link_encrypted,
    const mt_wdi_privacy_exemption_list_t *exemptions
);

/*
 * Wrap an 802.3 Ethernet frame with a 64-byte Connac2 TXD + 4-byte USB header +
 * 4-byte aligned zero tail ready for Bulk-OUT submission.
 */
mt_status_t mt7921u_build_usb_data_tx(
    const uint8_t *eth_frame,
    size_t eth_len,
    const mt7921u_data_tx_opts_t *opts,
    uint8_t *out_buf,
    size_t out_cap,
    size_t *out_len,
    mt_usb_out_ep_t *out_ep
);

/* RX staging ring operations (caller holds lock in multi-threaded kernel context) */
void mt7921u_rx_ring_init(mt7921u_rx_staging_ring_t *ring);
mt_status_t mt7921u_rx_ring_push(mt7921u_rx_staging_ring_t *ring, const uint8_t *frame, size_t len);
mt_status_t mt7921u_rx_ring_pop(mt7921u_rx_staging_ring_t *ring, uint8_t *out_buf, size_t out_cap, size_t *out_len);
uint32_t mt7921u_rx_ring_count(const mt7921u_rx_staging_ring_t *ring);

#endif /* MT7921U_DATAPATH_H */
