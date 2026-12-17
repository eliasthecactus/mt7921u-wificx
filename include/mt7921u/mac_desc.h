/*
 * SPDX-License-Identifier: BSD-3-Clause
 * Connac2 (MT7921U) TXD (TXWI) and RXD hardware descriptor encoders & decoders.
 */

#ifndef MT7921U_MAC_DESC_H
#define MT7921U_MAC_DESC_H

#include "types.h"

#define MT_TXD_BASE_SIZE            32u /* 8 DW */
#define MT_USB_TXD_SIZE             64u /* 16 DW (MT_SDIO_TXD_SIZE / MT_USB_TXD_SIZE) */
#define MT_RXD_BASE_SIZE            24u /* 6 DW */

/* TXD DW0 */
#define MT_TXD0_TX_BYTES            MT_GENMASK(15, 0)
#define MT_TXD0_ETH_TYPE_OFFSET     MT_GENMASK(22, 16)
#define MT_TXD0_PKT_FMT             MT_GENMASK(24, 23)
#define MT_TXD0_Q_IDX               MT_GENMASK(31, 25)

/* TXD DW1 */
#define MT_TXD1_WLAN_IDX            MT_GENMASK(9, 0)
#define MT_TXD1_VTA                 MT_BIT(10)
#define MT_TXD1_HDR_INFO            MT_GENMASK(15, 11)
#define MT_TXD1_ETH_802_3           MT_BIT(15)
#define MT_TXD1_HDR_FORMAT          MT_GENMASK(17, 16)
#define MT_TXD1_HDR_PAD             MT_GENMASK(19, 18)
#define MT_TXD1_TID                 MT_GENMASK(22, 20)
#define MT_TXD1_AMSDU               MT_BIT(23)
#define MT_TXD1_OWN_MAC             MT_GENMASK(29, 24)
#define MT_TXD1_TGID                MT_BIT(30)
#define MT_TXD1_LONG_FORMAT         MT_BIT(31)

/* TXD DW2 */
#define MT_TXD2_SUB_TYPE            MT_GENMASK(3, 0)
#define MT_TXD2_FRAME_TYPE          MT_GENMASK(5, 4)
#define MT_TXD2_MULTICAST           MT_BIT(10)
#define MT_TXD2_MAX_TX_TIME         MT_GENMASK(23, 16)
#define MT_TXD2_FIX_RATE            MT_BIT(31)

/* TXD DW3 */
#define MT_TXD3_NO_ACK              MT_BIT(0)
#define MT_TXD3_PROTECT_FRAME       MT_BIT(1)
#define MT_TXD3_TX_COUNT            MT_GENMASK(10, 6)
#define MT_TXD3_REM_TX_COUNT        MT_GENMASK(15, 11)
#define MT_TXD3_SEQ                 MT_GENMASK(27, 16)
#define MT_TXD3_BA_DISABLE          MT_BIT(28)
#define MT_TXD3_SW_POWER_MGMT       MT_BIT(29)
#define MT_TXD3_SN_VALID            MT_BIT(31)

/* TXD DW5 */
#define MT_TXD5_PID                 MT_GENMASK(7, 0)
#define MT_TXD5_TX_STATUS_FMT       MT_BIT(8)
#define MT_TXD5_TX_STATUS_MCU       MT_BIT(9)
#define MT_TXD5_TX_STATUS_HOST      MT_BIT(10)

/* TXD DW7 */
#define MT_TXD7_HW_AMSDU            MT_BIT(10)
#define MT_TXD7_SUB_TYPE            MT_GENMASK(19, 16)
#define MT_TXD7_TYPE                MT_GENMASK(21, 20)
#define MT_TXD7_IP_SUM              MT_BIT(28)
#define MT_TXD7_UDP_TCP_SUM         MT_BIT(29)

/* TX header formats */
typedef enum mt_tx_hdr_format {
    MT_HDR_FORMAT_802_3      = 0,
    MT_HDR_FORMAT_CMD_FMT    = 1,
    MT_HDR_FORMAT_802_11     = 2,
    MT_HDR_FORMAT_802_11_EXT = 3
} mt_tx_hdr_format_t;

/* TX packet format */
typedef enum mt_tx_pkt_fmt {
    MT_TX_PKT_CT  = 0,
    MT_TX_PKT_SF  = 1,
    MT_TX_PKT_CMD = 2,
    MT_TX_PKT_FW  = 3
} mt_tx_pkt_fmt_t;

/* RXD DW0 */
#define MT_RXD0_LENGTH              MT_GENMASK(15, 0)
#define MT_RXD0_PKT_FLAG            MT_GENMASK(19, 16)
#define MT_RXD0_PKT_TYPE            MT_GENMASK(31, 27)

/* RXD DW1 */
#define MT_RXD1_NORMAL_WLAN_IDX     MT_GENMASK(9, 0)
#define MT_RXD1_NORMAL_GROUP_1      MT_BIT(11)
#define MT_RXD1_NORMAL_GROUP_2      MT_BIT(12)
#define MT_RXD1_NORMAL_GROUP_3      MT_BIT(13)
#define MT_RXD1_NORMAL_GROUP_4      MT_BIT(14)
#define MT_RXD1_NORMAL_GROUP_5      MT_BIT(15)
#define MT_RXD1_NORMAL_SEC_MODE     MT_GENMASK(20, 16)
#define MT_RXD1_NORMAL_KEY_ID       MT_GENMASK(22, 21)
#define MT_RXD1_NORMAL_CM           MT_BIT(23)
#define MT_RXD1_NORMAL_CLM          MT_BIT(24)
#define MT_RXD1_NORMAL_ICV_ERR      MT_BIT(25)
#define MT_RXD1_NORMAL_TKIP_MIC_ERR MT_BIT(26)
#define MT_RXD1_NORMAL_FCS_ERR      MT_BIT(27)
#define MT_RXD1_NORMAL_BAND_IDX     MT_BIT(28)
#define MT_RXD1_NORMAL_SEC_DONE     MT_BIT(31)

/* RXD DW2 */
#define MT_RXD2_NORMAL_BSSID        MT_GENMASK(5, 0)
#define MT_RXD2_NORMAL_MAC_HDR_LEN  MT_GENMASK(12, 8)
#define MT_RXD2_NORMAL_HDR_TRANS    MT_BIT(13)
#define MT_RXD2_NORMAL_HDR_OFFSET   MT_GENMASK(15, 14)
#define MT_RXD2_NORMAL_TID          MT_GENMASK(19, 16)
#define MT_RXD2_NORMAL_MAX_LEN_ERR  MT_BIT(24)
#define MT_RXD2_NORMAL_NON_AMPDU    MT_BIT(30)

/* RXD DW3 */
#define MT_RXD3_NORMAL_CH_FREQ      MT_GENMASK(15, 8)

/* RXD DW4 */
#define MT_RXD4_NORMAL_PAYLOAD_FMT  MT_GENMASK(1, 0)

/* P-RXV DW1 RCPI fields */
#define MT_PRXV_RCPI0               MT_GENMASK(7, 0)
#define MT_PRXV_RCPI1               MT_GENMASK(15, 8)
#define MT_PRXV_RCPI2               MT_GENMASK(23, 16)
#define MT_PRXV_RCPI3               MT_GENMASK(31, 24)

/* RX packet types */
typedef enum mt_rx_pkt_type {
    MT_RX_PKT_TXS           = 0x00,
    MT_RX_PKT_TXRXV         = 0x01,
    MT_RX_PKT_NORMAL        = 0x02,
    MT_RX_PKT_RX_DUP_RFB    = 0x03,
    MT_RX_PKT_RX_TMR        = 0x04,
    MT_RX_PKT_RETRIEVE      = 0x05,
    MT_RX_PKT_TXRX_NOTIFY   = 0x06,
    MT_RX_PKT_RX_EVENT      = 0x07,
    MT_RX_PKT_NORMAL_MCU    = 0x08,
    MT_RX_PKT_FW_MONITOR    = 0x0c
} mt_rx_pkt_type_t;

typedef struct mt7921u_txd_params {
    uint16_t frame_len;
    uint16_t wlan_idx;
    uint8_t q_idx;
    uint8_t own_mac_idx;
    uint8_t tid;
    uint8_t pid;
    uint8_t frame_type;
    uint8_t sub_type;
    mt_tx_hdr_format_t hdr_format;
    bool is_multicast;
    bool protect_frame;
    bool no_ack;
    bool request_tx_status;
    bool checksum_offload;
} mt7921u_txd_params_t;

typedef struct mt7921u_rxd_info {
    mt_rx_pkt_type_t pkt_type;
    uint16_t total_len;
    uint16_t wlan_idx;
    uint8_t bssid_idx;
    uint8_t band_idx;
    uint8_t channel_num;
    uint8_t tid;
    uint8_t sec_mode;
    bool hdr_translated_8023;
    bool decrypted;
    bool fcs_error;
    bool mic_error;
    bool is_amsdu;
    bool has_rssi;
    int8_t chain_rssi_dbm[4];
    uint32_t timestamp_us;
    size_t payload_offset;
    size_t payload_len;
} mt7921u_rxd_info_t;

/* Convert MediaTek RCPI byte to RSSI in dBm: (rcpi - 220) / 2. */
int8_t mt7921u_rcpi_to_rssi_dbm(uint8_t rcpi);

/* Encode a 64-byte Connac2 USB TXD (TXWI) into `out_txd[64]`. */
mt_status_t mt7921u_encode_txd(
    const mt7921u_txd_params_t *params,
    uint8_t out_txd[MT_USB_TXD_SIZE]
);

/* Parse a Connac2 RXD packet header (and Groups 1..5 if present). */
mt_status_t mt7921u_parse_rxd(
    const uint8_t *buf,
    size_t buf_len,
    mt7921u_rxd_info_t *out_info
);

#endif /* MT7921U_MAC_DESC_H */
