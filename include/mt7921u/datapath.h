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
#define MT_ETH_TYPE_AARP           0x80f3u
#define MT_ETH_TYPE_IPX            0x8137u
#define MT_ETH_TYPE_MIN            0x0600u
#define MT_DATAPATH_MAX_FRAME_LEN  1600u

#define MT_RX_POOL_SLOTS           384u
#define MT_RX_NUM_TIDS             8u
#define MT_RX_REORDER_TIMEOUT_MS   100u
#define MT_RX_REORDER_TIMEOUT_AV_MS 40u /* voice and video, TID 4 and above */

typedef struct mt7921u_datapath_stats {
    uint64_t tx_packets;
    uint64_t tx_bytes;
    uint64_t tx_multicast;
    uint64_t tx_errors;
    uint64_t rx_packets;
    uint64_t rx_bytes;
    uint64_t rx_multicast;
    uint64_t rx_drops;
    uint64_t rx_fcs_errors;
    uint64_t rx_decrypt_ok;
    uint64_t rx_decrypt_errors;
    uint64_t rx_replays;
} mt7921u_datapath_stats_t;

/* ------------------------------------------------------------------ */
/* Transmit                                                            */
/* ------------------------------------------------------------------ */

typedef struct mt7921u_data_tx_opts {
    uint16_t wlan_idx;
    uint8_t own_mac_idx;
    uint8_t tid;
    bool qos;              /* the BSS uses WMM */
    bool protect;          /* a pairwise key is installed and the packet is not exempt */
    bool hw_amsdu;
    uint8_t bssid[6];      /* the last three are for the key handshake, see below */
    uint16_t min_rate;
    uint8_t num_antennas;
} mt7921u_data_tx_opts_t;

typedef struct mt7921u_mgmt_tx_opts {
    uint16_t wlan_idx;
    uint8_t own_mac_idx;
    bool protect;
    uint16_t rate;         /* from mt7921u_lowest_basic_rate */
    uint8_t num_antennas;
} mt7921u_mgmt_tx_opts_t;

/* Map 802.11 TID (0..7) to the USB bulk-OUT endpoint and the LMAC queue */
mt_usb_out_ep_t mt7921u_tid_to_usb_ep(uint8_t tid);
uint8_t mt7921u_tid_to_lmac_q(uint8_t tid);

/* Bytes needed on the bulk pipe for a frame of `frame_len` bytes. */
size_t mt7921u_usb_tx_size(size_t frame_len);

/*
 * Write the USB header and TXD in front of a frame that the caller already placed at
 * `buf + MT_USB_TX_HEADROOM`, and zero the tail. Lets the datapath copy a packet only once.
 *
 * The chip turns the Ethernet header into an 802.11 header, except for EAPOL: a key handshake must
 * not fail because the rate control tries a fast rate first, and only frames with an 802.11 header
 * can have a fixed rate. The function rewrites those in place, 20 bytes longer.
 */
#define MT_USB_TX_HEADROOM (MT_USB_HDR_SIZE + MT_USB_TXD_SIZE)
mt_status_t mt7921u_finish_usb_data_tx(
    uint8_t *buf,
    size_t cap,
    size_t eth_len,
    const mt7921u_data_tx_opts_t *opts,
    size_t *out_len,
    mt_usb_out_ep_t *out_ep
);

/*
 * Windows sends and expects data frames with an 802.11 header (the adapter's medium is native
 * 802.11), while the chip works with Ethernet frames. These two functions translate.
 */
#define MT_80211_DATA_HDR_LEN      24u
#define MT_80211_OVERHEAD          18u /* 802.11 and SNAP headers instead of an Ethernet header */

/*
 * Build the Ethernet header of the 802.11 data frame `frame`. `*payload_off` is where its payload
 * starts in `frame`, which is always at least MT_ETH_HDR_LEN.
 */
mt_status_t mt7921u_80211_to_ethernet(
    const uint8_t *frame,
    size_t len,
    uint8_t eth_hdr[MT_ETH_HDR_LEN],
    size_t *payload_off
);

/* Turn an Ethernet frame into an 802.11 data frame that comes from the access point `bssid`. */
mt_status_t mt7921u_ethernet_to_80211(
    const uint8_t *eth,
    size_t eth_len,
    const uint8_t bssid[6],
    uint8_t *out,
    size_t out_cap,
    size_t *out_len
);

/* Wrap an 802.11 management frame (sent at the lowest basic rate) for the bulk pipe. */
mt_status_t mt7921u_build_usb_mgmt_tx(
    const uint8_t *frame,
    size_t frame_len,
    const mt7921u_mgmt_tx_opts_t *opts,
    uint8_t *out_buf,
    size_t out_cap,
    size_t *out_len,
    mt_usb_out_ep_t *out_ep
);

/* ------------------------------------------------------------------ */
/* Receive: conversion, protection policy, reordering                  */
/* ------------------------------------------------------------------ */

/*
 * Decide whether a frame that arrived without encryption may be passed up. Before the pairwise
 * key exists only EAPOL and exempted ethertypes are; afterwards only exempted ones.
 */
bool mt7921u_rx_accept_plaintext(
    uint16_t ethertype,
    bool is_multicast,
    bool key_installed,
    const mt_wdi_privacy_exemption_list_t *exemptions
);

/*
 * Produce an Ethernet frame from a received data frame, whether or not the hardware already
 * translated its header. MT_ERR_UNSUPPORTED: not a data MSDU (null function, fragment, ...).
 */
mt_status_t mt7921u_rx_to_ethernet(
    const uint8_t *payload,
    size_t payload_len,
    const mt7921u_rxd_info_t *info,
    uint8_t *out_eth,
    size_t out_cap,
    size_t *out_len
);

/*
 * True for the first subframe of an A-MSDU that was made from a normal frame by flipping the
 * unprotected A-MSDU bit (CVE-2020-24588): an LLC header sits where the destination belongs.
 */
bool mt7921u_rx_amsdu_is_forged(const uint8_t *eth);

typedef struct mt7921u_rx_meta {
    bool is_multicast;
    bool reorder;          /* unicast QoS data that has a usable sequence number */
    uint8_t tid;
    uint16_t seq;          /* 12-bit sequence number */
    bool is_amsdu;
    bool amsdu_last;
    bool amsdu_first;
    bool check_pn;         /* decrypted with a CCMP/GCMP key */
    uint8_t key_id;
    uint64_t pn;
} mt7921u_rx_meta_t;

typedef struct mt7921u_rx_slot {
    uint16_t next;
    uint16_t len;
    mt7921u_rx_meta_t meta;
    uint8_t data[MT_DATAPATH_MAX_FRAME_LEN];
} mt7921u_rx_slot_t;

typedef struct mt7921u_rx_tid {
    bool active;
    bool started;          /* a frame from inside the window has arrived */
    bool amsdu_open;       /* the last subframe of `amsdu_seq` has not arrived yet */
    uint16_t amsdu_seq;
    uint16_t head_seq;     /* next sequence number to deliver */
    uint16_t win_size;
    uint16_t first;        /* buffered frames, ascending sequence number */
    uint64_t oldest_ms;
} mt7921u_rx_tid_t;

/*
 * Received frames on their way to the network stack: a pool of slots, one delivery queue and a
 * reorder window per block-ack session. About 620 KB; the caller holds a lock for every call.
 */
typedef struct mt7921u_rx_pool {
    uint16_t free_first;
    uint16_t ready_first;
    uint16_t ready_last;
    uint32_t ready_count;
    mt7921u_rx_tid_t tids[MT_RX_NUM_TIDS];
    uint64_t pairwise_pn[MT_RX_NUM_TIDS];
    uint64_t pairwise_mgmt_pn;
    uint64_t group_pn[4][MT_RX_NUM_TIDS];
    uint64_t igtk_pn[2];   /* key IDs 4 and 5 */
    uint64_t replays;
    mt7921u_rx_slot_t slots[MT_RX_POOL_SLOTS];
} mt7921u_rx_pool_t;

void mt7921u_rx_pool_init(mt7921u_rx_pool_t *pool);

/* Reserve a slot to receive into, or NULL when the stack is not keeping up. */
mt7921u_rx_slot_t *mt7921u_rx_pool_alloc(mt7921u_rx_pool_t *pool);
void mt7921u_rx_pool_free(mt7921u_rx_pool_t *pool, mt7921u_rx_slot_t *slot);

/* Hand over a filled slot (len, meta and data set): it is queued, reordered or dropped. */
void mt7921u_rx_pool_input(mt7921u_rx_pool_t *pool, mt7921u_rx_slot_t *slot, uint64_t now_ms);

/* Next frame to deliver, still owned by the pool until mt7921u_rx_pool_pop. */
const mt7921u_rx_slot_t *mt7921u_rx_pool_peek(const mt7921u_rx_pool_t *pool);
void mt7921u_rx_pool_pop(mt7921u_rx_pool_t *pool);

void mt7921u_rx_pool_ba_start(mt7921u_rx_pool_t *pool, uint8_t tid, uint16_t ssn, uint16_t win_size);
void mt7921u_rx_pool_ba_stop(mt7921u_rx_pool_t *pool, uint8_t tid);

/* A block-ack request: the sender has given up on everything before `ssn`. */
void mt7921u_rx_pool_bar(mt7921u_rx_pool_t *pool, uint8_t tid, uint16_t ssn);

/* Is any frame held back, so that mt7921u_rx_pool_tick must be called? */
bool mt7921u_rx_pool_holds(const mt7921u_rx_pool_t *pool);

/* Give up on missing frames that are overdue. Returns true when frames became ready. */
bool mt7921u_rx_pool_tick(mt7921u_rx_pool_t *pool, uint64_t now_ms);

/* Restart replay detection for a new key; `rsc` is the last packet number already used. */
void mt7921u_rx_pool_set_pairwise_key(mt7921u_rx_pool_t *pool, uint64_t rsc);
void mt7921u_rx_pool_set_group_key(mt7921u_rx_pool_t *pool, uint8_t key_id, uint64_t rsc);
void mt7921u_rx_pool_set_igtk(mt7921u_rx_pool_t *pool, uint8_t key_id, uint64_t rsc);

/* Was this 802.11 management frame protected with one of our keys, and is it not a replay? */
bool mt7921u_rx_pool_mgmt_is_protected(
    mt7921u_rx_pool_t *pool,
    const mt7921u_rxd_info_t *info,
    const uint8_t *frame,
    size_t len
);

/* Drop every queued frame, session and counter (disconnect, reset). */
void mt7921u_rx_pool_reset(mt7921u_rx_pool_t *pool);

#endif /* MT7921U_DATAPATH_H */
