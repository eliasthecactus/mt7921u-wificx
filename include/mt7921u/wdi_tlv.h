/*
 * SPDX-License-Identifier: BSD-3-Clause
 * Portable WDI Message Header & TLV codec for WiFiCx control path.
 * Uses official WDK dot11wdi.h constants in kernel mode and matching fallbacks in host tests.
 */

#ifndef MT7921U_WDI_TLV_H
#define MT7921U_WDI_TLV_H

#include "types.h"

#define MT_WDI_MSG_HDR_SIZE        16u
#define MT_WDI_TLV_HDR_SIZE        4u
#define MT_WDI_PORT_ID_ADAPTER     0xffffu

/* WDI message IDs (use WDK dot11wdi.h symbols when building the Windows kernel driver) */
#ifndef MT7921U_KERNEL_MODE
#define WDI_TASK_OPEN                     0x0001u
#define WDI_TASK_CLOSE                    0x0002u
#define WDI_TASK_SCAN                     0x0004u
#define WDI_TASK_CONNECT                  0x0006u
#define WDI_TASK_DISCONNECT               0x0008u
#define WDI_TASK_SET_RADIO_STATE          0x000bu
#define WDI_SET_POWER_STATE               0x0013u
#define WDI_SET_PRIVACY_EXEMPTION_LIST    0x0017u
#define WDI_SET_ADD_CIPHER_KEYS           0x001du
#define WDI_SET_DELETE_CIPHER_KEYS        0x001eu
#define WDI_SET_MULTICAST_LIST            0x0024u
#define WDI_SET_RECEIVE_PACKET_FILTER     0x0025u
#define WDI_GET_STATISTICS                0x0026u

/* WDI TLV type IDs */
#define WDI_TLV_STATUS                    0x0001u
#define WDI_TLV_BSSID                     0x0002u
#define WDI_TLV_SSID                      0x0003u
#define WDI_TLV_BSS_ENTRY                 0x0008u
#define WDI_TLV_BEACON_FRAME              0x000au
#define WDI_TLV_PROBE_RESPONSE_FRAME      0x000bu
#define WDI_TLV_BSS_ENTRY_SIGNAL_INFO     0x000cu
#define WDI_TLV_BSS_ENTRY_CHANNEL_INFO    0x000du
#define WDI_TLV_ASSOCIATION_REQUEST_FRAME 0x000eu
#define WDI_TLV_ASSOCIATION_RESPONSE_FRAME 0x000fu
#define WDI_TLV_SCAN_MODE                 0x0026u
#define WDI_TLV_SCAN_DWELL_TIME           0x0027u
#define WDI_TLV_BAND_CHANNEL_LIST         0x0028u
#define WDI_TLV_ASSOCIATION_RESULT_PARAMETERS 0x002du
#define WDI_TLV_CONNECT_PARAMETERS        0x0033u
#define WDI_TLV_AUTH_ALGO_LIST            0x0036u
#define WDI_TLV_UNICAST_ALGORITHM_LIST    0x0037u
#define WDI_TLV_MULTICAST_DATA_ALGORITHM_LIST 0x0038u
#define WDI_TLV_ASSOC_REQ_IE              0x003bu
#define WDI_TLV_CONNECT_BSS_ENTRY         0x003eu
#define WDI_TLV_POWER_STATE               0x0044u
#define WDI_TLV_PRIVACY_EXEMPTION         0x0045u
#define WDI_TLV_PACKET_FILTER             0x0047u
#define WDI_TLV_SET_CIPHER_KEY_INFO       0x0052u
#define WDI_TLV_CIPHER_KEY_ID             0x0053u
#define WDI_TLV_CIPHER_KEY_TYPE_INFO      0x0054u
#define WDI_TLV_CIPHER_KEY_CCMP_KEY       0x0057u
#define WDI_TLV_CIPHER_KEY_BIP_KEY        0x0059u
#define WDI_TLV_MULTICAST_LIST            0x006au
#define WDI_TLV_RADIO_STATE               0x00a1u
#define WDI_TLV_SOFTWARE_RADIO_STATE      0x00a2u
#define WDI_TLV_CIPHER_KEY_GCMP_KEY       0x00e1u
#define WDI_TLV_SET_POWER_DX_REASON       0x0103u
#endif

/* WDI key type values (WDI_CIPHER_KEY_TYPE) */
#define MT_WDI_KEY_TYPE_PAIRWISE          1u
#define MT_WDI_KEY_TYPE_GROUP             2u
#define MT_WDI_KEY_TYPE_IGTK              3u

/* WDI band IDs matching WDI_BAND_ID */
#define MT_WDI_BAND_ID_2400               2400u
#define MT_WDI_BAND_ID_5000               5000u
#define MT_WDI_BAND_ID_6000               6000u

/* WDI packet filter bitmasks (matching WDI_PACKET_FILTER_TYPE) */
#define MT_WDI_PKT_FILTER_DIRECTED        MT_BIT(0)
#define MT_WDI_PKT_FILTER_MULTICAST       MT_BIT(1)
#define MT_WDI_PKT_FILTER_ALL_MULTICAST   MT_BIT(2)
#define MT_WDI_PKT_FILTER_BROADCAST       MT_BIT(3)
#define MT_WDI_PKT_FILTER_PROMISCUOUS     MT_BIT(4)
#define MT_WDI_PKT_FILTER_80211_RAW_DATA  MT_BIT(5)
#define MT_WDI_PKT_FILTER_80211_RAW_MGMT  MT_BIT(6)

/* WDI privacy exemption action/packet types */
#define MT_WDI_EXEMPT_ALWAYS              0u
#define MT_WDI_EXEMPT_ON_KEY_MAPPING_UNAVAIL 1u
#define MT_WDI_EXEMPT_PACKET_UNICAST      1u
#define MT_WDI_EXEMPT_PACKET_MULTICAST    2u
#define MT_WDI_EXEMPT_PACKET_BOTH         3u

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

/* Decoded Phase 2 WDI command parameter structs */
typedef struct mt_wdi_radio_state_req {
    bool software_radio_on;
} mt_wdi_radio_state_req_t;

typedef struct mt_wdi_power_state_req {
    uint32_t power_state; /* 0 = D0, 1..3 = D1..D3 */
    bool has_dx_reason;
    uint32_t dx_reason;
} mt_wdi_power_state_req_t;

typedef struct mt_wdi_privacy_exemption {
    uint16_t ether_type;
    uint16_t exempt_action_type;
    uint16_t exempt_packet_type;
} mt_wdi_privacy_exemption_t;

typedef struct mt_wdi_privacy_exemption_list {
    uint32_t count;
    mt_wdi_privacy_exemption_t entries[MT_WDI_MAX_PRIVACY_EXEMPTIONS];
} mt_wdi_privacy_exemption_list_t;

typedef struct mt_wdi_multicast_list {
    uint32_t count;
    uint8_t addrs[MT_WDI_MAX_MULTICAST_ADDRS][6];
} mt_wdi_multicast_list_t;

typedef struct mt_wdi_packet_filter_req {
    uint32_t filter_mask;
} mt_wdi_packet_filter_req_t;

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

/* Phase 2 WDI command payload decoders (operate on bytes after WDI_MESSAGE_HEADER) */
mt_status_t mt_wdi_decode_set_radio_state(const uint8_t *tlvs, size_t len, mt_wdi_radio_state_req_t *out);
mt_status_t mt_wdi_decode_set_power_state(const uint8_t *tlvs, size_t len, mt_wdi_power_state_req_t *out);
mt_status_t mt_wdi_decode_privacy_exemption_list(const uint8_t *tlvs, size_t len, mt_wdi_privacy_exemption_list_t *out);
mt_status_t mt_wdi_decode_multicast_list(const uint8_t *tlvs, size_t len, mt_wdi_multicast_list_t *out);
mt_status_t mt_wdi_decode_packet_filter(const uint8_t *tlvs, size_t len, mt_wdi_packet_filter_req_t *out);

/* Build a standard WDI command completion buffer (16-byte WDI_MESSAGE_HEADER + optional status TLV) */
mt_status_t mt_wdi_build_simple_response(
    const mt_wdi_msg_hdr_t *req_hdr,
    uint32_t wdi_status,
    uint8_t *out_buf,
    size_t out_cap,
    size_t *out_len
);

/* Build a WDI radio state indication payload (WDI_TLV_RADIO_STATE) */
mt_status_t mt_wdi_build_radio_state_indication(
    uint16_t port_id,
    bool hw_radio_on,
    bool sw_radio_on,
    uint8_t *out_buf,
    size_t out_cap,
    size_t *out_len
);

/* Forward declarations for Phase 3 scan codecs */
struct mt7921u_scan_req_params;
struct mt7921u_bss_cache;

/* Decode WDI_TASK_SCAN TLVs into MT7921U scan request parameters */
mt_status_t mt_wdi_decode_scan_request(
    const uint8_t *tlvs,
    size_t len,
    struct mt7921u_scan_req_params *out_req
);

/* Build NDIS_STATUS_WDI_INDICATION_BSS_ENTRY_LIST payload from cached BSS entries */
mt_status_t mt_wdi_build_bss_entry_list_indication(
    uint16_t port_id,
    const struct mt7921u_bss_cache *cache,
    uint8_t *out_buf,
    size_t out_cap,
    size_t *out_len,
    uint32_t *out_entries_written
);

/* Build NDIS_STATUS_WDI_INDICATION_SCAN_COMPLETE payload */
mt_status_t mt_wdi_build_scan_complete_indication(
    uint16_t port_id,
    uint32_t wdi_status,
    uint8_t *out_buf,
    size_t out_cap,
    size_t *out_len
);

/* Forward declarations for Phase 4 connect & security codecs */
struct mt7921u_connect_params;
struct mt7921u_cipher_key_params;

/* Decode WDI_TASK_CONNECT TLVs into station connect parameters */
mt_status_t mt_wdi_decode_connect_request(
    const uint8_t *tlvs,
    size_t len,
    struct mt7921u_connect_params *out_params
);

/* Decode WDI_SET_ADD_CIPHER_KEYS / WDI_SET_DELETE_CIPHER_KEYS TLV payload */
mt_status_t mt_wdi_decode_cipher_key_req(
    const uint8_t *tlvs,
    size_t len,
    bool is_install,
    struct mt7921u_cipher_key_params *out_key
);

/* Build NDIS_STATUS_WDI_INDICATION_ASSOCIATION_RESULT payload */
mt_status_t mt_wdi_build_assoc_result_indication(
    uint16_t port_id,
    const uint8_t bssid[6],
    uint32_t assoc_status,
    uint16_t dot11_status_code,
    const uint8_t *assoc_req_body,
    size_t assoc_req_body_len,
    const uint8_t *assoc_resp_body,
    size_t assoc_resp_body_len,
    uint8_t *out_buf,
    size_t out_cap,
    size_t *out_len
);

/* Build NDIS_STATUS_WDI_INDICATION_DISASSOCIATION payload */
mt_status_t mt_wdi_build_disassociation_indication(
    uint16_t port_id,
    const uint8_t bssid[6],
    uint16_t reason_code,
    uint8_t *out_buf,
    size_t out_cap,
    size_t *out_len
);

#endif /* MT7921U_WDI_TLV_H */
