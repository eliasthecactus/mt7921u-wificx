/*
 * SPDX-License-Identifier: BSD-3-Clause
 * Portable WDI message header and TLV codec for the WiFiCx control path.
 *
 * The driver never mixes these names with the WDK ones: every ID and enum value used on the
 * wire is defined here once, for both the host tests and the kernel build. wdi_commands.c
 * asserts them against dot11wificxintf.h wherever the WDK exposes a C name.
 */

#ifndef MT7921U_WDI_TLV_H
#define MT7921U_WDI_TLV_H

#include "types.h"
#include "radio_caps.h"

#define MT_WDI_MSG_HDR_SIZE        16u
#define MT_WDI_TLV_HDR_SIZE        4u
#define MT_WDI_PORT_ID_ADAPTER     0xffffu

#define MT_WDI_VERSION(maj, min, sub) (((uint32_t)(maj) << 16) | ((uint32_t)(min) << 8) | (uint32_t)(sub))

/* Command message IDs */
#define MT_WDI_MSG_SCAN                        4u
#define MT_WDI_MSG_CONNECT                     6u
#define MT_WDI_MSG_DOT11_RESET                 7u
#define MT_WDI_MSG_DISCONNECT                  8u
#define MT_WDI_MSG_SET_RADIO_STATE             11u
#define MT_WDI_MSG_SET_POWER_STATE             19u
#define MT_WDI_MSG_SET_PRIVACY_EXEMPTION_LIST  28u
#define MT_WDI_MSG_SET_ADD_CIPHER_KEYS         29u
#define MT_WDI_MSG_SET_DELETE_CIPHER_KEYS      30u
#define MT_WDI_MSG_SET_DEFAULT_KEY_ID          31u
#define MT_WDI_MSG_SET_CONNECTION_QUALITY      32u
#define MT_WDI_MSG_GET_STATISTICS              34u
#define MT_WDI_MSG_SET_RECEIVE_PACKET_FILTER   36u
#define MT_WDI_MSG_GET_BSS_ENTRY_LIST          47u
#define MT_WDI_MSG_ABORT_TASK                  75u
#define MT_WDI_MSG_GET_AUTO_POWER_SAVE         78u
#define MT_WDI_MSG_SET_AUTO_POWER_SAVE         77u
#define MT_WDI_MSG_SET_MULTICAST_LIST          81u
#define MT_WDI_MSG_SET_ADAPTER_CONFIGURATION   85u
#define MT_WDI_MSG_CHANGE_OPERATION_MODE       90u
#define MT_WDI_MSG_DELETE_PEER_STATE           92u
#define MT_WDI_MSG_SET_FLUSH_BSS_ENTRY         97u
#define MT_WDI_MSG_ROAM                        100u
#define MT_WDI_MSG_SET_END_DWELL_TIME          125u
#define MT_WDI_MSG_SET_NEIGHBOR_REPORT_ENTRIES 128u
#define MT_WDI_MSG_SET_SAE_AUTH_PARAMS         135u

/* Indication message IDs */
#define MT_WDI_IND_DISCONNECT_COMPLETE            21u
#define MT_WDI_IND_SET_RADIO_STATE_COMPLETE       22u
#define MT_WDI_IND_DISASSOCIATION                 51u
#define MT_WDI_IND_ROAMING_NEEDED                 52u
#define MT_WDI_IND_LINK_STATE_CHANGE              53u
#define MT_WDI_IND_SCAN_COMPLETE                  60u
#define MT_WDI_IND_BSS_ENTRY_LIST                 62u
#define MT_WDI_IND_DOT11_RESET_COMPLETE           63u
#define MT_WDI_IND_CONNECT_COMPLETE               64u
#define MT_WDI_IND_RADIO_STATUS                   67u
#define MT_WDI_IND_ASSOCIATION_RESULT             76u
#define MT_WDI_IND_CHANGE_OPERATION_MODE_COMPLETE 91u
#define MT_WDI_IND_ROAM_COMPLETE                  101u
#define MT_WDI_IND_FIRMWARE_STALLED               121u
#define MT_WDI_IND_SAE_AUTH_PARAMS_NEEDED         134u

/* TLV type IDs */
#define MT_WDI_TLV_BSSID                          0x0002u
#define MT_WDI_TLV_VENDOR_SPECIFIC_IE             0x0005u
#define MT_WDI_TLV_SCAN_MODE                      0x0006u
#define MT_WDI_TLV_SCAN_DWELL_TIME                0x0007u
#define MT_WDI_TLV_BSS_ENTRY                      0x0008u
#define MT_WDI_TLV_PROBE_RESPONSE_FRAME           0x0009u
#define MT_WDI_TLV_BEACON_FRAME                   0x000au
#define MT_WDI_TLV_BSS_ENTRY_SIGNAL_INFO          0x000bu
#define MT_WDI_TLV_CANCEL_PARAMETERS              0x002bu
#define MT_WDI_TLV_BAND_CHANNEL                   0x002cu
#define MT_WDI_TLV_ASSOCIATION_RESULT_PARAMETERS  0x002du
#define MT_WDI_TLV_ASSOCIATION_REQUEST_FRAME      0x002eu
#define MT_WDI_TLV_ASSOCIATION_RESPONSE_FRAME     0x002fu
#define MT_WDI_TLV_BEACON_PROBE_RESPONSE          0x0030u
#define MT_WDI_TLV_CONNECT_PARAMETERS             0x0033u
#define MT_WDI_TLV_CONNECT_BSS_ENTRY              0x0034u
#define MT_WDI_TLV_ASSOCIATION_RESULT             0x0035u
#define MT_WDI_TLV_DISCONNECT_PARAMETERS          0x0036u
#define MT_WDI_TLV_DISCONNECT_DEAUTH_FRAME        0x0037u
#define MT_WDI_TLV_DISCONNECT_DISASSOC_FRAME      0x0038u
#define MT_WDI_TLV_BANDID                         0x0039u
#define MT_WDI_TLV_BSS_ENTRY_CHANNEL_INFO         0x003au
#define MT_WDI_TLV_SSID                           0x003bu
#define MT_WDI_TLV_AUTH_ALGO_LIST                 0x003cu
#define MT_WDI_TLV_MULTICAST_CIPHER_ALGO_LIST     0x003du
#define MT_WDI_TLV_UNICAST_CIPHER_ALGO_LIST       0x003eu
#define MT_WDI_TLV_CONNECTION_SETTINGS            0x003fu
#define MT_WDI_TLV_EXTRA_ASSOCIATION_REQUEST_IES  0x0040u
#define MT_WDI_TLV_CHANNEL_INFO_LIST              0x0041u
#define MT_WDI_TLV_POWER_STATE                    0x0044u
#define MT_WDI_TLV_SET_AUTO_POWER_SAVE            0x0045u
#define MT_WDI_TLV_PACKET_FILTER_PARAMETERS       0x0047u
#define MT_WDI_TLV_PRIVACY_EXEMPTION_ENTRY        0x0048u
#define MT_WDI_TLV_PEER_MAC_ADDRESS               0x004cu
#define MT_WDI_TLV_CIPHER_KEY_ID                  0x004du
#define MT_WDI_TLV_CIPHER_KEY_TYPE_INFO           0x004eu
#define MT_WDI_TLV_CIPHER_KEY_RSC                 0x004fu
#define MT_WDI_TLV_CIPHER_KEY_CCMP_KEY            0x0050u
#define MT_WDI_TLV_CIPHER_KEY_BIP_KEY             0x0051u
#define MT_WDI_TLV_SET_CIPHER_KEY_INFO            0x0052u
#define MT_WDI_TLV_DELETE_CIPHER_KEY_INFO         0x0053u
#define MT_WDI_TLV_DEFAULT_TX_KEY_ID_PARAMETERS   0x0054u
#define MT_WDI_TLV_LINK_STATE_CHANGE_PARAMETERS   0x0056u
#define MT_WDI_TLV_PHY_TYPE_LIST                  0x0069u
#define MT_WDI_TLV_MULTICAST_LIST                 0x006au
#define MT_WDI_TLV_OPERATION_MODE                 0x0095u
#define MT_WDI_TLV_CONFIGURED_MAC_ADDRESS         0x0099u
#define MT_WDI_TLV_PMKID                          0x009fu
#define MT_WDI_TLV_RADIO_STATE_PARAMETERS         0x00a0u
#define MT_WDI_TLV_RADIO_STATE                    0x00a1u
#define MT_WDI_TLV_DOT11_RESET_PARAMETERS         0x00a2u
#define MT_WDI_TLV_CONNECTION_QUALITY_PARAMETERS  0x00a3u
#define MT_WDI_TLV_MAC_STATISTICS                 0x00a6u
#define MT_WDI_TLV_PHY_STATISTICS                 0x00a7u
#define MT_WDI_TLV_GET_AUTO_POWER_SAVE            0x00b3u
#define MT_WDI_TLV_BAND_ID_LIST                   0x00b6u
#define MT_WDI_TLV_BSS_ENTRY_AGE_INFO             0x00bau
#define MT_WDI_TLV_DISASSOC_INDICATION_PARAMETERS 0x00bcu
#define MT_WDI_TLV_SET_POWER_DX_REASON            0x0103u
#define MT_WDI_TLV_CHANNEL_NUMBER                 0x0121u
#define MT_WDI_TLV_AUTHENTICATION_RESPONSE_FRAME  0x0124u
#define MT_WDI_TLV_CIPHER_KEY_GCMP_KEY            0x012fu
#define MT_WDI_TLV_SAE_INDICATION_TYPE            0x014bu
#define MT_WDI_TLV_SAE_STATUS                     0x014cu
#define MT_WDI_TLV_SAE_COMMIT_FRAME               0x014du
#define MT_WDI_TLV_SAE_CONFIRM_FRAME              0x014eu
#define MT_WDI_TLV_SAE_REQUEST_TYPE               0x014fu
#define MT_WDI_TLV_SAE_COMMIT_PARAMS              0x0150u
#define MT_WDI_TLV_SAE_CONFIRM_PARAMS             0x0151u
#define MT_WDI_TLV_SAE_FINITE_CYCLIC_GROUP        0x0152u
#define MT_WDI_TLV_SAE_SCALAR                     0x0153u
#define MT_WDI_TLV_SAE_ELEMENT                    0x0154u
#define MT_WDI_TLV_SAE_ANTI_CLOGGING_TOKEN        0x0155u
#define MT_WDI_TLV_SAE_SEND_CONFIRM               0x0156u
#define MT_WDI_TLV_SAE_CONFIRM                    0x0157u
#define MT_WDI_TLV_CIPHER_KEY_GCMP_256_KEY        0x0164u
#define MT_WDI_TLV_CIPHER_KEY_BIP_GMAC_256_KEY    0x0165u
#define MT_WDI_TLV_6_GHZ_BAND_CHANNEL             0x016du
#define MT_WDI_TLV_SAE_REJECTED_GROUPS            0x016fu
#define MT_WDI_TLV_LINK_INFO                      0x0204u
#define MT_WDI_TLV_SAE_STATUS_CODE                0x0208u

/* WDI_CIPHER_KEY_DIRECTION */
#define MT_WDI_KEY_DIRECTION_INBOUND      1u
#define MT_WDI_KEY_DIRECTION_OUTBOUND     2u
#define MT_WDI_KEY_DIRECTION_BOTH         3u

/* WDI_BAND_ID */
#define MT_WDI_BAND_ID_2400               1u
#define MT_WDI_BAND_ID_5000               2u
#define MT_WDI_BAND_ID_6000               5u

/* WDI_SCAN_TYPE */
#define MT_WDI_SCAN_TYPE_ACTIVE           1u
#define MT_WDI_SCAN_TYPE_PASSIVE          2u
#define MT_WDI_SCAN_TYPE_AUTO             3u

/* NDIS_DEVICE_POWER_STATE, carried by SET_POWER_STATE */
#define MT_WDI_POWER_D0                   1u
#define MT_WDI_POWER_D3                   4u

/* WDI_PACKET_FILTER_TYPE (the NDIS packet filter values) */
#define MT_WDI_PKT_FILTER_DIRECTED        0x00000001u
#define MT_WDI_PKT_FILTER_MULTICAST       0x00000002u
#define MT_WDI_PKT_FILTER_ALL_MULTICAST   0x00000004u
#define MT_WDI_PKT_FILTER_BROADCAST       0x00000008u
#define MT_WDI_PKT_FILTER_PROMISCUOUS     0x00000020u
#define MT_WDI_PKT_FILTER_80211_RAW_DATA  0x00010000u
#define MT_WDI_PKT_FILTER_80211_RAW_MGMT  0x00400000u

/* WDI_EXEMPTION_ACTION_TYPE / WDI_EXEMPTION_PACKET_TYPE */
#define MT_WDI_EXEMPT_NONE                0u
#define MT_WDI_EXEMPT_ALWAYS              1u
#define MT_WDI_EXEMPT_ON_KEY_MAPPING_UNAVAIL 2u
#define MT_WDI_EXEMPT_PACKET_UNICAST      1u
#define MT_WDI_EXEMPT_PACKET_MULTICAST    2u
#define MT_WDI_EXEMPT_PACKET_BOTH         3u

/* WDI_ASSOC_STATUS */
#define MT_WDI_ASSOC_STATUS_SUCCESS              0u
#define MT_WDI_ASSOC_STATUS_FAILURE              1u
#define MT_WDI_ASSOC_STATUS_UNREACHABLE          2u
#define MT_WDI_ASSOC_STATUS_RADIO_OFF            3u
#define MT_WDI_ASSOC_STATUS_ABORTED              5u
#define MT_WDI_ASSOC_STATUS_CANDIDATES_EXHAUSTED 6u
#define MT_WDI_ASSOC_STATUS_BY_HOST              7u
#define MT_WDI_ASSOC_STATUS_ROAMING_ASSOC_LOST   11u
#define MT_WDI_ASSOC_STATUS_PEER_DEAUTH          13u
#define MT_WDI_ASSOC_STATUS_PEER_DISASSOC        14u
#define MT_WDI_ASSOC_STATUS_NO_AUTH_RESPONSE     41u
#define MT_WDI_ASSOC_STATUS_AUTH_FAILED_BY_PEER  44u
#define MT_WDI_ASSOC_STATUS_NO_ASSOC_RESPONSE    51u
#define MT_WDI_ASSOC_STATUS_ASSOC_FAILED_BY_PEER 54u
#define MT_WDI_ASSOC_STATUS_DEVICE_RESET         60u
#define MT_WDI_ASSOC_STATUS_UNABLE_TO_MAINTAIN   61u
#define MT_WDI_ASSOC_STATUS_NOT_VISIBLE          62u

/* WDI_DS_INFO */
#define MT_WDI_DS_UNKNOWN                 3u

/* DOT11_AUTH_ALGORITHM */
#define MT_DOT11_AUTH_OPEN                1u
#define MT_DOT11_AUTH_RSNA                6u
#define MT_DOT11_AUTH_RSNA_PSK            7u
#define MT_DOT11_AUTH_WPA3_SAE            9u
#define MT_DOT11_AUTH_WPA3_ENT            11u

/* DOT11_CIPHER_ALGORITHM */
#define MT_DOT11_CIPHER_NONE              0x00u
#define MT_DOT11_CIPHER_TKIP              0x02u
#define MT_DOT11_CIPHER_CCMP              0x04u
#define MT_DOT11_CIPHER_BIP               0x06u
#define MT_DOT11_CIPHER_GCMP              0x08u
#define MT_DOT11_CIPHER_GCMP_256          0x09u
#define MT_DOT11_CIPHER_CCMP_256          0x0au
#define MT_DOT11_CIPHER_BIP_GMAC_128      0x0bu
#define MT_DOT11_CIPHER_BIP_GMAC_256      0x0cu
#define MT_DOT11_CIPHER_BIP_CMAC_256      0x0du

/* WDI_PHY_TYPE */
#define MT_WDI_PHY_OFDM                   4u
#define MT_WDI_PHY_HRDSSS                 5u
#define MT_WDI_PHY_ERP                    6u
#define MT_WDI_PHY_HT                     7u
#define MT_WDI_PHY_VHT                    8u
#define MT_WDI_PHY_HE                     10u

/* WDI_SAE_INDICATION_TYPE / WDI_SAE_REQUEST_TYPE / WDI_SAE_STATUS */
#define MT_WDI_SAE_IND_COMMIT_PARAMS_NEEDED 0u
#define MT_WDI_SAE_IND_COMMIT_FRAME         1u
#define MT_WDI_SAE_IND_CONFIRM_FRAME        2u
#define MT_WDI_SAE_IND_ERROR                3u
#define MT_WDI_SAE_IND_CONFIRM_RESEND       4u
#define MT_WDI_SAE_REQ_COMMIT_PARAMS        0u
#define MT_WDI_SAE_REQ_CONFIRM_PARAMS       1u
#define MT_WDI_SAE_REQ_FAILURE              2u
#define MT_WDI_SAE_REQ_SUCCESS              3u
#define MT_WDI_SAE_REQ_COMMIT_H2E_PARAMS    4u
#define MT_WDI_SAE_STATUS_FAILURE           1u

#define MT_WDI_OPERATION_MODE_STA         1u

#define MT_WDI_MAX_PRIVACY_EXEMPTIONS     16u
#define MT_WDI_MAX_MULTICAST_ADDRS        32u

MT7921U_PACKED_BEGIN

/* Exact wire layout of WDI_MESSAGE_HEADER (16 bytes) */
typedef struct mt_wdi_msg_hdr_raw {
    uint8_t port_id_le[2];
    uint8_t reserved_le[2];
    uint8_t status_le[4];
    uint8_t transaction_id_le[4];
    uint8_t ihv_specific_id_le[4];
} mt_wdi_msg_hdr_raw_t;

/* Exact wire layout of WDI_TLV_HEADER (4 bytes) */
typedef struct mt_wdi_tlv_hdr_raw {
    uint8_t type_le[2];
    uint8_t length_le[2];
} mt_wdi_tlv_hdr_raw_t;

MT7921U_PACKED_END

MT7921U_STATIC_ASSERT(sizeof(mt_wdi_msg_hdr_raw_t) == 16, "WDI_MESSAGE_HEADER must be 16 bytes");
MT7921U_STATIC_ASSERT(sizeof(mt_wdi_tlv_hdr_raw_t) == 4, "WDI_TLV_HEADER must be 4 bytes");

typedef struct mt_wdi_msg_hdr {
    uint16_t port_id;
    uint16_t reserved;
    uint32_t status;
    uint32_t transaction_id;
    uint32_t ihv_specific_id;
} mt_wdi_msg_hdr_t;

typedef struct mt_wdi_tlv_view {
    uint16_t type;
    uint16_t length;
    const uint8_t *value;
} mt_wdi_tlv_view_t;

typedef struct mt_wdi_tlv_iter {
    const uint8_t *buf;
    size_t len;
    size_t pos;
} mt_wdi_tlv_iter_t;

typedef struct mt_wdi_tlv_writer {
    uint8_t *buf;
    size_t cap;
    size_t pos;
} mt_wdi_tlv_writer_t;

/* Decoded command parameters */
typedef struct mt_wdi_radio_state_req {
    bool software_radio_on;
} mt_wdi_radio_state_req_t;

typedef struct mt_wdi_power_state_req {
    uint32_t power_state; /* NDIS_DEVICE_POWER_STATE: 1 = D0 .. 4 = D3 */
    bool has_dx_reason;
    uint32_t dx_reason;
} mt_wdi_power_state_req_t;

typedef struct mt_wdi_privacy_exemption {
    uint16_t ether_type; /* host order */
    uint32_t action_type;
    uint32_t packet_type;
} mt_wdi_privacy_exemption_t;

typedef struct mt_wdi_privacy_exemption_list {
    uint32_t count;
    mt_wdi_privacy_exemption_t entries[MT_WDI_MAX_PRIVACY_EXEMPTIONS];
} mt_wdi_privacy_exemption_list_t;

typedef struct mt_wdi_multicast_list {
    uint32_t count;
    bool overflow; /* more addresses than entries: accept all multicast */
    uint8_t addrs[MT_WDI_MAX_MULTICAST_ADDRS][6];
} mt_wdi_multicast_list_t;

typedef struct mt_wdi_packet_filter_req {
    uint32_t filter_mask;
} mt_wdi_packet_filter_req_t;

typedef struct mt_wdi_cancel_req {
    uint32_t task_message_id;
    uint32_t transaction_id;
    uint16_t port_id;
} mt_wdi_cancel_req_t;

typedef struct mt_wdi_disconnect_req {
    uint8_t mac[6];
    uint16_t reason_code;
} mt_wdi_disconnect_req_t;

typedef struct mt_wdi_dot11_reset_req {
    bool set_default_mib;
    bool has_mac;
    uint8_t mac[6];
} mt_wdi_dot11_reset_req_t;

typedef struct mt_wdi_adapter_config_req {
    bool has_mac;
    uint8_t mac[6];
    bool has_band_list;
    bool band_disallowed[3]; /* indexed by mt_band_id_t */
} mt_wdi_adapter_config_req_t;

/* Pointers refer to the request buffer and are valid only while it is. */
typedef struct mt_wdi_sae_params_req {
    uint8_t bssid[6];
    uint32_t request_type;
    uint16_t group;
    uint16_t status_code; /* 802.11 status of the commit frame; 126 selects H2E */
    const uint8_t *scalar;
    uint16_t scalar_len;
    const uint8_t *element;
    uint16_t element_len;
    const uint8_t *token;
    uint16_t token_len;
    const uint8_t *rejected_groups;
    uint16_t rejected_groups_len;
    uint16_t send_confirm;
    const uint8_t *confirm;
    uint16_t confirm_len;
} mt_wdi_sae_params_req_t;

typedef struct mt_wdi_assoc_result {
    uint8_t bssid[6];
    uint32_t assoc_status;
    uint16_t dot11_status_code;
    bool reassociation;
    uint32_t auth_algo;
    uint32_t unicast_cipher;
    uint32_t multicast_cipher;
    uint32_t multicast_mgmt_cipher;
    bool port_authorized;
    bool wmm_enabled;
    mt_band_id_t band;
    uint32_t phy_type;
    const uint8_t *assoc_req_body;
    size_t assoc_req_body_len;
    const uint8_t *assoc_resp_body;
    size_t assoc_resp_body_len;
    const uint8_t *auth_resp_body;
    size_t auth_resp_body_len;
    const uint8_t *beacon_body;
    size_t beacon_body_len;
} mt_wdi_assoc_result_t;

typedef struct mt_wdi_link_state {
    uint8_t peer_mac[6];
    uint8_t local_mac[6];
    uint32_t tx_speed_kbps;
    uint32_t rx_speed_kbps;
    uint8_t link_quality;
    mt_band_id_t band;
    uint8_t channel_num;
    int32_t rssi_dbm;
    uint32_t bandwidth_mhz;
    uint32_t tx_mcs;
    uint32_t rx_mcs;
} mt_wdi_link_state_t;

typedef struct mt_wdi_statistics {
    uint8_t peer_mac[6];
    uint32_t phy_type;
    uint64_t tx_unicast;
    uint64_t rx_unicast;
    uint64_t rx_decrypt_ok;
    uint64_t rx_decrypt_fail;
    uint64_t tx_frames;
    uint64_t tx_multicast;
    uint64_t tx_failed;
    uint64_t rx_frames;
    uint64_t rx_multicast;
    uint64_t rx_fcs_errors;
} mt_wdi_statistics_t;

/* Message header parse/write */
mt_status_t mt_wdi_parse_msg_hdr(const uint8_t *buf, size_t len, mt_wdi_msg_hdr_t *out_hdr);
mt_status_t mt_wdi_write_msg_hdr(uint8_t *buf, size_t cap, const mt_wdi_msg_hdr_t *hdr);

/* TLV reader / iterator */
void mt_wdi_tlv_iter_init(mt_wdi_tlv_iter_t *iter, const uint8_t *tlv_buf, size_t tlv_len);
mt_status_t mt_wdi_tlv_iter_next(mt_wdi_tlv_iter_t *iter, mt_wdi_tlv_view_t *out_tlv, bool *out_has_more);
mt_status_t mt_wdi_tlv_find(const uint8_t *tlv_buf, size_t tlv_len, uint16_t target_type, mt_wdi_tlv_view_t *out_tlv);

/* TLV writer */
void mt_wdi_tlv_writer_init(mt_wdi_tlv_writer_t *w, uint8_t *buf, size_t cap);
mt_status_t mt_wdi_tlv_put(mt_wdi_tlv_writer_t *w, uint16_t type, const uint8_t *data, uint16_t len);
mt_status_t mt_wdi_tlv_put_u8(mt_wdi_tlv_writer_t *w, uint16_t type, uint8_t val);
mt_status_t mt_wdi_tlv_put_u16(mt_wdi_tlv_writer_t *w, uint16_t type, uint16_t val);
mt_status_t mt_wdi_tlv_put_u32(mt_wdi_tlv_writer_t *w, uint16_t type, uint32_t val);
mt_status_t mt_wdi_tlv_begin_container(mt_wdi_tlv_writer_t *w, uint16_t type, size_t *out_hdr_offset);
mt_status_t mt_wdi_tlv_end_container(mt_wdi_tlv_writer_t *w, size_t hdr_offset);

/* Band ID conversion; the decoder fails for bands this device does not have. */
uint32_t mt_wdi_band_from_mt(mt_band_id_t band);
bool mt_wdi_band_to_mt(uint32_t wdi_band, mt_band_id_t *out_band);

/* Command payload decoders (operate on the bytes after WDI_MESSAGE_HEADER) */
mt_status_t mt_wdi_decode_set_radio_state(const uint8_t *tlvs, size_t len, mt_wdi_radio_state_req_t *out);
mt_status_t mt_wdi_decode_set_power_state(const uint8_t *tlvs, size_t len, mt_wdi_power_state_req_t *out);
mt_status_t mt_wdi_decode_privacy_exemption_list(const uint8_t *tlvs, size_t len, mt_wdi_privacy_exemption_list_t *out);
mt_status_t mt_wdi_decode_multicast_list(const uint8_t *tlvs, size_t len, mt_wdi_multicast_list_t *out);
mt_status_t mt_wdi_decode_packet_filter(const uint8_t *tlvs, size_t len, mt_wdi_packet_filter_req_t *out);
mt_status_t mt_wdi_decode_cancel(const uint8_t *tlvs, size_t len, mt_wdi_cancel_req_t *out);
mt_status_t mt_wdi_decode_disconnect(const uint8_t *tlvs, size_t len, mt_wdi_disconnect_req_t *out);
mt_status_t mt_wdi_decode_dot11_reset(const uint8_t *tlvs, size_t len, mt_wdi_dot11_reset_req_t *out);
mt_status_t mt_wdi_decode_adapter_config(const uint8_t *tlvs, size_t len, mt_wdi_adapter_config_req_t *out);
mt_status_t mt_wdi_decode_default_key_id(const uint8_t *tlvs, size_t len, uint32_t *out_key_id);
mt_status_t mt_wdi_decode_operation_mode(const uint8_t *tlvs, size_t len, uint32_t *out_mode);
mt_status_t mt_wdi_decode_sae_params(const uint8_t *tlvs, size_t len, mt_wdi_sae_params_req_t *out);

struct mt7921u_scan_req_params;
struct mt7921u_bss_cache;
struct mt7921u_connect_params;
struct mt7921u_cipher_key_params;

mt_status_t mt_wdi_decode_scan_request(
    const uint8_t *tlvs,
    size_t len,
    struct mt7921u_scan_req_params *out_req
);

/* Decode WDI_TASK_CONNECT / WDI_TASK_ROAM, keeping every candidate BSS in the OS's order. */
mt_status_t mt_wdi_decode_connect_request(
    const uint8_t *tlvs,
    size_t len,
    struct mt7921u_connect_params *out_params
);

/* Decode every key of a SET_ADD_CIPHER_KEYS / SET_DELETE_CIPHER_KEYS request. */
mt_status_t mt_wdi_decode_cipher_keys(
    const uint8_t *tlvs,
    size_t len,
    bool is_install,
    struct mt7921u_cipher_key_params *out_keys,
    size_t max_keys,
    size_t *out_count
);

/*
 * Message builders. `hdr` is the header of the request being answered; pass NULL for an
 * unsolicited indication on `port_id` (transaction ID 0).
 */
mt_status_t mt_wdi_build_simple_response(
    const mt_wdi_msg_hdr_t *req_hdr,
    uint32_t wdi_status,
    uint8_t *out_buf,
    size_t out_cap,
    size_t *out_len
);

mt_status_t mt_wdi_build_radio_status_indication(
    uint16_t port_id,
    bool hw_radio_on,
    bool sw_radio_on,
    uint8_t *out_buf,
    size_t out_cap,
    size_t *out_len
);

/*
 * Build a BSS_ENTRY_LIST payload starting at cache entry `start_index`. `*out_next_index` is
 * where the following indication has to continue; it equals cache->count when all fitted.
 */
mt_status_t mt_wdi_build_bss_entry_list_indication(
    const mt_wdi_msg_hdr_t *hdr,
    uint16_t port_id,
    const struct mt7921u_bss_cache *cache,
    uint32_t start_index,
    uint8_t *out_buf,
    size_t out_cap,
    size_t *out_len,
    uint32_t *out_next_index
);

mt_status_t mt_wdi_build_assoc_result_indication(
    uint16_t port_id,
    uint32_t peer_version,
    const mt_wdi_assoc_result_t *result,
    uint8_t *out_buf,
    size_t out_cap,
    size_t *out_len
);

/* `frame_body` (optional) is the received deauth/disassoc body without its MAC header. */
mt_status_t mt_wdi_build_disassociation_indication(
    uint16_t port_id,
    const uint8_t bssid[6],
    uint32_t assoc_status,
    const uint8_t *frame_body,
    size_t frame_body_len,
    bool is_disassoc,
    uint8_t *out_buf,
    size_t out_cap,
    size_t *out_len
);

mt_status_t mt_wdi_build_link_state_indication(
    uint16_t port_id,
    uint32_t peer_version,
    const mt_wdi_link_state_t *link,
    uint8_t *out_buf,
    size_t out_cap,
    size_t *out_len
);

/* `frame_body` is the AP's authentication frame body for COMMIT_FRAME / CONFIRM_FRAME. */
mt_status_t mt_wdi_build_sae_params_needed_indication(
    uint16_t port_id,
    const uint8_t bssid[6],
    uint32_t indication_type,
    const uint8_t *frame_body,
    size_t frame_body_len,
    uint32_t sae_status,
    uint8_t *out_buf,
    size_t out_cap,
    size_t *out_len
);

mt_status_t mt_wdi_build_statistics_response(
    const mt_wdi_msg_hdr_t *req_hdr,
    const mt_wdi_statistics_t *stats,
    uint8_t *out_buf,
    size_t out_cap,
    size_t *out_len
);

mt_status_t mt_wdi_build_auto_power_save_response(
    const mt_wdi_msg_hdr_t *req_hdr,
    uint16_t beacon_interval_tu,
    uint8_t *out_buf,
    size_t out_cap,
    size_t *out_len
);

#endif /* MT7921U_WDI_TLV_H */
