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

/* 802.11 frames from and for Windows, Ethernet frames for the chip */
static void test_frame_translation(void)
{
    const uint8_t bssid[6] = { 0x60u, 0x38u, 0xe0u, 0xaau, 0xbbu, 0xccu };
    const uint8_t da[6] = { 0x02u, 1u, 1u, 1u, 1u, 1u };
    const uint8_t sa[6] = { 0x02u, 2u, 2u, 2u, 2u, 2u };
    uint8_t f[128];
    uint8_t eth[14];
    size_t off = 0u;

    memset(f, 0, sizeof(f));
    mt_put_le16(f, 0x0108u); /* data, to the DS */
    memcpy(f + 4u, bssid, 6u);
    memcpy(f + 10u, sa, 6u);
    memcpy(f + 16u, da, 6u);
    memcpy(f + 24u, "\xaa\xaa\x03\0\0\0\x08\x06", 8u);
    assert(mt7921u_80211_to_ethernet(f, 60u, eth, &off) == MT_OK && off == 32u);
    assert(memcmp(eth, da, 6u) == 0 && memcmp(eth + 6u, sa, 6u) == 0 && mt_get_be16(eth + 12u) == 0x0806u);

    /* QoS and HT control make the header longer. */
    memmove(f + 30u, f + 24u, 8u);
    memset(f + 24u, 0, 6u);
    mt_put_le16(f, 0x8188u);
    assert(mt7921u_80211_to_ethernet(f, 60u, eth, &off) == MT_OK && off == 38u && mt_get_be16(eth + 12u) == 0x0806u);

    /* IEEE 802.3 with a length: the LLC header belongs to the payload */
    mt_put_le16(f, 0x0108u);
    memcpy(f + 24u, "\x42\x42\x03", 3u);
    assert(mt7921u_80211_to_ethernet(f, 60u, eth, &off) == MT_OK && off == 24u && mt_get_be16(eth + 12u) == 36u);

    /* AppleTalk ARP keeps its SNAP header in RFC 1042 form, but not in bridge tunnel form. */
    memcpy(f + 24u, "\xaa\xaa\x03\0\0\0\x80\xf3", 8u);
    assert(mt7921u_80211_to_ethernet(f, 60u, eth, &off) == MT_OK && off == 24u);
    f[29] = 0xf8u;
    assert(mt7921u_80211_to_ethernet(f, 60u, eth, &off) == MT_OK && off == 32u && mt_get_be16(eth + 12u) == 0x80f3u);

    /* Not usable: management, null data, too short */
    mt_put_le16(f, 0x0000u);
    assert(mt7921u_80211_to_ethernet(f, 60u, eth, &off) != MT_OK);
    mt_put_le16(f, 0x0148u);
    assert(mt7921u_80211_to_ethernet(f, 60u, eth, &off) != MT_OK);
    mt_put_le16(f, 0x0188u);
    assert(mt7921u_80211_to_ethernet(f, 26u, eth, &off) != MT_OK && mt7921u_80211_to_ethernet(f, 23u, eth, &off) != MT_OK);

    /* The other direction, and back again */
    static const uint16_t types[4] = { 0x0800u, 46u, MT_ETH_TYPE_AARP, 0x86ddu };
    for (size_t i = 0u; i < 4u; i++) {
        uint8_t in[60];
        uint8_t out[78];
        size_t len = 0u;
        for (size_t k = 0u; k < sizeof(in); k++) {
            in[k] = (uint8_t)(k + 1u);
        }
        memcpy(in, da, 6u);
        memcpy(in + 6u, sa, 6u);
        mt_put_be16(in + 12u, types[i]);
        assert(mt7921u_ethernet_to_80211(in, sizeof(in), bssid, out, sizeof(out), &len) == MT_OK);
        assert(len == ((types[i] == 46u) ? 70u : 78u) && mt_get_le16(out) == 0x0208u);
        assert(memcmp(out + 4u, da, 6u) == 0 && memcmp(out + 10u, bssid, 6u) == 0 && memcmp(out + 16u, sa, 6u) == 0);
        assert(mt7921u_80211_to_ethernet(out, len, eth, &off) == MT_OK);
        assert(memcmp(eth, in, 14u) == 0 && len - off == 46u && memcmp(out + off, in + 14u, 46u) == 0);
        assert(mt7921u_ethernet_to_80211(in, sizeof(in), bssid, out, len - 1u, &len) == MT_ERR_BUFFER_TOO_SMALL);
    }
}

static void test_slow_frames(void)
{
    /* The lowest basic rate; without one the lowest rate, and without any the band's first. */
    const uint8_t g[] = { 0x02u, 0x04u, 0x8bu, 0x96u, 0x0cu };
    const uint8_t only_24[] = { 0x0cu, 0x12u, 0xb0u, 0x48u };
    const uint8_t no_basic[] = { 0x12u, 0x18u };
    const uint16_t cck = (uint16_t)mt_field_prep(MT_TX_RATE_MODE, MT_TX_RATE_MODE_CCK);
    const uint16_t ofdm = (uint16_t)mt_field_prep(MT_TX_RATE_MODE, MT_TX_RATE_MODE_OFDM);
    assert(mt7921u_lowest_basic_rate(g, sizeof(g), true) == (cck | 2u));          /* 5.5 Mbps */
    assert(mt7921u_lowest_basic_rate(only_24, sizeof(only_24), false) == (ofdm | 9u)); /* 24 Mbps */
    assert(mt7921u_lowest_basic_rate(no_basic, sizeof(no_basic), false) == (ofdm | 15u));
    assert(mt7921u_lowest_basic_rate(NULL, 0u, true) == cck && mt7921u_lowest_basic_rate(NULL, 0u, false) == (ofdm | 11u));

    /* The key handshake leaves with an 802.11 header at that rate, everything else as Ethernet. */
    uint8_t usb[256];
    uint8_t *eth = usb + MT_USB_TX_HEADROOM;
    mt7921u_data_tx_opts_t opts;
    size_t len = 0u;
    mt_usb_out_ep_t ep = MT_EP_OUT_INBAND_CMD;
    memset(usb, 0x33, sizeof(usb));
    memset(eth, 0x11, 6u);
    memset(eth + 6u, 0x22, 6u);
    mt_put_be16(eth + 12u, MT_ETH_TYPE_EAPOL);
    memset(&opts, 0, sizeof(opts));
    memset(opts.bssid, 0x44, 6u);
    opts.qos = true;
    opts.hw_amsdu = true;
    opts.protect = true;
    opts.min_rate = (uint16_t)(ofdm | 11u);
    opts.num_antennas = 2u;
    assert(mt7921u_finish_usb_data_tx(usb, sizeof(usb), 64u, &opts, &len, &ep) == MT_OK);
    assert(ep == MT_EP_OUT_AC_VO && len == mt7921u_usb_tx_size(84u) && mt_get_le32(usb) == 64u + 84u);
    assert(mt_field_get(MT_TXD1_HDR_FORMAT, mt_get_le32(usb + 8u)) == MT_HDR_FORMAT_802_11);
    assert((mt_get_le32(usb + 12u) & MT_TXD2_FIX_RATE) != 0u);
    assert(mt_field_get(MT_TXD6_TX_RATE, mt_get_le32(usb + 28u)) == opts.min_rate);
    assert((mt_get_le32(usb + 32u) & MT_TXD7_HW_AMSDU) == 0u);
    assert(mt_get_le16(eth) == 0x4188u && eth[4] == 0x44u && eth[10] == 0x22u && eth[16] == 0x11u && eth[24] == 7u);
    assert(mt_get_be16(eth + 32u) == MT_ETH_TYPE_EAPOL && eth[34] == 0x33u && eth[83] == 0x33u && eth[84] == 0u);

    /* Management frames use the endpoint of the management queue. */
    uint8_t frame[33] = { 0xd0u };
    mt7921u_mgmt_tx_opts_t mgmt;
    memset(&mgmt, 0, sizeof(mgmt));
    mgmt.rate = opts.min_rate;
    assert(mt7921u_build_usb_mgmt_tx(frame, sizeof(frame), &mgmt, usb, sizeof(usb), &len, &ep) == MT_OK);
    assert(ep == MT_EP_OUT_HCCA && mt_field_get(MT_TXD6_TX_RATE, mt_get_le32(usb + 28u)) == opts.min_rate);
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

/* One subframe of an A-MSDU */
static void feed_sub(uint8_t tid, uint16_t seq, uint64_t pn, bool first, bool last, uint64_t now)
{
    mt7921u_rx_slot_t *s = mt7921u_rx_pool_alloc(&g_pool);
    assert(s != NULL);
    s->len = 2u;
    mt_put_le16(s->data, seq);
    s->meta.reorder = true;
    s->meta.tid = tid;
    s->meta.seq = seq;
    s->meta.is_amsdu = true;
    s->meta.amsdu_first = first;
    s->meta.amsdu_last = last;
    s->meta.check_pn = true;
    s->meta.pn = pn;
    mt7921u_rx_pool_input(&g_pool, s, now);
}

static void feed_group(uint8_t key_id, uint8_t tid, uint64_t pn, bool fresh)
{
    mt7921u_rx_slot_t *s = mt7921u_rx_pool_alloc(&g_pool);
    s->len = 2u;
    s->meta.is_multicast = true;
    s->meta.check_pn = true;
    s->meta.key_id = key_id;
    s->meta.tid = tid;
    s->meta.pn = pn;
    mt7921u_rx_pool_input(&g_pool, s, 0u);
    assert((mt7921u_rx_pool_peek(&g_pool) != NULL) == fresh);
    mt7921u_rx_pool_pop(&g_pool);
}

static void test_rx_session_details(void)
{
    mt7921u_rx_pool_init(&g_pool);
    mt7921u_rx_pool_ba_start(&g_pool, 0u, 10u, 64u);

    /* An A-MSDU whose last subframe got lost ends with the next frame. */
    feed_sub(0u, 10u, 1u, true, false, 0u);
    feed_sub(0u, 10u, 1u, false, false, 0u);
    feed(11u, 2u, 0u);
    expect(10u);
    expect(10u);
    expect(11u);
    assert(mt7921u_rx_pool_peek(&g_pool) == NULL && !mt7921u_rx_pool_holds(&g_pool));

    /* The same while it waits behind a gap */
    feed_sub(0u, 13u, 4u, true, false, 0u);
    feed(14u, 5u, 0u);
    assert(mt7921u_rx_pool_peek(&g_pool) == NULL);
    feed(12u, 3u, 0u);
    expect(12u);
    expect(13u);
    expect(14u);

    /* A block-ack request releases what waits for lost frames, and never moves backwards. */
    feed(17u, 8u, 0u);
    feed(20u, 9u, 0u);
    mt7921u_rx_pool_bar(&g_pool, 0u, 5u);
    assert(mt7921u_rx_pool_peek(&g_pool) == NULL);
    mt7921u_rx_pool_bar(&g_pool, 0u, 17u);
    expect(17u);
    assert(mt7921u_rx_pool_peek(&g_pool) == NULL);
    mt7921u_rx_pool_bar(&g_pool, 0u, 19u);
    assert(mt7921u_rx_pool_peek(&g_pool) == NULL);
    mt7921u_rx_pool_bar(&g_pool, 0u, 20u);
    expect(20u);
    mt7921u_rx_pool_bar(&g_pool, 3u, 0u); /* no such session */

    /* Frames that were sent before the session began still count, but only before it is used. */
    mt7921u_rx_pool_ba_start(&g_pool, 0u, 30u, 64u);
    feed(29u, 10u, 0u);
    expect(29u);
    feed(30u, 11u, 0u);
    expect(30u);
    feed(29u, 12u, 0u);
    assert(mt7921u_rx_pool_peek(&g_pool) == NULL);

    /* Voice does not wait as long as other traffic. */
    mt7921u_rx_pool_ba_start(&g_pool, 6u, 0u, 64u);
    feed_sub(6u, 1u, 1u, true, true, 0u);
    assert(!mt7921u_rx_pool_tick(&g_pool, MT_RX_REORDER_TIMEOUT_AV_MS - 1u));
    assert(mt7921u_rx_pool_tick(&g_pool, MT_RX_REORDER_TIMEOUT_AV_MS));
    expect(1u);

    /* Group keys count per key and TID. */
    mt7921u_rx_pool_set_group_key(&g_pool, 1u, 5u);
    feed_group(1u, 0u, 5u, false);
    feed_group(1u, 0u, 9u, true);
    feed_group(1u, 6u, 6u, true);
    feed_group(1u, 0u, 9u, false);
    feed_group(2u, 0u, 1u, true);
    mt7921u_rx_pool_reset(&g_pool);
    assert(free_slots() == MT_RX_POOL_SLOTS);

    /* A normal frame that was turned into an A-MSDU shows its LLC header as an address. */
    assert(mt7921u_rx_amsdu_is_forged((const uint8_t *)"\xaa\xaa\x03\0\0\0"));
    assert(!mt7921u_rx_amsdu_is_forged((const uint8_t *)"\x02\xaa\x03\0\0\0"));
}

static void test_protected_management(void)
{
    mt7921u_rxd_info_t info;
    uint8_t f[24u + 2u + 18u];
    uint8_t *mme = f + 26u;

    mt7921u_rx_pool_init(&g_pool);
    memset(&info, 0, sizeof(info));
    memset(f, 0, sizeof(f));
    assert(!mt7921u_rx_pool_mgmt_is_protected(&g_pool, &info, f, sizeof(f)));

    /* Unicast: encrypted, with a number */
    mt7921u_rx_pool_set_pairwise_key(&g_pool, 7u);
    info.decrypted = true;
    info.has_pn = true;
    info.pn = 7u;
    assert(!mt7921u_rx_pool_mgmt_is_protected(&g_pool, &info, f, sizeof(f)));
    info.pn = 8u;
    assert(mt7921u_rx_pool_mgmt_is_protected(&g_pool, &info, f, sizeof(f)));
    assert(!mt7921u_rx_pool_mgmt_is_protected(&g_pool, &info, f, sizeof(f)));

    /* Group addressed: the number is in the element at the end */
    memset(&info, 0, sizeof(info));
    info.bip_verified = true;
    mme[0] = 76u;
    mme[1] = 16u;
    mt_put_le16(mme + 2u, 4u);
    mt_put_le32(mme + 4u, 3u);
    mt7921u_rx_pool_set_igtk(&g_pool, 4u, 2u);
    assert(mt7921u_rx_pool_mgmt_is_protected(&g_pool, &info, f, sizeof(f)));
    assert(!mt7921u_rx_pool_mgmt_is_protected(&g_pool, &info, f, sizeof(f)));
    mt_put_le16(mme + 2u, 6u); /* that one protects beacons */
    assert(!mt7921u_rx_pool_mgmt_is_protected(&g_pool, &info, f, sizeof(f)));
    assert(!mt7921u_rx_pool_mgmt_is_protected(&g_pool, &info, f, 30u));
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
    test_frame_translation();
    test_slow_frames();
    test_plaintext_rules();
    test_rx_reordering();
    test_rx_session_details();
    test_protected_management();
    test_hif_suspend_mcu_builder();

    printf("All MT7921U Phase 5 datapath, RX reordering and USB suspend tests PASSED.\n");
    return 0;
}
