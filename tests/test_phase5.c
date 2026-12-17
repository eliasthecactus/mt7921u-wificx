/*
 * SPDX-License-Identifier: BSD-3-Clause
 * Phase 5 unit test suite: 802.3 TX datapath, WMM TID routing, privacy-exemption filter,
 * RX staging ring wrap-around, A-MPDU STA_REC_BA, and USB HIF_CTRL suspend/resume.
 */

#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "mt7921u/types.h"
#include "mt7921u/datapath.h"
#include "mt7921u/mac_desc.h"
#include "mt7921u/mcu.h"
#include "mt7921u/wdi_tlv.h"

static void test_wmm_qos_and_privacy_exemption_tx(void)
{
    /* WMM TID -> USB Bulk-OUT endpoint mapping */
    assert(mt7921u_tid_to_usb_ep(0u) == MT_EP_OUT_AC_BE);
    assert(mt7921u_tid_to_usb_ep(1u) == MT_EP_OUT_AC_BK);
    assert(mt7921u_tid_to_usb_ep(4u) == MT_EP_OUT_AC_VI);
    assert(mt7921u_tid_to_usb_ep(6u) == MT_EP_OUT_AC_VO);
    assert(mt7921u_tid_to_lmac_q(6u) == 3u);

    /* EAPOL (0x888E) frame with exemption list stays unencrypted; IPv4 (0x0800) encrypts */
    mt_wdi_privacy_exemption_list_t ex;
    memset(&ex, 0, sizeof(ex));
    ex.count = 1u;
    ex.entries[0].ether_type = MT_ETH_TYPE_EAPOL;
    ex.entries[0].exempt_action_type = MT_WDI_EXEMPT_ALWAYS;
    ex.entries[0].exempt_packet_type = MT_WDI_EXEMPT_PACKET_BOTH;

    uint8_t eapol_eth[64];
    memset(eapol_eth, 0, sizeof(eapol_eth));
    eapol_eth[0] = 0x60u; /* Unicast DA */
    eapol_eth[12] = 0x88u;
    eapol_eth[13] = 0x8eu;

    uint8_t ipv4_mcast[64];
    memset(ipv4_mcast, 0, sizeof(ipv4_mcast));
    ipv4_mcast[0] = 0x01u; /* Multicast DA */
    ipv4_mcast[12] = 0x08u;
    ipv4_mcast[13] = 0x00u;

    assert(mt7921u_eth_should_encrypt(eapol_eth, sizeof(eapol_eth), true, &ex) == false);
    assert(mt7921u_eth_should_encrypt(ipv4_mcast, sizeof(ipv4_mcast), true, &ex) == true);
    assert(mt7921u_eth_should_encrypt(ipv4_mcast, sizeof(ipv4_mcast), false, &ex) == false);

    /* Build USB data TX packet for encrypted multicast IPv4 on Voice TID 6 */
    mt7921u_data_tx_opts_t opts = {
        .wlan_idx = 1u,
        .own_mac_idx = 0u,
        .tid = 6u,
        .pid = 9u,
        .link_encrypted = true,
        .checksum_offload = true,
        .exemptions = &ex
    };

    uint8_t usb_buf[256];
    size_t usb_len = 0u;
    mt_usb_out_ep_t ep = MT_EP_OUT_INBAND_CMD;

    assert(mt7921u_build_usb_data_tx(ipv4_mcast, sizeof(ipv4_mcast), &opts,
                                     usb_buf, sizeof(usb_buf), &usb_len, &ep) == MT_OK);
    assert(ep == MT_EP_OUT_AC_VO);
    /* 4 USB hdr + 64 TXD + 64 Eth = 132 -> + 4 zero tail = 136 bytes */
    assert(usb_len == 136u);
    assert(mt_get_le32(usb_buf) == 128u);

    uint32_t dw1 = mt_get_le32(usb_buf + 4u + 4u);
    uint32_t dw2 = mt_get_le32(usb_buf + 4u + 8u);
    uint32_t dw3 = mt_get_le32(usb_buf + 4u + 12u);
    uint32_t dw7 = mt_get_le32(usb_buf + 4u + 28u);

    assert((dw1 & MT_TXD1_ETH_802_3) != 0u);
    assert(mt_field_get(MT_TXD1_TID, dw1) == 6u);
    assert((dw2 & MT_TXD2_MULTICAST) != 0u);
    assert((dw3 & MT_TXD3_PROTECT_FRAME) != 0u);
    assert((dw3 & MT_TXD3_NO_ACK) != 0u);
    assert((dw7 & (MT_TXD7_IP_SUM | MT_TXD7_UDP_TCP_SUM)) == (MT_TXD7_IP_SUM | MT_TXD7_UDP_TCP_SUM));

    /* Verify EAPOL frame does NOT set MT_TXD3_PROTECT_FRAME */
    assert(mt7921u_build_usb_data_tx(eapol_eth, sizeof(eapol_eth), &opts,
                                     usb_buf, sizeof(usb_buf), &usb_len, &ep) == MT_OK);
    dw3 = mt_get_le32(usb_buf + 4u + 12u);
    assert((dw3 & MT_TXD3_PROTECT_FRAME) == 0u);
}

static void test_rx_staging_ring_fifo_and_wraparound(void)
{
    mt7921u_rx_staging_ring_t ring;
    mt7921u_rx_ring_init(&ring);
    assert(mt7921u_rx_ring_count(&ring) == 0u);

    uint8_t frame[32];
    uint8_t out[32];
    size_t out_len = 0u;

    /* Fill ring completely */
    for (uint32_t i = 0u; i < MT_RX_STAGING_RING_CAP; i++) {
        memset(frame, (int)i, sizeof(frame));
        assert(mt7921u_rx_ring_push(&ring, frame, sizeof(frame)) == MT_OK);
    }
    assert(mt7921u_rx_ring_count(&ring) == MT_RX_STAGING_RING_CAP);
    assert(mt7921u_rx_ring_push(&ring, frame, sizeof(frame)) == MT_ERR_NO_MEM);

    /* Pop half, push half again to exercise circular index wrap-around */
    for (uint32_t i = 0u; i < 32u; i++) {
        assert(mt7921u_rx_ring_pop(&ring, out, sizeof(out), &out_len) == MT_OK);
        assert(out_len == sizeof(frame) && out[0] == (uint8_t)i);
    }
    assert(mt7921u_rx_ring_count(&ring) == 32u);

    for (uint32_t i = 0u; i < 32u; i++) {
        memset(frame, (int)(0x80u + i), sizeof(frame));
        assert(mt7921u_rx_ring_push(&ring, frame, sizeof(frame)) == MT_OK);
    }
    assert(mt7921u_rx_ring_count(&ring) == MT_RX_STAGING_RING_CAP);

    /* Buffer too small preserves entry without dropping */
    assert(mt7921u_rx_ring_pop(&ring, out, 16u, &out_len) == MT_ERR_BUFFER_TOO_SMALL);
    assert(mt7921u_rx_ring_count(&ring) == MT_RX_STAGING_RING_CAP);

    /* Drain remaining 64 entries and verify strict FIFO ordering */
    for (uint32_t i = 32u; i < 64u; i++) {
        assert(mt7921u_rx_ring_pop(&ring, out, sizeof(out), &out_len) == MT_OK);
        assert(out[0] == (uint8_t)i);
    }
    for (uint32_t i = 0u; i < 32u; i++) {
        assert(mt7921u_rx_ring_pop(&ring, out, sizeof(out), &out_len) == MT_OK);
        assert(out[0] == (uint8_t)(0x80u + i));
    }
    assert(mt7921u_rx_ring_count(&ring) == 0u);
    assert(mt7921u_rx_ring_pop(&ring, out, sizeof(out), &out_len) == MT_ERR_BAD_FORMAT);
}

static void test_sta_ba_and_hif_suspend_mcu_builders(void)
{
    mt7921u_mcu_seq_t seq = { 0 };
    uint8_t cmd_buf[256];
    size_t cmd_len = 0u;
    uint8_t out_seq = 0u;

    /* 1. STA_REC_BA (TX originator, TID 0, A-MSDU enabled, win_size=256) */
    assert(mt7921u_mcu_build_uni_sta_ba_cmd(&seq, 0u, 1u, 0u, true, true, true, 123u, 256u,
                                            cmd_buf, sizeof(cmd_buf), &cmd_len, &out_seq) == MT_OK);
    const mt7921u_mcu_uni_txd_t *uni = (const mt7921u_mcu_uni_txd_t *)(cmd_buf + 4);
    assert(mt_get_le16(uni->cid_le) == MT_MCU_UNI_CMD_STA_REC_UPDATE);
    const uint8_t *ba_tlv = cmd_buf + 4 + sizeof(*uni) + 8u; /* after sta_req_hdr */
    assert(mt_get_le16(ba_tlv + 0u) == MT_STA_REC_BA);
    assert(mt_get_le16(ba_tlv + 2u) == 12u);
    assert(ba_tlv[4] == 0u);                     /* tid */
    assert(ba_tlv[5] == MT_BA_TYPE_ORIGINATOR);  /* TX BA */
    assert(ba_tlv[6] == 1u && ba_tlv[7] == 1u);  /* amsdu=1, ba_en=1 */
    assert(mt_get_le16(ba_tlv + 8u) == 123u);    /* ssn */
    assert(mt_get_le16(ba_tlv + 10u) == 256u);   /* winsize */

    /* 2. MCU_UNI_CMD_HIF_CTRL USB suspend & resume */
    assert(mt7921u_mcu_build_hif_suspend_cmd(&seq, true, cmd_buf, sizeof(cmd_buf), &cmd_len, &out_seq) == MT_OK);
    uni = (const mt7921u_mcu_uni_txd_t *)(cmd_buf + 4);
    assert(mt_get_le16(uni->cid_le) == MT_MCU_UNI_CMD_HIF_CTRL);
    const uint8_t *hif = cmd_buf + 4 + sizeof(*uni);
    assert(hif[0] == MT_HIF_TYPE_USB);
    assert(mt_get_le16(hif + 4u) == 0u);  /* UNI_HIF_CTRL_BASIC */
    assert(mt_get_le16(hif + 6u) == 12u);
    assert(hif[8] == 1u);                 /* suspend=true */

    assert(mt7921u_mcu_build_hif_suspend_cmd(&seq, false, cmd_buf, sizeof(cmd_buf), &cmd_len, &out_seq) == MT_OK);
    assert(hif[8] == 0u);                 /* suspend=false */
}

int main(void)
{
    test_wmm_qos_and_privacy_exemption_tx();
    test_rx_staging_ring_fifo_and_wraparound();
    test_sta_ba_and_hif_suspend_mcu_builders();

    printf("All MT7921U Phase 5 datapath, RX ring, BA, and Modern Standby tests PASSED.\n");
    return 0;
}
