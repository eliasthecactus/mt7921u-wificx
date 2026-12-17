/*
 * SPDX-License-Identifier: BSD-3-Clause
 * Phase 3 unit test suite: 802.11 Beacon/Probe-Response parser, BSS scan cache,
 * MT7921U HW scan / cancel / channel-switch MCU builders, and WDI scan/BSS TLVs.
 */

#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "mt7921u/types.h"
#include "mt7921u/mcu.h"
#include "mt7921u/radio_caps.h"
#include "mt7921u/scan.h"
#include "mt7921u/wdi_tlv.h"

static size_t build_test_beacon_frame(
    uint8_t *out,
    bool is_probe_resp,
    const uint8_t bssid[6],
    const char *ssid,
    uint8_t ds_channel,
    bool with_rsn,
    bool with_he
)
{
    size_t pos = 0u;
    /* 24-byte 802.11 management header */
    memset(out, 0, MT_IEEE80211_MGMT_HDR_LEN);
    uint16_t stype = is_probe_resp ? MT_IEEE80211_STYPE_PROBE_RESP : MT_IEEE80211_STYPE_BEACON;
    uint16_t fc = (uint16_t)((stype << 4u) | (MT_IEEE80211_FTYPE_MGMT << 2u));
    mt_put_le16(out + 0u, fc);
    memset(out + 4u, 0xff, 6u);       /* Addr1: broadcast */
    memcpy(out + 10u, bssid, 6u);     /* Addr2: TA */
    memcpy(out + 16u, bssid, 6u);     /* Addr3: BSSID */
    pos = MT_IEEE80211_MGMT_HDR_LEN;

    /* 12-byte fixed beacon/probe-response fields */
    mt_put_le32(out + pos + 0u, 0x11223344u);
    mt_put_le32(out + pos + 4u, 0x00000001u);
    mt_put_le16(out + pos + 8u, 100u); /* 100 TU beacon interval */
    mt_put_le16(out + pos + 10u, with_rsn ? (uint16_t)(0x0401u | MT_BIT(4)) : 0x0401u);
    pos += MT_IEEE80211_BEACON_FIXED_LEN;

    /* IE 0: SSID */
    size_t slen = strlen(ssid);
    out[pos++] = MT_WLAN_EID_SSID;
    out[pos++] = (uint8_t)slen;
    if (slen > 0u) {
        memcpy(out + pos, ssid, slen);
        pos += slen;
    }

    /* IE 3: DS Parameter Set */
    if (ds_channel > 0u) {
        out[pos++] = MT_WLAN_EID_DS_PARAMS;
        out[pos++] = 1u;
        out[pos++] = ds_channel;
    }

    /* IE 48: RSN */
    if (with_rsn) {
        out[pos++] = MT_WLAN_EID_RSN;
        out[pos++] = 4u;
        out[pos++] = 1u; out[pos++] = 0u; out[pos++] = 0u; out[pos++] = 0u;
    }

    /* IE 61: HT Operation */
    out[pos++] = MT_WLAN_EID_HT_OPERATION;
    out[pos++] = 2u;
    out[pos++] = ds_channel;
    out[pos++] = 0u;

    /* IE 255 ext 35: HE Capability */
    if (with_he) {
        out[pos++] = MT_WLAN_EID_EXTENSION;
        out[pos++] = 4u;
        out[pos++] = MT_WLAN_EID_EXT_HE_CAPABILITY;
        out[pos++] = 0u; out[pos++] = 0u; out[pos++] = 0u;
    }

    return pos;
}

static void test_beacon_parser_and_bss_cache(void)
{
    uint8_t frame[256];
    const uint8_t bssid1[6] = { 0xaa, 0xbb, 0xcc, 0x11, 0x22, 0x33 };
    const uint8_t bssid2[6] = { 0xde, 0xad, 0xbe, 0xef, 0x00, 0x01 };

    /* 1. Hidden-SSID Beacon followed by Probe Response merges SSID cleanly */
    size_t flen = build_test_beacon_frame(frame, false, bssid1, "", 6u, true, true);
    mt7921u_parsed_bss_t bss1;
    assert(mt7921u_parse_mgmt_beacon_or_probe(frame, flen, MT_BAND_2GHZ, 6u, -58, &bss1) == MT_OK);
    assert(!bss1.is_probe_response);
    assert(bss1.ssid_len == 0u);
    assert(bss1.channel_num == 6u);
    assert(bss1.has_privacy && bss1.has_rsn && bss1.has_ht && bss1.has_he);
    assert(bss1.link_quality == mt7921u_rssi_to_link_quality(-58));

    mt7921u_bss_cache_t cache;
    mt7921u_bss_cache_init(&cache);
    assert(mt7921u_bss_cache_upsert(&cache, &bss1) == MT_OK);
    assert(cache.count == 1u);

    /* Probe response reveals SSID */
    flen = build_test_beacon_frame(frame, true, bssid1, "LabWiFi6E", 6u, true, true);
    mt7921u_parsed_bss_t bss1_pr;
    assert(mt7921u_parse_mgmt_beacon_or_probe(frame, flen, MT_BAND_2GHZ, 6u, -52, &bss1_pr) == MT_OK);
    assert(bss1_pr.is_probe_response);
    assert(mt7921u_bss_cache_upsert(&cache, &bss1_pr) == MT_OK);
    assert(cache.count == 1u);

    /* Subsequent hidden beacon does NOT clobber discovered SSID */
    assert(mt7921u_bss_cache_upsert(&cache, &bss1) == MT_OK);
    const mt7921u_parsed_bss_t *found = mt7921u_bss_cache_find_bssid(&cache, bssid1);
    assert(found != NULL);
    assert(found->ssid_len == 9u);
    assert(memcmp(found->ssid, "LabWiFi6E", 9u) == 0);

    /* 2. Add 5 GHz BSS and lookup by SSID */
    flen = build_test_beacon_frame(frame, false, bssid2, "Office5G", 36u, true, true);
    mt7921u_parsed_bss_t bss2;
    assert(mt7921u_parse_mgmt_beacon_or_probe(frame, flen, MT_BAND_5GHZ, 36u, -65, &bss2) == MT_OK);
    assert(mt7921u_bss_cache_upsert(&cache, &bss2) == MT_OK);
    assert(cache.count == 2u);
    assert(mt7921u_bss_cache_find_ssid(&cache, (const uint8_t *)"Office5G", 8u) != NULL);

    /* 3. Non-beacon management frame (Auth subtype 11) is ignored cleanly */
    mt_put_le16(frame, (uint16_t)(11u << 4u));
    assert(mt7921u_parse_mgmt_beacon_or_probe(frame, flen, MT_BAND_2GHZ, 1u, -60, &bss2) == MT_ERR_UNSUPPORTED);

    /* 4. Weakest-RSSI eviction when cache reaches 64 entries */
    mt7921u_bss_cache_clear(&cache);
    for (uint32_t i = 0u; i < MT_BSS_CACHE_MAX_ENTRIES; i++) {
        mt7921u_parsed_bss_t e;
        memset(&e, 0, sizeof(e));
        e.bssid[0] = 0x02u;
        e.bssid[5] = (uint8_t)i;
        e.rssi_dbm = (int8_t)(-95 + (int)(i % 30u)); /* i=0 has weakest RSSI -95 */
        assert(mt7921u_bss_cache_upsert(&cache, &e) == MT_OK);
    }
    assert(cache.count == MT_BSS_CACHE_MAX_ENTRIES);

    mt7921u_parsed_bss_t strong;
    memset(&strong, 0, sizeof(strong));
    strong.bssid[0] = 0x02u;
    strong.bssid[4] = 0xffu;
    strong.bssid[5] = 0xffu;
    strong.rssi_dbm = -40;
    assert(mt7921u_bss_cache_upsert(&cache, &strong) == MT_OK);
    assert(cache.count == MT_BSS_CACHE_MAX_ENTRIES);
    assert(mt7921u_bss_cache_find_bssid(&cache, strong.bssid) != NULL);
}

static void test_wdi_scan_to_hw_scan_mcu_and_channel_switch(void)
{
    uint8_t tlv_buf[512];
    mt_wdi_tlv_writer_t w;
    mt_wdi_tlv_writer_init(&w, tlv_buf, sizeof(tlv_buf));

    uint8_t mode[10] = { 0 };
    mt_put_le32(mode + 1u, MT_WDI_SCAN_TYPE_ACTIVE);
    assert(mt_wdi_tlv_put(&w, MT_WDI_TLV_SCAN_MODE, mode, sizeof(mode)) == MT_OK);
    uint8_t dwell[12];
    mt_put_le32(dwell + 0u, 35u);   /* active */
    mt_put_le32(dwell + 4u, 120u);  /* passive */
    mt_put_le32(dwell + 8u, 4000u); /* whole scan */
    assert(mt_wdi_tlv_put(&w, MT_WDI_TLV_SCAN_DWELL_TIME, dwell, sizeof(dwell)) == MT_OK);
    assert(mt_wdi_tlv_put(&w, MT_WDI_TLV_SSID, (const uint8_t *)"HomeNet", 7u) == MT_OK);
    const uint8_t vendor_ie[7] = { 221u, 5u, 0x00u, 0x50u, 0xf2u, 0x04u, 0x10u };
    assert(mt_wdi_tlv_put(&w, MT_WDI_TLV_VENDOR_SPECIFIC_IE, vendor_ie, sizeof(vendor_ie)) == MT_OK);

    /* Band channel list: 2.4 GHz (1, 6, 11) + 6 GHz (5, 21) */
    uint8_t chans[12];
    size_t c = 0u;
    mt_put_le32(chans + 0u, 1u);
    mt_put_le32(chans + 4u, 6u);
    mt_put_le32(chans + 8u, 11u);
    assert(mt_wdi_tlv_begin_container(&w, MT_WDI_TLV_BAND_CHANNEL, &c) == MT_OK);
    assert(mt_wdi_tlv_put_u32(&w, MT_WDI_TLV_BANDID, MT_WDI_BAND_ID_2400) == MT_OK);
    assert(mt_wdi_tlv_put(&w, MT_WDI_TLV_CHANNEL_INFO_LIST, chans, 12u) == MT_OK);
    assert(mt_wdi_tlv_end_container(&w, c) == MT_OK);

    mt_put_le32(chans + 0u, 5u);
    mt_put_le32(chans + 4u, 21u);
    assert(mt_wdi_tlv_begin_container(&w, MT_WDI_TLV_BAND_CHANNEL, &c) == MT_OK);
    assert(mt_wdi_tlv_put_u32(&w, MT_WDI_TLV_BANDID, MT_WDI_BAND_ID_6000) == MT_OK);
    assert(mt_wdi_tlv_put(&w, MT_WDI_TLV_CHANNEL_INFO_LIST, chans, 8u) == MT_OK);
    assert(mt_wdi_tlv_end_container(&w, c) == MT_OK);

    mt7921u_scan_req_params_t sreq;
    assert(mt_wdi_decode_scan_request(tlv_buf, w.pos, &sreq) == MT_OK);
    assert(sreq.active_scan == true);
    assert(sreq.active_dwell_ms == 35u && sreq.passive_dwell_ms == 120u);
    assert(sreq.max_scan_ms == 4000u && sreq.ies_len == sizeof(vendor_ie));
    assert(sreq.num_ssids == 1u && memcmp(sreq.ssids[0].ssid, "HomeNet", 7u) == 0);
    assert(sreq.num_channels == 5u);
    assert(sreq.channels[0].band == MT_BAND_2GHZ && sreq.channels[0].channel_num == 1u);
    assert(sreq.channels[3].band == MT_BAND_6GHZ && sreq.channels[3].channel_num == 5u);

    /* Build Connac2 START_HW_SCAN MCU command */
    sreq.seq_num = 7u;
    mt7921u_mcu_seq_t mseq = { 0 };
    uint8_t cmd_buf[2048];
    size_t cmd_len = 0u;
    uint8_t out_seq = 0u;
    assert(mt7921u_mcu_build_hw_scan_cmd(&mseq, &sreq, cmd_buf, sizeof(cmd_buf), &cmd_len, &out_seq) == MT_OK);

    const mt7921u_mcu_txd_t *txd = (const mt7921u_mcu_txd_t *)(cmd_buf + 4);
    assert(txd->cid == MT_MCU_CE_CMD_START_HW_SCAN);
    const uint8_t *body = cmd_buf + 4 + sizeof(*txd);
    assert(body[0] == 7u);  /* seq_num */
    assert(body[2] == 1u);  /* active scan */
    assert(body[4] == 1u);  /* ssids_num */
    assert((body[6] & MT_SCAN_FUNC_SPLIT_SCAN) != 0u);
    assert(body[7] == 1u);  /* version 1 */
    assert(body[158] == 4u); /* channel_type = explicit list */
    assert(body[159] == 5u); /* channels_num = 5 */
    /* Channel 0: band=1 (2.4G), ch=1; Channel 3: band=3 (6G), ch=5 */
    assert(body[160] == 1u && body[161] == 1u);
    assert(body[166] == 3u && body[167] == 5u);

    /* Cancel scan MCU command */
    assert(mt7921u_mcu_build_cancel_hw_scan_cmd(&mseq, 7u, cmd_buf, sizeof(cmd_buf), &cmd_len, &out_seq) == MT_OK);
    txd = (const mt7921u_mcu_txd_t *)(cmd_buf + 4);
    assert(txd->cid == MT_MCU_CE_CMD_CANCEL_HW_SCAN);
    assert(cmd_buf[4 + sizeof(*txd)] == 7u);

    /* Scan done MCU event parser */
    uint8_t done_evt[16];
    memset(done_evt, 0, sizeof(done_evt));
    done_evt[0] = 7u;
    done_evt[4] = 5u;
    done_evt[5] = 1u;
    mt_put_le32(done_evt + 8u, 14u);
    mt7921u_scan_done_info_t done_info;
    assert(mt7921u_mcu_parse_scan_done_event(done_evt, sizeof(done_evt), &done_info) == MT_OK);
    assert(done_info.seq_num == 7u && done_info.complete_channel_num == 5u && done_info.beacon_scan_num == 14u);

    /* Channel switch MCU command */
    mt7921u_chan_switch_params_t chsw = {
        .control_ch = 36u,
        .center_ch = 42u,
        .bw = MT_CMD_CBW_80MHZ,
        .tx_streams = 2u,
        .rx_streams = 2u,
        .switch_reason = MT_CH_SWITCH_NORMAL,
        .band_idx = 0u,
        .channel_band = 1u /* 5 GHz */
    };
    assert(mt7921u_mcu_build_channel_switch_cmd(&mseq, &chsw, false, cmd_buf, sizeof(cmd_buf), &cmd_len, &out_seq) == MT_OK);
    txd = (const mt7921u_mcu_txd_t *)(cmd_buf + 4);
    assert(txd->cid == MT_MCU_CMD_EXT_CID && txd->ext_cid == MT_MCU_EXT_CMD_CHANNEL_SWITCH);
    const uint8_t *chb = cmd_buf + 4 + sizeof(*txd);
    assert(chb[0] == 36u && chb[1] == 42u && chb[2] == MT_CMD_CBW_80MHZ && chb[10] == 1u);
    assert(chb[3] == 2u && chb[4] == 2u); /* stream counts */
    assert(mt7921u_mcu_build_channel_switch_cmd(&mseq, &chsw, true, cmd_buf, sizeof(cmd_buf), &cmd_len, &out_seq) == MT_OK);
    assert(txd->ext_cid == MT_MCU_EXT_CMD_SET_RX_PATH && chb[4] == 3u); /* antenna mask */

    /* More channels than the command can list: scan the whole channel domain instead */
    sreq.num_channels = 70u;
    for (uint32_t i = 0u; i < sreq.num_channels; i++) {
        sreq.channels[i].band = MT_BAND_5GHZ;
        sreq.channels[i].channel_num = (uint8_t)(i + 1u);
    }
    assert(mt7921u_mcu_build_hw_scan_cmd(&mseq, &sreq, cmd_buf, sizeof(cmd_buf), &cmd_len, &out_seq) == MT_OK);
    assert(body[158] == 0u && body[159] == 0u);
    sreq.num_channels = 40u; /* 32 in the main list, the rest in the extension list */
    assert(mt7921u_mcu_build_hw_scan_cmd(&mseq, &sreq, cmd_buf, sizeof(cmd_buf), &cmd_len, &out_seq) == MT_OK);
    assert(body[158] == 4u && body[159] == 32u);
}

static void test_wdi_bss_entry_list_indication(void)
{
    uint8_t frame[256];
    const uint8_t bssid[6] = { 0x10, 0x20, 0x30, 0x40, 0x50, 0x60 };
    size_t flen = build_test_beacon_frame(frame, false, bssid, "CorpWiFi6", 149u, true, true);

    mt7921u_parsed_bss_t bss;
    assert(mt7921u_parse_mgmt_beacon_or_probe(frame, flen, MT_BAND_5GHZ, 149u, -60, &bss) == MT_OK);

    mt7921u_bss_cache_t cache;
    mt7921u_bss_cache_init(&cache);
    assert(mt7921u_bss_cache_upsert(&cache, &bss) == MT_OK);

    uint8_t ind_buf[2048];
    size_t ind_len = 0u;
    uint32_t next = 0u;
    assert(mt_wdi_build_bss_entry_list_indication(NULL, 0u, &cache, 0u, ind_buf, sizeof(ind_buf), &ind_len, &next) == MT_OK);
    assert(next == 1u);
    assert(ind_len > MT_WDI_MSG_HDR_SIZE);

    mt_wdi_msg_hdr_t hdr;
    assert(mt_wdi_parse_msg_hdr(ind_buf, ind_len, &hdr) == MT_OK);
    assert(hdr.transaction_id == 0u);

    mt_wdi_tlv_view_t entry_tlv;
    assert(mt_wdi_tlv_find(ind_buf + MT_WDI_MSG_HDR_SIZE, ind_len - MT_WDI_MSG_HDR_SIZE,
                           MT_WDI_TLV_BSS_ENTRY, &entry_tlv) == MT_OK);

    mt_wdi_tlv_view_t sub;
    assert(mt_wdi_tlv_find(entry_tlv.value, entry_tlv.length, MT_WDI_TLV_BSSID, &sub) == MT_OK);
    assert(sub.length == 6u && memcmp(sub.value, bssid, 6u) == 0);

    assert(mt_wdi_tlv_find(entry_tlv.value, entry_tlv.length, MT_WDI_TLV_BSS_ENTRY_SIGNAL_INFO, &sub) == MT_OK);
    assert(sub.length == 8u && (int32_t)mt_get_le32(sub.value) == -60);
    assert(mt_get_le32(sub.value + 4u) == 80u); /* -60 dBm -> 80% link quality */

    assert(mt_wdi_tlv_find(entry_tlv.value, entry_tlv.length, MT_WDI_TLV_BSS_ENTRY_CHANNEL_INFO, &sub) == MT_OK);
    assert(sub.length == 8u && mt_get_le32(sub.value) == 149u && mt_get_le32(sub.value + 4u) == MT_WDI_BAND_ID_5000);

    assert(mt_wdi_tlv_find(entry_tlv.value, entry_tlv.length, MT_WDI_TLV_BEACON_FRAME, &sub) == MT_OK);
    assert(sub.length == bss.raw_body_len);

    /* A list that does not fit one message is continued from the returned index. */
    static mt7921u_bss_cache_t big;
    mt7921u_bss_cache_init(&big);
    for (uint8_t i = 0u; i < 20u; i++) {
        bss.bssid[5] = i;
        assert(mt7921u_bss_cache_upsert(&big, &bss) == MT_OK);
    }
    uint32_t index = 0u;
    uint32_t messages = 0u;
    uint32_t entries = 0u;
    while (index < big.count) {
        assert(mt_wdi_build_bss_entry_list_indication(NULL, 0u, &big, index, ind_buf, 1024u, &ind_len, &next) == MT_OK);
        assert(next > index);
        mt_wdi_tlv_iter_t it;
        mt_wdi_tlv_iter_init(&it, ind_buf + MT_WDI_MSG_HDR_SIZE, ind_len - MT_WDI_MSG_HDR_SIZE);
        mt_wdi_tlv_view_t v;
        bool more = false;
        while (mt_wdi_tlv_iter_next(&it, &v, &more) == MT_OK && more) {
            assert(v.type == MT_WDI_TLV_BSS_ENTRY);
            entries++;
        }
        index = next;
        messages++;
    }
    assert(entries == 20u && messages > 1u);
}

int main(void)
{
    test_beacon_parser_and_bss_cache();
    test_wdi_scan_to_hw_scan_mcu_and_channel_switch();
    test_wdi_bss_entry_list_indication();

    printf("All MT7921U Phase 3 HW scan, beacon parser, and WDI BSS list tests PASSED.\n");
    return 0;
}
