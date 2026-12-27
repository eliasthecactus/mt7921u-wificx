/*
 * SPDX-License-Identifier: BSD-3-Clause
 * Phase 2 unit test suite: WDI TLV codec, WDI command decoders,
 * 2.4/5/6 GHz radio capability profile builder, and MT7921U MAC/radio MCU builders.
 */

#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "mt7921u/types.h"
#include "mt7921u/regs.h"
#include "mt7921u/mcu.h"
#include "mt7921u/radio_caps.h"
#include "mt7921u/wdi_tlv.h"

static void test_wdi_msg_header_and_tlv_codec(void)
{
    uint8_t buf[128];
    mt_wdi_msg_hdr_t hdr = {
        .port_id = MT_WDI_PORT_ID_ADAPTER,
        .reserved = 0u,
        .status = 0u,
        .transaction_id = 0x11223344u,
        .ihv_specific_id = 0xaabbccddu
    };

    assert(mt_wdi_write_msg_hdr(buf, sizeof(buf), &hdr) == MT_OK);
    mt_wdi_msg_hdr_t parsed;
    assert(mt_wdi_parse_msg_hdr(buf, sizeof(buf), &parsed) == MT_OK);
    assert(parsed.port_id == MT_WDI_PORT_ID_ADAPTER);
    assert(parsed.transaction_id == 0x11223344u);
    assert(parsed.ihv_specific_id == 0xaabbccddu);

    /* Nested container TLV write + iterate */
    mt_wdi_tlv_writer_t w;
    mt_wdi_tlv_writer_init(&w, buf, sizeof(buf));

    size_t c_offs = 0;
    assert(mt_wdi_tlv_begin_container(&w, 0x0200u, &c_offs) == MT_OK);
    assert(mt_wdi_tlv_put_u8(&w, 0x0010u, 0x42u) == MT_OK);
    assert(mt_wdi_tlv_put_u32(&w, 0x0011u, 0xdeadbeefu) == MT_OK);
    assert(mt_wdi_tlv_end_container(&w, c_offs) == MT_OK);

    mt_wdi_tlv_view_t outer;
    assert(mt_wdi_tlv_find(buf, w.pos, 0x0200u, &outer) == MT_OK);
    /* Inner payload: (4 + 1) + (4 + 4) = 13 bytes */
    assert(outer.length == 13u);

    mt_wdi_tlv_view_t inner_u32;
    assert(mt_wdi_tlv_find(outer.value, outer.length, 0x0011u, &inner_u32) == MT_OK);
    assert(inner_u32.length == 4u);
    assert(mt_get_le32(inner_u32.value) == 0xdeadbeefu);

    /* Truncated TLV must be rejected cleanly */
    assert(mt_wdi_tlv_find(buf, w.pos - 1u, 0x0200u, &outer) == MT_ERR_BAD_FORMAT);
}

static void test_wdi_phase2_command_decoders_and_indications(void)
{
    uint8_t buf[256];
    mt_wdi_tlv_writer_t w;

    /* 1. WDI_TASK_SET_RADIO_STATE */
    mt_wdi_tlv_writer_init(&w, buf, sizeof(buf));
    assert(mt_wdi_tlv_put_u8(&w, MT_WDI_TLV_RADIO_STATE_PARAMETERS, 1u) == MT_OK);
    mt_wdi_radio_state_req_t rreq;
    assert(mt_wdi_decode_set_radio_state(buf, w.pos, &rreq) == MT_OK);
    assert(rreq.software_radio_on == true);

    /* 2. WDI_SET_POWER_STATE with Dx reason */
    mt_wdi_tlv_writer_init(&w, buf, sizeof(buf));
    assert(mt_wdi_tlv_put_u32(&w, MT_WDI_TLV_POWER_STATE, 3u) == MT_OK);
    assert(mt_wdi_tlv_put_u32(&w, MT_WDI_TLV_SET_POWER_DX_REASON, 2u) == MT_OK);
    mt_wdi_power_state_req_t preq;
    assert(mt_wdi_decode_set_power_state(buf, w.pos, &preq) == MT_OK);
    assert(preq.power_state == 3u);
    assert(preq.has_dx_reason && preq.dx_reason == 2u);

    /* 3. WDI_SET_PRIVACY_EXEMPTION_LIST (EAPOL 0x888E) */
    uint8_t ex_entry[10];
    mt_put_be16(ex_entry + 0, 0x888eu); /* network byte order */
    mt_put_le32(ex_entry + 2, MT_WDI_EXEMPT_ALWAYS);
    mt_put_le32(ex_entry + 6, MT_WDI_EXEMPT_PACKET_BOTH);

    mt_wdi_tlv_writer_init(&w, buf, sizeof(buf));
    assert(mt_wdi_tlv_put(&w, MT_WDI_TLV_PRIVACY_EXEMPTION_ENTRY, ex_entry, sizeof(ex_entry)) == MT_OK);
    mt_wdi_privacy_exemption_list_t ex_list;
    assert(mt_wdi_decode_privacy_exemption_list(buf, w.pos, &ex_list) == MT_OK);
    assert(ex_list.count == 1u);
    assert(ex_list.entries[0].ether_type == 0x888eu);
    assert(ex_list.entries[0].packet_type == MT_WDI_EXEMPT_PACKET_BOTH);

    /* 4. WDI_SET_MULTICAST_LIST */
    const uint8_t mcast[12] = {
        0x01, 0x00, 0x5e, 0x00, 0x00, 0x01,
        0x33, 0x33, 0x00, 0x00, 0x00, 0x01
    };
    mt_wdi_tlv_writer_init(&w, buf, sizeof(buf));
    assert(mt_wdi_tlv_put(&w, MT_WDI_TLV_MULTICAST_LIST, mcast, sizeof(mcast)) == MT_OK);
    mt_wdi_multicast_list_t mlist;
    assert(mt_wdi_decode_multicast_list(buf, w.pos, &mlist) == MT_OK);
    assert(mlist.count == 2u);
    assert(memcmp(mlist.addrs[1], mcast + 6, 6u) == 0);

    /* 5. WDI_SET_RECEIVE_PACKET_FILTER */
    mt_wdi_tlv_writer_init(&w, buf, sizeof(buf));
    assert(mt_wdi_tlv_put_u32(&w, MT_WDI_TLV_PACKET_FILTER_PARAMETERS,
                              MT_WDI_PKT_FILTER_DIRECTED | MT_WDI_PKT_FILTER_PROMISCUOUS) == MT_OK);
    mt_wdi_packet_filter_req_t freq;
    assert(mt_wdi_decode_packet_filter(buf, w.pos, &freq) == MT_OK);
    uint32_t fif = mt7921u_wdi_filter_to_fif(freq.filter_mask);
    assert((fif & MT7921_FILTER_ENABLE) != 0u);
    assert((fif & MT7921_FILTER_OTHER_BSS) == 0u);

    /* 6. Unsolicited Radio State Indication */
    size_t ind_len = 0;
    assert(mt_wdi_build_radio_status_indication(0u, true, false, buf, sizeof(buf), &ind_len) == MT_OK);
    assert(ind_len == MT_WDI_MSG_HDR_SIZE + 6u);
    mt_wdi_msg_hdr_t ind_hdr;
    assert(mt_wdi_parse_msg_hdr(buf, ind_len, &ind_hdr) == MT_OK);
    assert(ind_hdr.transaction_id == 0u);
    mt_wdi_tlv_view_t rview;
    assert(mt_wdi_tlv_find(buf + MT_WDI_MSG_HDR_SIZE, ind_len - MT_WDI_MSG_HDR_SIZE, MT_WDI_TLV_RADIO_STATE, &rview) == MT_OK);
    assert(rview.length == 2u);
    assert(rview.value[0] == 1u && rview.value[1] == 0u); /* hardware on, software off */
}

static void test_radio_profile_builder(void)
{
    /* Frequency math spot checks */
    assert(mt7921u_channel_to_freq_mhz(MT_BAND_2GHZ, 1u) == 2412u);
    assert(mt7921u_channel_to_freq_mhz(MT_BAND_2GHZ, 14u) == 2484u);
    assert(mt7921u_channel_to_freq_mhz(MT_BAND_5GHZ, 36u) == 5180u);
    assert(mt7921u_channel_to_freq_mhz(MT_BAND_6GHZ, 5u) == 5975u);

    /* Tri-band Wi-Fi 6E MT7921U (e.g., Netgear A8000 / TP-Link TXE50UH) */
    mt7921u_nic_capab_t cap;
    memset(&cap, 0, sizeof(cap));
    cap.has_2ghz = true;
    cap.has_5ghz = true;
    cap.has_6ghz = true;
    cap.has_ht = true;
    cap.has_vht = true;
    cap.has_he = true;
    cap.nss = 2u;
    cap.max_bw = 3u; /* 160 MHz */
    cap.tx_ldpc = true;
    cap.rx_ldpc = true;

    mt7921u_radio_profile_t prof;
    assert(mt7921u_build_radio_profile(&cap, (const uint8_t *)"US", &prof) == MT_OK);
    assert(prof.num_bands == 3u);
    assert(prof.num_phys == 6u);
    assert(prof.bands[0].band_id == MT_BAND_2GHZ && prof.bands[0].num_channels == 11u);
    assert(prof.bands[1].band_id == MT_BAND_5GHZ && prof.bands[1].num_channels == 25u);
    assert(prof.bands[2].band_id == MT_BAND_6GHZ && prof.bands[2].num_channels == 59u);
    assert(prof.bands[2].num_phy_types == 1u && prof.bands[2].phy_types[0] == MT_PHY_HE_AX);
    /* Verify 6 GHz channel 5 (index 1) is PSC (active scan allowed) while ch 1 (index 0) is passive */
    assert(prof.bands[2].channels[0].channel_num == 1u && prof.bands[2].channels[0].passive_only == true);
    assert(prof.bands[2].channels[1].channel_num == 5u && prof.bands[2].channels[1].passive_only == false);

    assert(prof.bands[1].channels[0].channel_num == 36u && prof.bands[1].channels[0].passive_only == false);

    /* ETSI: 2.4 GHz up to 13, no U-NII-3, 6 GHz only in the lower 480 MHz */
    assert(mt7921u_build_radio_profile(&cap, (const uint8_t *)"CH", &prof) == MT_OK);
    assert(prof.num_bands == 3u && prof.bands[0].num_channels == 13u);
    assert(prof.bands[0].channels[12].passive_only == false);
    const mt_band_profile_t *eu5 = &prof.bands[1];
    const mt_band_profile_t *eu6 = &prof.bands[2];
    assert(eu5->channels[eu5->num_channels - 1u].channel_num == 140u);
    assert(eu6->channels[eu6->num_channels - 1u].channel_num == 93u);

    /* World rules, used without a country or with an unknown one: no 6 GHz, passive 5 GHz */
    assert(mt7921u_build_radio_profile(&cap, (const uint8_t *)"ZZ", &prof) == MT_OK);
    assert(prof.alpha2[0] == '0' && prof.alpha2[1] == '0');
    assert(mt7921u_build_radio_profile(&cap, NULL, &prof) == MT_OK);
    assert(prof.num_bands == 2u && prof.alpha2[0] == '0');
    assert(prof.bands[0].num_channels == 13u && prof.bands[0].channels[11].passive_only == true);
    for (uint32_t i = 0u; i < prof.bands[1].num_channels; i++) {
        assert(prof.bands[1].channels[i].passive_only == true);
    }

    /* Transmit power limits, in 0.5 dBm. A channel that spans two ranges gets the lower limit. */
    assert(mt7921u_build_radio_profile(&cap, (const uint8_t *)"CH", &prof) == MT_OK);
    assert(mt7921u_max_tx_power(&prof, MT_BAND_2GHZ, 6u) == 40 && mt7921u_max_tx_power(&prof, MT_BAND_5GHZ, 36u) == 46);
    assert(mt7921u_max_tx_power(&prof, MT_BAND_5GHZ, 50u) == 40 && mt7921u_max_tx_power(&prof, MT_BAND_5GHZ, 149u) == 26);
    assert(mt7921u_max_tx_power(NULL, MT_BAND_6GHZ, 5u) == 24);
    assert(mt7921u_find_channel(&prof, MT_BAND_5GHZ, 100u)->dfs_required && !mt7921u_find_channel(&prof, MT_BAND_5GHZ, 36u)->dfs_required);
    assert(mt7921u_find_channel(&prof, MT_BAND_5GHZ, 149u) == NULL && mt7921u_find_channel(&prof, MT_BAND_2GHZ, 36u) == NULL);

    /* The firmware gets them for every band, eight channels at a time. */
    mt7921u_mcu_seq_t seq = { 0 };
    uint8_t cmd[2048];
    size_t len = 0u;
    uint8_t s = 0u;
    const uint8_t *body = cmd + 4u + sizeof(mt7921u_mcu_txd_t);
    static const uint32_t batches[3] = { 2u, 6u, 14u };
    for (uint8_t band = 0u; band < 3u; band++) {
        for (uint32_t n = 0u; n < batches[band]; n++) {
            assert(mt7921u_mcu_build_tx_power_cmd(&seq, &cap, &prof, band, n, cmd, sizeof(cmd), &len, &s) == MT_OK);
            assert(((const mt7921u_mcu_txd_t *)(cmd + 4u))->cid == 0x5du && body[5] == band + 1u && memcmp(body + 8u, "CH", 3u) == 0);
            assert(body[6] == ((band == 2u && n == 13u) ? 1u : 0u)); /* the very last message */
        }
        assert(mt7921u_mcu_build_tx_power_cmd(&seq, &cap, &prof, band, batches[band], cmd, sizeof(cmd), &len, &s) == MT_ERR_UNSUPPORTED);
    }
    assert(mt7921u_mcu_build_tx_power_cmd(&seq, &cap, &prof, 0u, 1u, cmd, sizeof(cmd), &len, &s) == MT_OK);
    assert(body[4] == 6u && body[44] == 9u && body[45] == 40u && body[44u + 162u] == 10u); /* channels 9 to 14 */
    assert(mt7921u_mcu_build_tx_power_cmd(&seq, &cap, &prof, 1u, 0u, cmd, sizeof(cmd), &len, &s) == MT_OK);
    const uint8_t *r = body + 44u;
    assert(body[4] == 8u && r[0] == 36u && r[1] == 127u && r[4] == 127u && r[5] == 46u); /* no CCK, then OFDM */
    assert(r[1u + 29u + 9u] == 46u && r[1u + 29u + 10u] == 127u && r[1u + 29u + 11u] == 127u && r[1u + 29u + 12u] == 46u);
    assert(r[161] == 46u);

    /* Dual-band Wi-Fi 6 MT7921U (no 6 GHz) */
    cap.has_6ghz = false;
    assert(mt7921u_build_radio_profile(&cap, (const uint8_t *)"US", &prof) == MT_OK);
    assert(prof.num_bands == 2u);
}

static void test_phase2_mcu_builders(void)
{
    mt7921u_mcu_seq_t seq = { 0 };
    uint8_t cmd_buf[2048];
    size_t cmd_len = 0;
    uint8_t out_seq = 0;

    /* 1. EFUSE_BUFFER_MODE */
    assert(mt7921u_mcu_build_set_eeprom_cmd(&seq, cmd_buf, sizeof(cmd_buf), &cmd_len, &out_seq) == MT_OK);
    assert(out_seq == 1u);
    const mt7921u_mcu_txd_t *txd = (const mt7921u_mcu_txd_t *)(cmd_buf + 4);
    assert(txd->cid == MT_MCU_CMD_EXT_CID);
    assert(txd->ext_cid == MT_MCU_EXT_CMD_EFUSE_BUFFER_MODE);
    assert(txd->ext_cid_ack == 1u);
    assert(cmd_buf[4 + sizeof(*txd) + 0] == MT_EE_MODE_EFUSE);
    assert(cmd_buf[4 + sizeof(*txd) + 1] == MT_EE_FORMAT_WHOLE);

    /* 2. MAC_INIT_CTRL */
    assert(mt7921u_mcu_build_mac_enable_cmd(&seq, 0u, true, cmd_buf, sizeof(cmd_buf), &cmd_len, &out_seq) == MT_OK);
    txd = (const mt7921u_mcu_txd_t *)(cmd_buf + 4);
    assert(txd->ext_cid == MT_MCU_EXT_CMD_MAC_INIT_CTRL);
    assert(cmd_buf[4 + sizeof(*txd) + 0] == 1u);
    assert(cmd_buf[4 + sizeof(*txd) + 1] == 0u);

    /* 3. SET_RX_FILTER (68-byte body) */
    assert(mt7921u_mcu_build_rx_filter_cmd(&seq, MT7921_FILTER_ENABLE, MT_RX_FILTER_BIT_SET,
                                           MT_WF_RFCR_DROP_OTHER_BEACON, cmd_buf, sizeof(cmd_buf),
                                           &cmd_len, &out_seq) == MT_OK);
    txd = (const mt7921u_mcu_txd_t *)(cmd_buf + 4);
    assert(txd->cid == MT_MCU_CE_CMD_SET_RX_FILTER);
    assert(cmd_buf[4 + sizeof(*txd) + 4] == 1u); /* mode = 1 when fif != 0 */
    assert(mt_get_le32(cmd_buf + 4 + sizeof(*txd) + 8) == MT7921_FILTER_ENABLE);
    assert(mt_get_le32(cmd_buf + 4 + sizeof(*txd) + 12) == MT_WF_RFCR_DROP_OTHER_BEACON);

    /* 4. Unified DEV_INFO_UPDATE */
    const uint8_t mac[6] = { 0x00, 0x0c, 0x43, 0x79, 0x21, 0xbb };
    assert(mt7921u_mcu_build_dev_info_cmd(&seq, 0u, 0u, mac, true, cmd_buf, sizeof(cmd_buf),
                                          &cmd_len, &out_seq) == MT_OK);
    const mt7921u_mcu_uni_txd_t *uni = (const mt7921u_mcu_uni_txd_t *)(cmd_buf + 4);
    assert(mt_get_le16(uni->cid_le) == MT_MCU_UNI_CMD_DEV_INFO_UPDATE);
    const uint8_t *dev_body = cmd_buf + 4 + sizeof(*uni);
    assert(mt_get_le16(dev_body + 4) == MT_DEV_INFO_ACTIVE);
    assert(mt_get_le16(dev_body + 6) == 12u);
    assert(dev_body[8] == 1u);
    assert(memcmp(dev_body + 10, mac, 6u) == 0);

    /* 5. SET_CHAN_DOMAIN from full tri-band profile (11 + 25 + 59 = 95 channels) */
    mt7921u_nic_capab_t cap;
    memset(&cap, 0, sizeof(cap));
    cap.has_2ghz = true;
    cap.has_5ghz = true;
    cap.has_6ghz = true;
    cap.has_he = true;
    cap.nss = 2u;

    mt7921u_radio_profile_t prof;
    assert(mt7921u_build_radio_profile(&cap, (const uint8_t *)"US", &prof) == MT_OK);
    assert(mt7921u_mcu_build_channel_domain_cmd(&seq, &prof, cmd_buf, sizeof(cmd_buf),
                                                &cmd_len, &out_seq) == MT_OK);
    txd = (const mt7921u_mcu_txd_t *)(cmd_buf + 4);
    assert(txd->cid == MT_MCU_CE_CMD_SET_CHAN_DOMAIN);
    const uint8_t *dom = cmd_buf + 4 + sizeof(*txd);
    assert(dom[0] == 'U' && dom[1] == 'S');
    assert(dom[8] == 11u && dom[9] == 25u && dom[10] == 59u);
    /* First 2.4 GHz channel = 1 */
    assert(mt_get_le16(dom + 12u) == 1u);
    /* First 5 GHz channel = 36 (at offset 12 + 11*8) */
    assert(mt_get_le16(dom + 12u + (11u * 8u)) == 36u);
    /* First 6 GHz channel = 1 (at offset 12 + 36*8) */
    assert(mt_get_le16(dom + 12u + (36u * 8u)) == 1u);
}

int main(void)
{
    test_wdi_msg_header_and_tlv_codec();
    test_wdi_phase2_command_decoders_and_indications();
    test_radio_profile_builder();
    test_phase2_mcu_builders();

    printf("All MT7921U Phase 2 WDI TLV, radio caps, and MAC MCU tests PASSED.\n");
    return 0;
}
