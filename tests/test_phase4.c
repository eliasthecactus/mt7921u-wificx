/*
 * SPDX-License-Identifier: BSD-3-Clause
 * Phase 4 unit test suite: 802.11 Station MLME state machine, Auth/Assoc/Deauth frames,
 * MT7921U unified BSS_INFO/STA_REC/WTBL cipher key MCU builders, and WDI connect/key TLVs.
 */

#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "mt7921u/types.h"
#include "mt7921u/mcu.h"
#include "mt7921u/mlme.h"
#include "mt7921u/wdi_tlv.h"

static void build_peer_mgmt_hdr(
    uint8_t *out,
    uint8_t subtype,
    const uint8_t da[6],
    const uint8_t bssid[6]
)
{
    memset(out, 0, MT_IEEE80211_MGMT_HDR_LEN);
    uint16_t fc = (uint16_t)(((uint16_t)subtype << 4u) | (MT_IEEE80211_FTYPE_MGMT << 2u));
    mt_put_le16(out + 0u, fc);
    memcpy(out + 4u, da, 6u);
    memcpy(out + 10u, bssid, 6u);
    memcpy(out + 16u, bssid, 6u);
}

static void test_station_mlme_full_handshake(void)
{
    const uint8_t local_mac[6] = { 0x00, 0x0c, 0x43, 0x79, 0x21, 0x01 };
    const uint8_t ap_bssid[6]  = { 0x60, 0x38, 0xe0, 0xaa, 0xbb, 0xcc };
    const uint8_t rsn_ie[8]    = { 48u, 6u, 1u, 0u, 0x00, 0x0f, 0xac, 0x04 };

    mt7921u_sta_mlme_t mlme;
    mt7921u_mlme_init(&mlme, local_mac);
    assert(mlme.state == MT_MLME_IDLE);

    mt7921u_connect_params_t conn;
    memset(&conn, 0, sizeof(conn));
    memcpy(conn.bssid, ap_bssid, 6u);
    conn.has_bssid = true;
    conn.ssid_len = 8u;
    memcpy(conn.ssid, "HomeWiFi", 8u);
    conn.band = MT_BAND_5GHZ;
    conn.channel_num = 36u;
    conn.auth_alg = MT_WLAN_AUTH_OPEN;
    conn.wdi_unicast_cipher = 4u; /* CCMP */
    conn.qos_enabled = true;
    memcpy(conn.extra_ies, rsn_ie, sizeof(rsn_ie));
    conn.extra_ies_len = (uint16_t)sizeof(rsn_ie);

    /* 1. Start connect -> Auth Request frame */
    uint8_t auth_req[128];
    size_t auth_len = 0u;
    assert(mt7921u_mlme_start_connect(&mlme, &conn, auth_req, sizeof(auth_req), &auth_len) == MT_OK);
    assert(mlme.state == MT_MLME_AUTH_SENT);
    assert(auth_len == MT_IEEE80211_MGMT_HDR_LEN + 6u);
    assert(mt_get_le16(auth_req + MT_IEEE80211_MGMT_HDR_LEN + 0u) == MT_WLAN_AUTH_OPEN);
    assert(mt_get_le16(auth_req + MT_IEEE80211_MGMT_HDR_LEN + 2u) == 1u);

    /* 2. Receive AP Auth Response (status=0) -> triggers Assoc Request */
    uint8_t auth_resp[MT_IEEE80211_MGMT_HDR_LEN + 6u];
    build_peer_mgmt_hdr(auth_resp, MT_IEEE80211_STYPE_AUTH, local_mac, ap_bssid);
    mt_put_le16(auth_resp + 24u, MT_WLAN_AUTH_OPEN);
    mt_put_le16(auth_resp + 26u, 2u);
    mt_put_le16(auth_resp + 28u, MT_WLAN_STATUS_SUCCESS);

    mt7921u_mlme_event_out_t evt;
    assert(mt7921u_mlme_handle_rx_mgmt(&mlme, auth_resp, sizeof(auth_resp), &evt) == MT_OK);
    assert(mlme.state == MT_MLME_ASSOC_SENT);
    assert(evt.action == MT_MLME_ACT_SEND_ASSOC_REQ);
    assert(evt.tx_frame_len > MT_IEEE80211_MGMT_HDR_LEN + 10u);
    /* Verify RSN IE appended at tail of Association Request */
    assert(memcmp(evt.tx_frame + evt.tx_frame_len - sizeof(rsn_ie), rsn_ie, sizeof(rsn_ie)) == 0);

    /* 3. Receive AP Assoc Response (status=0, AID=0xC02A -> AID=42) */
    uint8_t assoc_resp[MT_IEEE80211_MGMT_HDR_LEN + 6u];
    build_peer_mgmt_hdr(assoc_resp, MT_IEEE80211_STYPE_ASSOC_RESP, local_mac, ap_bssid);
    mt_put_le16(assoc_resp + 24u, 0x0411u);
    mt_put_le16(assoc_resp + 26u, MT_WLAN_STATUS_SUCCESS);
    mt_put_le16(assoc_resp + 28u, 0xc02au);

    assert(mt7921u_mlme_handle_rx_mgmt(&mlme, assoc_resp, sizeof(assoc_resp), &evt) == MT_OK);
    assert(mlme.state == MT_MLME_ASSOCIATED);
    assert(evt.action == MT_MLME_ACT_ASSOC_SUCCEEDED);
    assert(evt.aid == 42u && mlme.aid == 42u);
    assert(evt.assoc_resp_body_len == 6u);

    /* 4. Receive peer Deauth (reason=7) -> transitions to IDLE */
    uint8_t peer_deauth[MT_IEEE80211_MGMT_HDR_LEN + 2u];
    build_peer_mgmt_hdr(peer_deauth, MT_IEEE80211_STYPE_DEAUTH, local_mac, ap_bssid);
    mt_put_le16(peer_deauth + 24u, 7u);

    assert(mt7921u_mlme_handle_rx_mgmt(&mlme, peer_deauth, sizeof(peer_deauth), &evt) == MT_OK);
    assert(mlme.state == MT_MLME_IDLE);
    assert(evt.action == MT_MLME_ACT_PEER_DISCONNECTED);
    assert(evt.status_or_reason == 7u);

    /* 5. Explicit host disconnect emits Deauth frame */
    uint8_t host_deauth[64];
    size_t deauth_len = 0u;
    assert(mt7921u_mlme_disconnect(&mlme, MT_WLAN_REASON_DEAUTH_LEAVING, host_deauth, sizeof(host_deauth), &deauth_len) == MT_OK);
    assert(deauth_len == MT_IEEE80211_MGMT_HDR_LEN + 2u);
    assert(mt_get_le16(host_deauth + 24u) == MT_WLAN_REASON_DEAUTH_LEAVING);
}

static void test_wdi_connect_key_codecs_and_indications(void)
{
    const uint8_t bssid[6] = { 0x11, 0x22, 0x33, 0x44, 0x55, 0x66 };
    uint8_t buf[512];
    mt_wdi_tlv_writer_t w;

    /* 1. Nested WDI_TASK_CONNECT payload */
    mt_wdi_tlv_writer_init(&w, buf, sizeof(buf));
    size_t c_offs = 0u;
    assert(mt_wdi_tlv_begin_container(&w, WDI_TLV_CONNECT_PARAMETERS, &c_offs) == MT_OK);
    assert(mt_wdi_tlv_put(&w, WDI_TLV_BSSID, bssid, 6u) == MT_OK);
    assert(mt_wdi_tlv_put(&w, WDI_TLV_SSID, (const uint8_t *)"WPA3Net", 7u) == MT_OK);
    uint8_t ch_info[8];
    mt_put_le32(ch_info + 0u, MT_WDI_BAND_ID_6000);
    mt_put_le32(ch_info + 4u, 37u);
    assert(mt_wdi_tlv_put(&w, WDI_TLV_BSS_ENTRY_CHANNEL_INFO, ch_info, sizeof(ch_info)) == MT_OK);
    assert(mt_wdi_tlv_put_u32(&w, WDI_TLV_UNICAST_ALGORITHM_LIST, 4u) == MT_OK);
    const uint8_t extra[4] = { 48u, 2u, 1u, 0u };
    assert(mt_wdi_tlv_put(&w, WDI_TLV_ASSOC_REQ_IE, extra, sizeof(extra)) == MT_OK);
    assert(mt_wdi_tlv_end_container(&w, c_offs) == MT_OK);

    mt7921u_connect_params_t conn;
    assert(mt_wdi_decode_connect_request(buf, w.pos, &conn) == MT_OK);
    assert(conn.has_bssid && memcmp(conn.bssid, bssid, 6u) == 0);
    assert(conn.ssid_len == 7u && memcmp(conn.ssid, "WPA3Net", 7u) == 0);
    assert(conn.band == MT_BAND_6GHZ && conn.channel_num == 37u);
    assert(conn.extra_ies_len == 4u);

    /* 2. WDI_SET_ADD_CIPHER_KEYS (CCMP-128 pairwise) */
    const uint8_t ccmp_key[16] = { 1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16 };
    mt_wdi_tlv_writer_init(&w, buf, sizeof(buf));
    assert(mt_wdi_tlv_begin_container(&w, WDI_TLV_SET_CIPHER_KEY_INFO, &c_offs) == MT_OK);
    assert(mt_wdi_tlv_put(&w, WDI_TLV_BSSID, bssid, 6u) == MT_OK);
    assert(mt_wdi_tlv_put_u32(&w, WDI_TLV_CIPHER_KEY_TYPE_INFO, MT_WDI_KEY_TYPE_PAIRWISE) == MT_OK);
    assert(mt_wdi_tlv_put_u32(&w, WDI_TLV_CIPHER_KEY_ID, 0u) == MT_OK);
    assert(mt_wdi_tlv_put(&w, WDI_TLV_CIPHER_KEY_CCMP_KEY, ccmp_key, sizeof(ccmp_key)) == MT_OK);
    assert(mt_wdi_tlv_end_container(&w, c_offs) == MT_OK);

    mt7921u_cipher_key_params_t key;
    assert(mt_wdi_decode_cipher_key_req(buf, w.pos, true, &key) == MT_OK);
    assert(key.is_install && key.is_pairwise);
    assert(key.cipher_id == MT_MCU_CIPHER_AES_CCMP && key.key_len == 16u);
    assert(memcmp(key.key, ccmp_key, 16u) == 0);

    /* 3. Association Result Indication round-trip */
    const uint8_t req_body[6] = { 0x01, 0x04, 0x0a, 0x00, 0x00, 0x00 };
    const uint8_t rsp_body[6] = { 0x11, 0x04, 0x00, 0x00, 0x2a, 0xc0 };
    size_t ind_len = 0u;
    assert(mt_wdi_build_assoc_result_indication(
        0u, bssid, 0u, MT_WLAN_STATUS_SUCCESS,
        req_body, sizeof(req_body), rsp_body, sizeof(rsp_body),
        buf, sizeof(buf), &ind_len) == MT_OK);

    mt_wdi_tlv_view_t res_tlv, sub;
    assert(mt_wdi_tlv_find(buf + MT_WDI_MSG_HDR_SIZE, ind_len - MT_WDI_MSG_HDR_SIZE,
                           WDI_TLV_ASSOCIATION_RESULT_PARAMETERS, &res_tlv) == MT_OK);
    assert(mt_wdi_tlv_find(res_tlv.value, res_tlv.length, WDI_TLV_BSSID, &sub) == MT_OK);
    assert(memcmp(sub.value, bssid, 6u) == 0);
    assert(mt_wdi_tlv_find(res_tlv.value, res_tlv.length, WDI_TLV_ASSOCIATION_RESPONSE_FRAME, &sub) == MT_OK);
    assert(sub.length == sizeof(rsp_body));

    /* 4. Disassociation Indication */
    assert(mt_wdi_build_disassociation_indication(0u, bssid, 3u, buf, sizeof(buf), &ind_len) == MT_OK);
    assert(mt_wdi_tlv_find(buf + MT_WDI_MSG_HDR_SIZE, ind_len - MT_WDI_MSG_HDR_SIZE, WDI_TLV_STATUS, &sub) == MT_OK);
    assert(mt_get_le32(sub.value) == 3u);
}

static void test_uni_bss_sta_and_wtbl_key_mcu_builders(void)
{
    mt7921u_mcu_seq_t seq = { 0 };
    uint8_t cmd_buf[512];
    size_t cmd_len = 0u;
    uint8_t out_seq = 0u;
    const uint8_t bssid[6] = { 0xaa, 0xbb, 0xcc, 0xdd, 0xee, 0xff };

    /* 1. UNI BSS_INFO_UPDATE */
    mt7921u_uni_bss_params_t bss;
    memset(&bss, 0, sizeof(bss));
    bss.bss_idx = 0u;
    bss.omac_idx = 0u;
    memcpy(bss.bssid, bssid, 6u);
    bss.bmc_wlan_idx = 0u;
    bss.sta_wlan_idx = 1u;
    bss.beacon_interval_tu = 100u;
    bss.conn_state = MT_CONN_STATE_CONNECT;
    bss.phymode = MT_PHY_MODE_A | MT_PHY_MODE_AX_5G;
    bss.active = true;
    bss.qos_enabled = true;

    assert(mt7921u_mcu_build_uni_bss_info_cmd(&seq, &bss, cmd_buf, sizeof(cmd_buf), &cmd_len, &out_seq) == MT_OK);
    const mt7921u_mcu_uni_txd_t *uni = (const mt7921u_mcu_uni_txd_t *)(cmd_buf + 4);
    assert(mt_get_le16(uni->cid_le) == MT_MCU_UNI_CMD_BSS_INFO_UPDATE);
    const uint8_t *bbody = cmd_buf + 4 + sizeof(*uni);
    assert(mt_get_le16(bbody + 4u) == MT_UNI_BSS_INFO_BASIC);
    assert(mt_get_le16(bbody + 6u) == 32u);
    assert(memcmp(bbody + 18u, bssid, 6u) == 0);
    assert(mt_get_le16(bbody + 36u) == MT_UNI_BSS_INFO_QBSS);

    /* 2. UNI STA_REC_UPDATE */
    mt7921u_uni_sta_params_t sta;
    memset(&sta, 0, sizeof(sta));
    sta.bss_idx = 0u;
    sta.wlan_idx = 1u;
    memcpy(sta.peer_addr, bssid, 6u);
    sta.aid = 42u;
    sta.conn_state = MT_CONN_STATE_PORT_SECURE;
    sta.qos_enabled = true;
    sta.is_new = true;
    sta.enable = true;

    assert(mt7921u_mcu_build_uni_sta_rec_cmd(&seq, &sta, cmd_buf, sizeof(cmd_buf), &cmd_len, &out_seq) == MT_OK);
    uni = (const mt7921u_mcu_uni_txd_t *)(cmd_buf + 4);
    assert(mt_get_le16(uni->cid_le) == MT_MCU_UNI_CMD_STA_REC_UPDATE);
    const uint8_t *sbody = cmd_buf + 4 + sizeof(*uni);
    assert(sbody[1] == 1u); /* wlan_idx_lo = 1 */
    assert(mt_get_le16(sbody + 2u) == 2u); /* tlv_num = 2 */
    assert(mt_get_le16(sbody + 8u) == MT_STA_REC_BASIC);
    assert(mt_get_le16(sbody + 18u) == 42u); /* AID */

    /* 3. UNI STA_REC_KEY_V2: Dual-slot GTK + BIP-CMAC-128 programming */
    const uint8_t gtk[16]  = { 0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17,
                               0x18, 0x19, 0x1a, 0x1b, 0x1c, 0x1d, 0x1e, 0x1f };
    const uint8_t igtk[16] = { 0xa0, 0xa1, 0xa2, 0xa3, 0xa4, 0xa5, 0xa6, 0xa7,
                               0xa8, 0xa9, 0xaa, 0xab, 0xac, 0xad, 0xae, 0xaf };
    mt7921u_cipher_key_params_t bip;
    memset(&bip, 0, sizeof(bip));
    bip.cipher_id = MT_MCU_CIPHER_BIP_CMAC_128;
    bip.key_id = 4u;
    bip.key_len = 16u;
    memcpy(bip.key, igtk, 16u);
    bip.is_install = true;

    assert(mt7921u_mcu_build_uni_sta_key_cmd(&seq, 0u, 0u, &bip, gtk, 1u, cmd_buf, sizeof(cmd_buf),
                                             &cmd_len, &out_seq) == MT_OK);
    const uint8_t *kbody = cmd_buf + 4 + sizeof(*uni) + 8u; /* skip sta_req_hdr */
    assert(mt_get_le16(kbody + 0u) == MT_STA_REC_KEY_V2);
    assert(mt_get_le16(kbody + 2u) == 80u);
    assert(kbody[4] == 0u); /* add = 0 (SET_KEY) */
    assert(kbody[5] == 2u); /* n_cipher = 2 (GTK + BIP) */
    assert(kbody[8] == MT_MCU_CIPHER_AES_CCMP && memcmp(kbody + 12u, gtk, 16u) == 0);
    assert(kbody[44] == MT_MCU_CIPHER_BIP_CMAC_128 && memcmp(kbody + 48u, igtk, 16u) == 0);
}

int main(void)
{
    test_station_mlme_full_handshake();
    test_wdi_connect_key_codecs_and_indications();
    test_uni_bss_sta_and_wtbl_key_mcu_builders();

    printf("All MT7921U Phase 4 Station MLME, security, and WTBL key tests PASSED.\n");
    return 0;
}
