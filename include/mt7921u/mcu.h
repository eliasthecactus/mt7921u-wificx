/*
 * SPDX-License-Identifier: BSD-3-Clause
 * Connac2 (MT7921U) MCU command/event descriptors, IDs, builders, and parsers.
 */

#ifndef MT7921U_MCU_H
#define MT7921U_MCU_H

#include "types.h"

/* MCU packet constants */
#define MT_MCU_PKT_ID                    0xa0u
#define MT_MCU_PQ_ID(port, q)            ((uint16_t)((((uint32_t)(port)) << 15u) | (((uint32_t)(q)) << 10u)))
#define MT_TX_PORT_IDX_MCU               1u
#define MT_TX_MCU_PORT_RX_Q0             0x20u
#define MT_TX_TYPE_CMD                   2u
#define MT_HDR_FORMAT_CMD                1u

/* MCU command bitfield encoding (matches Connac2 command dispatch classes) */
#define MT_MCU_CMD_FIELD_ID              MT_GENMASK(7, 0)
#define MT_MCU_CMD_FIELD_EXT_ID          MT_GENMASK(15, 8)
#define MT_MCU_CMD_FIELD_QUERY           MT_BIT(16)
#define MT_MCU_CMD_FIELD_UNI             MT_BIT(17)
#define MT_MCU_CMD_FIELD_CE              MT_BIT(18)
#define MT_MCU_CMD_FIELD_WA              MT_BIT(19)

#define MT_MCU_CMD(id)                   ((uint32_t)(id) & 0xffu)
#define MT_MCU_EXT_CMD(ext)              (0xedu | (((uint32_t)(ext) & 0xffu) << 8u))
#define MT_MCU_EXT_QUERY(ext)            (MT_MCU_EXT_CMD(ext) | MT_MCU_CMD_FIELD_QUERY)
#define MT_MCU_CE_CMD(id)                (MT_MCU_CMD_FIELD_CE | ((uint32_t)(id) & 0xffu))
#define MT_MCU_CE_QUERY(id)              (MT_MCU_CE_CMD(id) | MT_MCU_CMD_FIELD_QUERY)
#define MT_MCU_UNI_CMD(id)               (MT_MCU_CMD_FIELD_UNI | ((uint32_t)(id) & 0xffu))
#define MT_MCU_UNI_QUERY(id)             (MT_MCU_UNI_CMD(id) | MT_MCU_CMD_FIELD_QUERY)

/* Unified command option bits */
#define MT_MCU_UNI_OPT_ACK               MT_BIT(0)
#define MT_MCU_UNI_OPT_UNI_CMD           MT_BIT(1)
#define MT_MCU_UNI_OPT_SET               MT_BIT(2)
#define MT_MCU_UNI_OPT_EXT_ACK           (MT_MCU_UNI_OPT_ACK | MT_MCU_UNI_OPT_UNI_CMD | MT_MCU_UNI_OPT_SET)
#define MT_MCU_UNI_OPT_QUERY_ACK         (MT_MCU_UNI_OPT_ACK | MT_MCU_UNI_OPT_UNI_CMD)

/* Source-to-destination indices */
#define MT_MCU_S2D_H2N                   0u /* Host -> WM */
#define MT_MCU_S2D_C2N                   1u /* WA -> WM */
#define MT_MCU_S2D_H2C                   2u /* Host -> WA */
#define MT_MCU_S2D_H2CN                  3u /* Host -> WA + WM */

/* Set/Query field for legacy/CE/EXT commands */
#define MT_MCU_Q_QUERY                   0u
#define MT_MCU_Q_SET                     1u
#define MT_MCU_Q_NA                      3u

/* Legacy / firmware download MCU command IDs */
enum {
    MT_MCU_CMD_TARGET_ADDRESS_LEN_REQ = 0x01,
    MT_MCU_CMD_FW_START_REQ           = 0x02,
    MT_MCU_CMD_NIC_POWER_CTRL         = 0x04,
    MT_MCU_CMD_PATCH_START_REQ        = 0x05,
    MT_MCU_CMD_PATCH_FINISH_REQ       = 0x07,
    MT_MCU_CMD_PATCH_SEM_CONTROL      = 0x10,
    MT_MCU_CMD_EXT_CID                = 0xed,
    MT_MCU_CMD_FW_SCATTER             = 0xee,
    MT_MCU_CMD_RESTART_DL_REQ         = 0xef
};

/* Patch semaphore ops and firmware response codes */
enum {
    MT_PATCH_SEM_RELEASE = 0,
    MT_PATCH_SEM_GET     = 1
};

enum {
    MT_PATCH_NOT_DL_SEM_FAIL    = 0,
    MT_PATCH_IS_DL              = 1,
    MT_PATCH_NOT_DL_SEM_SUCCESS = 2,
    MT_PATCH_REL_SEM_SUCCESS    = 3
};

/* CE (offload) command IDs */
enum {
    MT_MCU_CE_CMD_START_HW_SCAN   = 0x03,
    MT_MCU_CE_CMD_SET_PS_PROFILE  = 0x05,
    MT_MCU_CE_CMD_SET_RX_FILTER   = 0x0a,
    MT_MCU_CE_CMD_SET_CHAN_DOMAIN = 0x0f,
    MT_MCU_CE_CMD_SET_BSS_ABORT   = 0x17,
    MT_MCU_CE_CMD_CANCEL_HW_SCAN  = 0x1b,
    MT_MCU_CE_CMD_SET_EDCA_PARMS  = 0x1d,
    MT_MCU_CE_CMD_SET_RATE_TX_POWER = 0x5d,
    MT_MCU_CE_CMD_GET_NIC_CAPAB   = 0x8a,
    MT_MCU_CE_CMD_REG_READ        = 0xc0,
    MT_MCU_CE_CMD_FWLOG_2_HOST    = 0xc5,
    MT_MCU_CE_CMD_CHIP_CONFIG     = 0xca
};

/* Extended command IDs */
enum {
    MT_MCU_EXT_CMD_EFUSE_ACCESS      = 0x01,
    MT_MCU_EXT_CMD_ID_RADIO_ON_OFF_CTRL = 0x05,
    MT_MCU_EXT_CMD_CHANNEL_SWITCH    = 0x08,
    MT_MCU_EXT_CMD_EFUSE_BUFFER_MODE = 0x21,
    MT_MCU_EXT_CMD_THERMAL_PROT      = 0x23,
    MT_MCU_EXT_CMD_THERMAL_CTRL      = 0x2c,
    MT_MCU_EXT_CMD_WTBL_UPDATE       = 0x32,
    MT_MCU_EXT_CMD_MAC_INIT_CTRL     = 0x46,
    MT_MCU_EXT_CMD_PROTECT_CTRL      = 0x3e,
    MT_MCU_EXT_CMD_RX_HDR_TRANS      = 0x47,
    MT_MCU_EXT_CMD_SET_RX_PATH       = 0x4e
};

/* EEPROM buffer mode constants */
enum {
    MT_EE_MODE_EFUSE  = 0,
    MT_EE_MODE_BUFFER = 1
};

enum {
    MT_EE_FORMAT_BIN      = 0,
    MT_EE_FORMAT_WHOLE    = 1,
    MT_EE_FORMAT_MULTIPLE = 2
};

/* Power save profile states (MCU_CE_CMD_SET_PS_PROFILE) */
enum {
    MT_PS_STATE_AWAKE   = 0,
    MT_PS_STATE_STATIC  = 1,
    MT_PS_STATE_DYNAMIC = 2
};

/* RX filter bit operation codes */
enum {
    MT_RX_FILTER_BIT_NONE = 0,
    MT_RX_FILTER_BIT_SET  = 1,
    MT_RX_FILTER_BIT_CLR  = 2
};

/* MT_WF_RFCR: beacons of other BSSes never reach the host, so beacon loss is detected in firmware */
#define MT_WF_RFCR_DROP_OTHER_BEACON      MT_BIT(11)

/* Unified DEV_INFO / BSS_INFO / STA_REC TLV tags & cipher IDs */
enum {
    MT_DEV_INFO_ACTIVE = 0
};

enum {
    MT_UNI_BSS_INFO_BASIC     = 0,
    MT_UNI_BSS_INFO_RLM       = 2,
    MT_UNI_BSS_INFO_BSS_COLOR = 4,
    MT_UNI_BSS_INFO_HE_BASIC  = 5,
    MT_UNI_BSS_INFO_QBSS      = 15,
    MT_UNI_BSS_INFO_BCNFT     = 22
};

enum {
    MT_STA_REC_BASIC    = 0x00,
    MT_STA_REC_RA       = 0x01,
    MT_STA_REC_BA       = 0x06,
    MT_STA_REC_STATE    = 0x07,
    MT_STA_REC_HT       = 0x09,
    MT_STA_REC_VHT      = 0x0a,
    MT_STA_REC_WTBL     = 0x0d,
    MT_STA_REC_HE       = 0x0e,
    MT_STA_REC_HW_AMSDU = 0x0f,
    MT_STA_REC_KEY_V2   = 0x11,
    MT_STA_REC_PHY      = 0x15,
    MT_STA_REC_HE_6G    = 0x17,
    MT_STA_REC_HE_V2    = 0x19
};

/* Nested WTBL TLVs inside MT_STA_REC_WTBL */
enum {
    MT_WTBL_GENERIC   = 0,
    MT_WTBL_RX        = 1,
    MT_WTBL_HT        = 2,
    MT_WTBL_VHT       = 3,
    MT_WTBL_HDR_TRANS = 6,
    MT_WTBL_BA        = 8,
    MT_WTBL_SMPS      = 13
};

enum {
    MT_WTBL_RESET_AND_SET = 1,
    MT_WTBL_SET           = 2
};

/* STA_REC_STATE values */
enum {
    MT_STA_STATE_NONE  = 0,
    MT_STA_STATE_AUTH  = 1,
    MT_STA_STATE_ASSOC = 2
};

enum {
    MT_BA_TYPE_ORIGINATOR = 1,
    MT_BA_TYPE_RECIPIENT  = 2
};

enum {
    MT_HIF_TYPE_SDIO = 0,
    MT_HIF_TYPE_USB  = 1,
    MT_HIF_TYPE_PCIE = 2
};

enum {
    MT_CONN_STATE_DISCONNECT  = 0,
    MT_CONN_STATE_CONNECT     = 1,
    MT_CONN_STATE_PORT_SECURE = 2
};

#define MT_CONNECTION_INFRA_STA           (MT_BIT(0) | MT_BIT(16))
#define MT_CONNECTION_INFRA_AP            (MT_BIT(1) | MT_BIT(16))

enum {
    MT_MCU_CIPHER_NONE         = 0,
    MT_MCU_CIPHER_WEP40        = 1,
    MT_MCU_CIPHER_WEP104       = 2,
    MT_MCU_CIPHER_WEP128       = 3,
    MT_MCU_CIPHER_TKIP         = 4,
    MT_MCU_CIPHER_AES_CCMP     = 5,
    MT_MCU_CIPHER_CCMP_256     = 6,
    MT_MCU_CIPHER_GCMP         = 7,
    MT_MCU_CIPHER_GCMP_256     = 8,
    MT_MCU_CIPHER_WAPI         = 9,
    MT_MCU_CIPHER_BIP_CMAC_128 = 10
};

#define MT_PHY_MODE_A                     MT_BIT(0)
#define MT_PHY_MODE_B                     MT_BIT(1)
#define MT_PHY_MODE_G                     MT_BIT(2)
#define MT_PHY_MODE_GN                    MT_BIT(3)
#define MT_PHY_MODE_AN                    MT_BIT(4)
#define MT_PHY_MODE_AC                    MT_BIT(5)
#define MT_PHY_MODE_AX_24G                MT_BIT(6)
#define MT_PHY_MODE_AX_5G                 MT_BIT(7)
#define MT_PHY_MODE_EXT_AX_6G             MT_BIT(0)

/* Unified command IDs */
enum {
    MT_MCU_UNI_CMD_DEV_INFO_UPDATE = 0x01,
    MT_MCU_UNI_CMD_BSS_INFO_UPDATE = 0x02,
    MT_MCU_UNI_CMD_STA_REC_UPDATE  = 0x03,
    MT_MCU_UNI_CMD_SUSPEND         = 0x05,
    MT_MCU_UNI_CMD_OFFLOAD         = 0x06,
    MT_MCU_UNI_CMD_HIF_CTRL        = 0x07
};

/* MCU Event IDs */
enum {
    MT_MCU_EVENT_GENERIC         = 0x01,
    MT_MCU_EVENT_MT_PATCH_SEM    = 0x04,
    MT_MCU_EVENT_LP_INFO         = 0x07,
    MT_MCU_EVENT_SCAN_DONE       = 0x0d,
    MT_MCU_EVENT_TX_DONE         = 0x0f,
    MT_MCU_EVENT_BSS_BEACON_LOSS = 0x13,
    MT_MCU_EVENT_SCHED_SCAN_DONE = 0x23,
    MT_MCU_EVENT_DBG_MSG         = 0x27,
    MT_MCU_EVENT_RSSI_NOTIFY     = 0x96,
    MT_MCU_EVENT_EXT             = 0xed,
    MT_MCU_EVENT_COREDUMP        = 0xf0
};

/* GET_NIC_CAPAB TLV tags */
enum {
    MT_NIC_CAP_TX_RESOURCE = 0x00,
    MT_NIC_CAP_HW_VER      = 0x05,
    MT_NIC_CAP_SW_VER      = 0x06,
    MT_NIC_CAP_MAC_ADDR    = 0x07,
    MT_NIC_CAP_PHY         = 0x08,
    MT_NIC_CAP_MAC         = 0x09,
    MT_NIC_CAP_6G          = 0x18,
    MT_NIC_CAP_CHIP_CAP    = 0x20
};

MT7921U_PACKED_BEGIN

/* Legacy / EXT / CE MCU TX descriptor (64 bytes) */
typedef struct mt7921u_mcu_txd {
    uint8_t txd[32];
    uint8_t len_le[2];
    uint8_t pq_id_le[2];
    uint8_t cid;
    uint8_t pkt_type;
    uint8_t set_query;
    uint8_t seq;
    uint8_t uc_d2b0_rev;
    uint8_t ext_cid;
    uint8_t s2d_index;
    uint8_t ext_cid_ack;
    uint8_t rsv[20];
} mt7921u_mcu_txd_t;

/* Unified MCU TX descriptor (48 bytes) */
typedef struct mt7921u_mcu_uni_txd {
    uint8_t txd[32];
    uint8_t len_le[2];
    uint8_t cid_le[2];
    uint8_t rsv;
    uint8_t pkt_type;
    uint8_t frag_n;
    uint8_t seq;
    uint8_t checksum_le[2];
    uint8_t s2d_index;
    uint8_t option;
    uint8_t rsv1[4];
} mt7921u_mcu_uni_txd_t;

/* MCU RX event / response header (36 bytes) */
typedef struct mt7921u_mcu_rxd {
    uint8_t rxd[24];
    uint8_t len_le[2];
    uint8_t pkt_type_id_le[2];
    uint8_t eid;
    uint8_t seq;
    uint8_t option;
    uint8_t rsv;
    uint8_t ext_eid;
    uint8_t rsv1[2];
    uint8_t s2d_index;
} mt7921u_mcu_rxd_t;

MT7921U_PACKED_END

MT7921U_STATIC_ASSERT(sizeof(mt7921u_mcu_txd_t) == 64, "mcu_txd must be 64 bytes");
MT7921U_STATIC_ASSERT(sizeof(mt7921u_mcu_uni_txd_t) == 48, "mcu_uni_txd must be 48 bytes");
MT7921U_STATIC_ASSERT(sizeof(mt7921u_mcu_rxd_t) == 36, "mcu_rxd must be 36 bytes");

/* Sequence tracker for MCU commands (1..15, wrapping, never 0) */
typedef struct mt7921u_mcu_seq {
    uint8_t current;
} mt7921u_mcu_seq_t;

/* Parsed MCU response header + payload slice */
typedef struct mt7921u_mcu_resp_view {
    uint8_t eid;
    uint8_t ext_eid;
    uint8_t seq;
    uint8_t option;
    uint8_t s2d_index;
    const uint8_t *payload;
    size_t payload_len;
} mt7921u_mcu_resp_view_t;

/* Decoded GET_NIC_CAPAB hardware capabilities (used to populate WiFiCx caps) */
typedef struct mt7921u_nic_capab {
    bool has_mac_addr;
    uint8_t mac_addr[6];
    bool has_2ghz;
    bool has_5ghz;
    bool has_6ghz;
    uint8_t nss;
    uint8_t antenna_mask;
    uint8_t max_bw;
    bool has_ht;
    bool has_vht;
    bool has_he;
    bool tx_ldpc;
    bool rx_ldpc;
    bool tx_stbc;
    bool rx_stbc;
    uint64_t chip_cap;
} mt7921u_nic_capab_t;

/* Generate next non-zero 4-bit MCU sequence number (1..15). */
uint8_t mt7921u_mcu_next_seq(mt7921u_mcu_seq_t *seq_gen);

/*
 * Build a complete USB-framed MCU command packet ready for Bulk-OUT submission.
 * Selects legacy (80 B) or unified (48 B) MCU TXD automatically based on `cmd`,
 * wraps with the 4-byte USB header and 4-byte-aligned + 4-byte zero tail,
 * and reports the target USB Bulk-OUT endpoint (`out_ep`).
 */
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
);

/* Convenience builders for firmware download MCU control commands */
mt_status_t mt7921u_mcu_build_patch_sem_cmd(
    mt7921u_mcu_seq_t *seq_gen,
    bool acquire,
    uint8_t *out_buf,
    size_t out_cap,
    size_t *out_len,
    uint8_t *out_seq
);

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
);

mt_status_t mt7921u_mcu_build_patch_finish_cmd(
    mt7921u_mcu_seq_t *seq_gen,
    uint8_t *out_buf,
    size_t out_cap,
    size_t *out_len,
    uint8_t *out_seq
);

mt_status_t mt7921u_mcu_build_fw_start_cmd(
    mt7921u_mcu_seq_t *seq_gen,
    uint32_t override_addr,
    uint32_t option,
    uint8_t *out_buf,
    size_t out_cap,
    size_t *out_len,
    uint8_t *out_seq
);

/* Parse a raw Connac2 MCU RXD packet and verify sequence matching if `expected_seq != 0`. */
mt_status_t mt7921u_mcu_parse_rxd(
    uint32_t cmd,
    const uint8_t *buf,
    size_t buf_len,
    uint8_t expected_seq,
    mt7921u_mcu_resp_view_t *out_view
);

/* Scan function flags (mt76_connac_hw_scan_req.scan_func) */
#define MT_SCAN_FUNC_RANDOM_MAC          MT_BIT(0)
#define MT_SCAN_FUNC_RNR_SCAN            MT_BIT(3)
#define MT_SCAN_FUNC_SPLIT_SCAN          MT_BIT(5)

/* Channel switch reasons */
enum {
    MT_CH_SWITCH_NORMAL          = 0,
    MT_CH_SWITCH_SCAN            = 3,
    MT_CH_SWITCH_DFS             = 5,
    MT_CH_SWITCH_SCAN_BYPASS_DPD = 9
};

/* Channel bandwidth codes (CMD_CBW_*) */
enum {
    MT_CMD_CBW_20MHZ  = 0,
    MT_CMD_CBW_40MHZ  = 1,
    MT_CMD_CBW_80MHZ  = 2,
    MT_CMD_CBW_160MHZ = 3
};

/* Forward declarations */
struct mt7921u_radio_profile;
struct mt7921u_scan_req_params;
struct mt7921u_cipher_key_params;
struct mt7921u_ap_caps;
struct mt7921u_assoc_profile;
struct mt_wmm_ac;

/* Everything the firmware has to know about our link to one AP. */
typedef struct mt7921u_link_params {
    uint8_t bss_idx;
    uint8_t omac_idx;
    uint8_t band_idx;
    uint8_t wmm_idx;
    uint16_t bmc_wlan_idx;
    uint16_t sta_wlan_idx;
    uint8_t bssid[6];
    uint16_t aid;
    int8_t rssi_dbm;
    const mt7921u_nic_capab_t *nic;
    const struct mt7921u_ap_caps *ap;             /* may be NULL only when disconnecting */
    const struct mt7921u_assoc_profile *profile;  /* likewise */
} mt7921u_link_params_t;

typedef struct mt7921u_scan_done_info {
    uint8_t seq_num;
    uint8_t complete_channel_num;
    uint8_t current_state;
    uint32_t beacon_scan_num;
} mt7921u_scan_done_info_t;

typedef struct mt7921u_chan_switch_params {
    uint8_t control_ch;
    uint8_t center_ch;
    uint8_t bw;
    uint8_t tx_streams;
    uint8_t rx_streams;
    uint8_t switch_reason;
    uint8_t band_idx;
    uint8_t channel_band; /* 0 = 2.4G, 1 = 5G, 2 = 6G */
} mt7921u_chan_switch_params_t;

/* Parse the TLV response body of MCU_CE_CMD_GET_NIC_CAPAB. */
mt_status_t mt7921u_mcu_parse_nic_capab(
    const uint8_t *payload,
    size_t payload_len,
    mt7921u_nic_capab_t *out_cap
);

/* Phase 2 MT7921U MAC, radio, power-save, RX filter, and domain MCU command builders */
mt_status_t mt7921u_mcu_build_set_eeprom_cmd(
    mt7921u_mcu_seq_t *seq_gen,
    uint8_t *out_buf,
    size_t out_cap,
    size_t *out_len,
    uint8_t *out_seq
);

mt_status_t mt7921u_mcu_build_mac_enable_cmd(
    mt7921u_mcu_seq_t *seq_gen,
    uint8_t band_idx,
    bool enable,
    uint8_t *out_buf,
    size_t out_cap,
    size_t *out_len,
    uint8_t *out_seq
);

mt_status_t mt7921u_mcu_build_ps_profile_cmd(
    mt7921u_mcu_seq_t *seq_gen,
    uint8_t bss_idx,
    uint8_t ps_state,
    uint8_t *out_buf,
    size_t out_cap,
    size_t *out_len,
    uint8_t *out_seq
);

mt_status_t mt7921u_mcu_build_rx_filter_cmd(
    mt7921u_mcu_seq_t *seq_gen,
    uint32_t fif,
    uint8_t bit_op,
    uint32_t bit_map,
    uint8_t *out_buf,
    size_t out_cap,
    size_t *out_len,
    uint8_t *out_seq
);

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
);

mt_status_t mt7921u_mcu_build_channel_domain_cmd(
    mt7921u_mcu_seq_t *seq_gen,
    const struct mt7921u_radio_profile *profile,
    uint8_t *out_buf,
    size_t out_cap,
    size_t *out_len,
    uint8_t *out_seq
);

/* Translate Windows WDI packet filter bits into MT7921U FIF filter flags */
uint32_t mt7921u_wdi_filter_to_fif(uint32_t wdi_pkt_filter);

/* Phase 3 HW Scan & Channel Switch MCU builders/parsers */
mt_status_t mt7921u_mcu_build_hw_scan_cmd(
    mt7921u_mcu_seq_t *seq_gen,
    const struct mt7921u_scan_req_params *scan_req,
    uint8_t *out_buf,
    size_t out_cap,
    size_t *out_len,
    uint8_t *out_seq
);

mt_status_t mt7921u_mcu_build_cancel_hw_scan_cmd(
    mt7921u_mcu_seq_t *seq_gen,
    uint8_t scan_seq_num,
    uint8_t *out_buf,
    size_t out_cap,
    size_t *out_len,
    uint8_t *out_seq
);

mt_status_t mt7921u_mcu_parse_scan_done_event(
    const uint8_t *payload,
    size_t payload_len,
    mt7921u_scan_done_info_t *out_info
);

mt_status_t mt7921u_mcu_build_channel_switch_cmd(
    mt7921u_mcu_seq_t *seq_gen,
    const mt7921u_chan_switch_params_t *params,
    bool set_rx_path,
    uint8_t *out_buf,
    size_t out_cap,
    size_t *out_len,
    uint8_t *out_seq
);

/*
 * BSS and station records. All builders share the last four output parameters of the functions
 * above. `connected` follows the 802.11 association, not port authorization.
 */
#define MT_MCU_OUT_PARAMS uint8_t *out_buf, size_t out_cap, size_t *out_len, uint8_t *out_seq

/* BSS_INFO for our interface without a connection. Follows DEV_INFO, and precedes it when disabling. */
mt_status_t mt7921u_mcu_build_bss_init_cmd(
    mt7921u_mcu_seq_t *seq_gen, uint16_t bmc_wlan_idx, bool enable, MT_MCU_OUT_PARAMS);

/* Stop the firmware's power management of the BSS, once disconnected. */
mt_status_t mt7921u_mcu_build_bss_abort_cmd(mt7921u_mcu_seq_t *seq_gen, uint8_t bss_idx, MT_MCU_OUT_PARAMS);

/* A setting that the firmware takes as text. */
mt_status_t mt7921u_mcu_build_chip_config_cmd(mt7921u_mcu_seq_t *seq_gen, const char *text, MT_MCU_OUT_PARAMS);

/* Read a chip register through the firmware. */
mt_status_t mt7921u_mcu_build_reg_read_cmd(mt7921u_mcu_seq_t *seq_gen, uint32_t addr, MT_MCU_OUT_PARAMS);

/*
 * The country's transmit power limits. Every band needs several commands: call this with
 * `batch` = 0, 1, ... until it returns MT_ERR_UNSUPPORTED.
 */
mt_status_t mt7921u_mcu_build_tx_power_cmd(
    mt7921u_mcu_seq_t *seq_gen, const mt7921u_nic_capab_t *nic, const struct mt7921u_radio_profile *profile,
    uint8_t band, uint32_t batch, MT_MCU_OUT_PARAMS);

mt_status_t mt7921u_mcu_build_bss_basic_cmd(
    mt7921u_mcu_seq_t *seq_gen, const mt7921u_link_params_t *link, bool connected, MT_MCU_OUT_PARAMS);

/* HE parameters and BSS colour; MT_ERR_UNSUPPORTED when the link does not use HE. */
mt_status_t mt7921u_mcu_build_bss_he_cmd(
    mt7921u_mcu_seq_t *seq_gen, const mt7921u_link_params_t *link, MT_MCU_OUT_PARAMS);

/* Operating channel of the BSS. */
mt_status_t mt7921u_mcu_build_bss_rlm_cmd(
    mt7921u_mcu_seq_t *seq_gen, const mt7921u_link_params_t *link, MT_MCU_OUT_PARAMS);

/* Start firmware beacon tracking, which reports MT_MCU_EVENT_BSS_BEACON_LOSS. */
mt_status_t mt7921u_mcu_build_bss_bcnft_cmd(
    mt7921u_mcu_seq_t *seq_gen, const mt7921u_link_params_t *link, MT_MCU_OUT_PARAMS);

/* The AP's station record. `state` is MT_STA_STATE_*; `newly` allocates the WTBL entry. */
mt_status_t mt7921u_mcu_build_sta_rec_cmd(
    mt7921u_mcu_seq_t *seq_gen, const mt7921u_link_params_t *link, bool enable, bool newly, uint8_t state,
    MT_MCU_OUT_PARAMS);

/* The record that receives broadcast and multicast frames and holds the group key. */
mt_status_t mt7921u_mcu_build_bmc_sta_rec_cmd(
    mt7921u_mcu_seq_t *seq_gen, const mt7921u_link_params_t *link, bool enable, MT_MCU_OUT_PARAMS);

/* For BIP the group data key `gtk` must be programmed together with the integrity key. */
mt_status_t mt7921u_mcu_build_key_cmd(
    mt7921u_mcu_seq_t *seq_gen, uint8_t bss_idx, uint16_t wlan_idx,
    const struct mt7921u_cipher_key_params *key, const struct mt7921u_cipher_key_params *gtk,
    MT_MCU_OUT_PARAMS);

/* A block-ack session takes two commands: the WTBL entry, then the station record. */
typedef struct mt7921u_ba_params {
    uint8_t bss_idx;
    uint16_t wlan_idx;
    uint8_t peer_addr[6];
    uint8_t tid;
    bool is_tx;
    bool enable;
    bool amsdu;
    uint16_t ssn;
    uint16_t win_size;
} mt7921u_ba_params_t;

mt_status_t mt7921u_mcu_build_wtbl_ba_cmd(
    mt7921u_mcu_seq_t *seq_gen, const mt7921u_ba_params_t *ba, MT_MCU_OUT_PARAMS);
mt_status_t mt7921u_mcu_build_sta_ba_cmd(
    mt7921u_mcu_seq_t *seq_gen, const mt7921u_ba_params_t *ba, MT_MCU_OUT_PARAMS);

/* EDCA parameters in ACI order (BE, BK, VI, VO). */
mt_status_t mt7921u_mcu_build_edca_cmd(
    mt7921u_mcu_seq_t *seq_gen, uint8_t bss_idx, uint8_t wmm_idx, bool qos, const struct mt_wmm_ac *wmm,
    MT_MCU_OUT_PARAMS);

mt_status_t mt7921u_mcu_build_rts_threshold_cmd(
    mt7921u_mcu_seq_t *seq_gen, uint32_t len_threshold, MT_MCU_OUT_PARAMS);

/*
 * Status of a command response. MT_ERR_SEQ_MISMATCH: the payload belongs to another command,
 * keep waiting. MT_ERR_FW_REJECTED: the firmware refused.
 */
mt_status_t mt7921u_mcu_check_response(uint32_t cmd, const uint8_t *payload, size_t payload_len);

/* Option flags in the header of a received MCU message */
#define MT_MCU_OPTION_UNI_EVENT           MT_BIT(1)
#define MT_MCU_OPTION_UNSOLICITED         MT_BIT(2)

/* Does this message announce an event instead of answering a command? */
bool mt7921u_mcu_is_unsolicited(const mt7921u_mcu_resp_view_t *view);

mt_status_t mt7921u_mcu_build_hif_suspend_cmd(
    mt7921u_mcu_seq_t *seq_gen,
    bool suspend,
    uint8_t *out_buf,
    size_t out_cap,
    size_t *out_len,
    uint8_t *out_seq
);

#endif /* MT7921U_MCU_H */
