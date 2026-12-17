/*
 * SPDX-License-Identifier: BSD-3-Clause
 * Phase 5 unit test suite: 802.3 TX datapath, WMM TID routing, plaintext rules, RX reordering
 * with replay protection, and USB HIF_CTRL suspend/resume.
 */

#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "mt7921u/types.h"
#include "mt7921u/datapath.h"
#include "mt7921u/mac_desc.h"
#include "mt7921u/mcu.h"
#include "mt7921u/wdi_tlv.h"

static void test_tx_path(void)
{
    /* WMM TID -> USB Bulk-OUT endpoint mapping */
    assert(mt7921u_tid_to_usb_ep(0u) == MT_EP_OUT_AC_BE);
    assert(mt7921u_tid_to_usb_ep(1u) == MT_EP_OUT_AC_BK);
    assert(mt7921u_tid_to_usb_ep(4u) == MT_EP_OUT_AC_VI);
    assert(mt7921u_tid_to_usb_ep(6u) == MT_EP_OUT_AC_VO);

    uint8_t usb[256];
    memset(usb, 0xcc, sizeof(usb));
    uint8_t *eth = usb + MT_USB_TX_HEADROOM;
    memset(eth, 0, 64u);
    eth[0] = 0x01u; /* multicast */
    eth[12] = 0x08u;

    mt7921u_data_tx_opts_t opts;
    memset(&opts, 0, sizeof(opts));
    opts.wlan_idx = 1u;
    opts.tid = 6u;
    opts.qos = true;
    opts.protect = true;

    size_t len = 0u;
    mt_usb_out_ep_t ep = MT_EP_OUT_INBAND_CMD;
    assert(mt7921u_finish_usb_data_tx(usb, sizeof(usb), 64u, &opts, &len, &ep) == MT_OK);
    assert(ep == MT_EP_OUT_AC_VO && len == 136u && len == mt7921u_usb_tx_size(64u));
    assert(mt_get_le32(usb) == 128u && mt_get_le32(usb + 132u) == 0u); /* length, zero tail */
    assert((mt_get_le32(usb + 8u) & MT_TXD1_ETH_802_3) != 0u);
    assert(mt_field_get(MT_TXD1_WLAN_IDX, mt_get_le32(usb + 8u)) == 1u);
    assert((mt_get_le32(usb + 16u) & MT_TXD3_PROTECT_FRAME) != 0u);

    opts.protect = false; /* EAPOL of the first handshake */
    assert(mt7921u_finish_usb_data_tx(usb, sizeof(usb), 64u, &opts, &len, &ep) == MT_OK);
    assert((mt_get_le32(usb + 16u) & MT_TXD3_PROTECT_FRAME) == 0u);

    /* A buffer without room for the tail is refused. */
    assert(mt7921u_finish_usb_data_tx(usb, 135u, 64u, &opts, &len, &ep) != MT_OK);
}

static void test_plaintext_rules(void)
{
    mt_wdi_privacy_exemption_list_t ex;
    memset(&ex, 0, sizeof(ex));
    assert(mt7921u_rx_accept_plaintext(MT_ETH_TYPE_EAPOL, false, false, &ex));
    assert(!mt7921u_rx_accept_plaintext(MT_ETH_TYPE_EAPOL, false, true, &ex));
    assert(!mt7921u_rx_accept_plaintext(0x0800u, false, false, &ex));

    ex.count = 1u;
    ex.entries[0].ether_type = MT_ETH_TYPE_EAPOL;
    ex.entries[0].action_type = MT_WDI_EXEMPT_ALWAYS;
    ex.entries[0].packet_type = MT_WDI_EXEMPT_PACKET_UNICAST;
    assert(mt7921u_rx_accept_plaintext(MT_ETH_TYPE_EAPOL, false, true, &ex));
    assert(!mt7921u_rx_accept_plaintext(MT_ETH_TYPE_EAPOL, true, true, &ex));
}

static mt7921u_rx_pool_t g_pool;

static void feed(uint16_t seq, uint64_t pn, uint64_t now)
{
    mt7921u_rx_slot_t *s = mt7921u_rx_pool_alloc(&g_pool);
    assert(s != NULL);
    memset(&s->meta, 0, sizeof(s->meta));
    s->len = 2u;
    mt_put_le16(s->data, seq);
    s->meta.reorder = true;
    s->meta.seq = seq;
    s->meta.amsdu_last = true;
    s->meta.amsdu_first = true;
    s->meta.check_pn = true;
    s->meta.pn = pn;
    mt7921u_rx_pool_input(&g_pool, s, now);
}

static void expect(uint16_t seq)
{
    const mt7921u_rx_slot_t *s = mt7921u_rx_pool_peek(&g_pool);
    assert(s != NULL && mt_get_le16(s->data) == seq);
    mt7921u_rx_pool_pop(&g_pool);
}

static uint32_t free_slots(void)
{
    static mt7921u_rx_slot_t *held[MT_RX_POOL_SLOTS + 1u];
    uint32_t n = 0u;
    while ((held[n] = mt7921u_rx_pool_alloc(&g_pool)) != NULL) {
        n++;
    }
    for (uint32_t i = 0u; i < n; i++) {
        mt7921u_rx_pool_free(&g_pool, held[i]);
    }
    return n;
}

static void test_rx_reordering(void)
{
    mt7921u_rx_pool_init(&g_pool);
    mt7921u_rx_pool_set_pairwise_key(&g_pool, 0u);
    mt7921u_rx_pool_ba_start(&g_pool, 0u, 4094u, 64u);

    /* Out of order across the sequence number wrap */
    feed(4095u, 2u, 0u);
    assert(mt7921u_rx_pool_peek(&g_pool) == NULL);
    feed(0u, 3u, 0u);
    feed(0u, 3u, 0u); /* duplicate */
    feed(4094u, 1u, 0u);
    expect(4094u);
    expect(4095u);
    expect(0u);
    assert(mt7921u_rx_pool_peek(&g_pool) == NULL);

    /* A hole is given up after the time-out. */
    feed(2u, 5u, 1000u);
    assert(!mt7921u_rx_pool_tick(&g_pool, 1050u));
    assert(mt7921u_rx_pool_tick(&g_pool, 1000u + MT_RX_REORDER_TIMEOUT_MS));
    expect(2u);
    feed(1u, 4u, 1200u); /* too late now */
    assert(mt7921u_rx_pool_peek(&g_pool) == NULL);

    /* A frame beyond the window pushes it forward. */
    feed(4u, 7u, 1300u);
    feed(200u, 8u, 1300u);
    expect(4u);
    assert(mt7921u_rx_pool_peek(&g_pool) == NULL);

    /* Ending the session releases what is held; a replayed packet number is dropped. */
    mt7921u_rx_pool_ba_stop(&g_pool, 0u);
    expect(200u);
    const uint64_t before = g_pool.replays;
    feed(201u, 8u, 1400u);
    assert(mt7921u_rx_pool_peek(&g_pool) == NULL && g_pool.replays == before + 1u);
    feed(202u, 9u, 1400u);
    expect(202u);
    assert(free_slots() == MT_RX_POOL_SLOTS); /* nothing leaked */

    /* Random order, duplicates and losses: frames come out once, in order, and no slot leaks. */
    mt7921u_rx_pool_reset(&g_pool);
    mt7921u_rx_pool_ba_start(&g_pool, 0u, 0u, 64u);
    uint32_t rnd = 12345u;
    uint32_t base = 0u;
    uint32_t last = 0u;
    bool any = false;
    for (uint32_t i = 0u; i < 50000u; i++) {
        rnd = rnd * 1103515245u + 12345u;
        const uint32_t seq = base + ((rnd >> 16u) % 40u);
        mt7921u_rx_slot_t *s = mt7921u_rx_pool_alloc(&g_pool);
        assert(s != NULL);
        memset(&s->meta, 0, sizeof(s->meta));
        s->len = 4u;
        mt_put_le32(s->data, seq);
        s->meta.reorder = true;
        s->meta.seq = (uint16_t)(seq & 0xfffu);
        s->meta.amsdu_first = s->meta.amsdu_last = true;
        mt7921u_rx_pool_input(&g_pool, s, i);
        (void)mt7921u_rx_pool_tick(&g_pool, i);
        const mt7921u_rx_slot_t *out;
        while ((out = mt7921u_rx_pool_peek(&g_pool)) != NULL) {
            const uint32_t v = mt_get_le32(out->data);
            assert(!any || v > last);
            last = v;
            any = true;
            mt7921u_rx_pool_pop(&g_pool);
        }
        base += (i % 3u == 0u) ? 1u : 0u;
    }
    mt7921u_rx_pool_ba_stop(&g_pool, 0u);
    while (mt7921u_rx_pool_peek(&g_pool) != NULL) {
        mt7921u_rx_pool_pop(&g_pool);
    }
    assert(free_slots() == MT_RX_POOL_SLOTS);
}

static void test_hif_suspend_mcu_builder(void)
{
    mt7921u_mcu_seq_t seq = { 0 };
    uint8_t cmd_buf[256];
    size_t cmd_len = 0u;
    uint8_t out_seq = 0u;
    const mt7921u_mcu_uni_txd_t *uni;

    /* MCU_UNI_CMD_HIF_CTRL USB suspend & resume */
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
    test_tx_path();
    test_plaintext_rules();
    test_rx_reordering();
    test_hif_suspend_mcu_builder();

    printf("All MT7921U Phase 5 datapath, RX reordering and USB suspend tests PASSED.\n");
    return 0;
}
