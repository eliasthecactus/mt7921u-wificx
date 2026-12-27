/*
 * SPDX-License-Identifier: BSD-3-Clause
 * Phase 4 unit test suite: access point capability parsing, the station MLME (open, WPA2 and SAE,
 * time-outs, protected management frames, block ack), BSS/STA_REC/key/BA commands and the WDI
 * connect and key messages.
 */

#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "mt7921u/types.h"
#include "mt7921u/ap_caps.h"
#include "mt7921u/mcu.h"
#include "mt7921u/mlme.h"
#include "mt7921u/wdi_tlv.h"

static const uint8_t g_sta[6] = { 0x00, 0x0c, 0x43, 0x79, 0x21, 0x01 };
static const uint8_t g_ap[6] = { 0x60, 0x38, 0xe0, 0xaa, 0xbb, 0xcc };

static mt7921u_nic_capab_t test_nic(void)
{
    mt7921u_nic_capab_t nic;
    memset(&nic, 0, sizeof(nic));
    nic.has_2ghz = nic.has_5ghz = nic.has_6ghz = true;
    nic.has_ht = nic.has_vht = nic.has_he = true;
    nic.nss = 2u;
    nic.max_bw = 3u;
    nic.tx_ldpc = nic.rx_ldpc = true;
    return nic;
}

static size_t put_ie(uint8_t *b, size_t pos, uint8_t id, const uint8_t *d, size_t len)
{
    b[pos++] = id;
    b[pos++] = (uint8_t)len;
    memcpy(b + pos, d, len);
    return pos + len;
}

/* Beacon body of an 80 MHz Wi-Fi 6 AP on channel 36 with the given RSN AKM (2 = PSK, 8 = SAE). */
static size_t build_beacon_body(uint8_t *b, uint8_t akm, bool mfp_required)
{
    memset(b, 0, 12u);
    mt_put_le16(b + 8u, 100u);
    mt_put_le16(b + 10u, 0x0011u);
    size_t pos = 12u;
    static const uint8_t rates[8] = { 0x8cu, 0x12u, 0x98u, 0x24u, 0xb0u, 0x48u, 0x60u, 0x6cu };
    static const uint8_t tim[4] = { 0u, 3u, 0u, 0u };
    pos = put_ie(b, pos, 0u, (const uint8_t *)"HomeWiFi", 8u);
    pos = put_ie(b, pos, 1u, rates, 8u);
    pos = put_ie(b, pos, 5u, tim, 4u);
    uint8_t rsn[26] = { 1u, 0u, 0x00, 0x0f, 0xac, 4u, 1u, 0u, 0x00, 0x0f, 0xac, 4u, 1u, 0u, 0x00, 0x0f, 0xac, akm,
                        0u, 0u, 0u, 0u, 0x00, 0x0f, 0xac, 6u };
    mt_put_le16(rsn + 18u, mfp_required ? 0x00c0u : 0x0080u);
    pos = put_ie(b, pos, 48u, rsn, sizeof(rsn));
    uint8_t ht[26] = { 0xefu, 0x09u, 0x17u, 0xffu, 0xffu };
    pos = put_ie(b, pos, 45u, ht, sizeof(ht));
    uint8_t hto[22] = { 36u, 0x05u };
    pos = put_ie(b, pos, 61u, hto, sizeof(hto));
    const uint8_t vht[12] = { 0xb2u, 0x79u, 0x8bu, 0x0fu, 0xfau, 0xffu, 0x00u, 0x00u, 0xfau, 0xffu, 0x00u, 0x00u };
    pos = put_ie(b, pos, 191u, vht, sizeof(vht));
    const uint8_t vhto[5] = { 1u, 42u, 0u, 0xfcu, 0xffu };
    pos = put_ie(b, pos, 192u, vhto, sizeof(vhto));
    uint8_t he[22] = { 35u, 0x01u, 0x00u, 0x08u, 0x1au, 0x40u, 0x00u, 0x04u, 0x60u };
    mt_put_le16(he + 18u, 0xfffau);
    mt_put_le16(he + 20u, 0xfffau);
    pos = put_ie(b, pos, 255u, he, sizeof(he));
    const uint8_t heo[7] = { 36u, 0x04u, 0x00u, 0x00u, 0x2bu, 0xfcu, 0xffu };
    pos = put_ie(b, pos, 255u, heo, sizeof(heo));
    const uint8_t wmm[24] = { 0x00, 0x50, 0xf2, 2u, 1u, 1u, 0u, 0u, 0x03u, 0xa4u, 0u, 0u, 0x27u, 0xa4u, 0u, 0u,
                              0x42u, 0x43u, 94u, 0u, 0x62u, 0x32u, 47u, 0u };
    pos = put_ie(b, pos, 221u, wmm, sizeof(wmm));
    return pos;
}

static size_t build_peer_frame(uint8_t *f, uint8_t stype, const uint8_t *body, size_t len)
{
    memset(f, 0, MT_IEEE80211_MGMT_HDR_LEN);
    mt_put_le16(f, (uint16_t)(stype << 4u));
    memcpy(f + 4u, g_sta, 6u);
    memcpy(f + 10u, g_ap, 6u);
    memcpy(f + 16u, g_ap, 6u);
    memcpy(f + MT_IEEE80211_MGMT_HDR_LEN, body, len);
    return MT_IEEE80211_MGMT_HDR_LEN + len;
}

static void fill_params(mt7921u_connect_params_t *p, uint32_t auth, uint8_t akm, bool mfp_required)
{
    uint8_t body[512];
    memset(p, 0, sizeof(*p));
    p->ssid_len = 8u;
    memcpy(p->ssid, "HomeWiFi", 8u);
    p->num_auth_algos = 1u;
    p->auth_algos[0] = auth;
    p->num_unicast_ciphers = 1u;
    p->unicast_ciphers[0] = MT_DOT11_CIPHER_CCMP;
    p->num_multicast_ciphers = 1u;
    p->multicast_ciphers[0] = MT_DOT11_CIPHER_CCMP;
    p->mfp_enabled = true;
    p->num_candidates = 1u;
    memcpy(p->candidates[0].bssid, g_ap, 6u);
    p->candidates[0].band = MT_BAND_5GHZ;
    p->candidates[0].channel_num = 36u;
    p->candidates[0].rssi_dbm = -50;
    const size_t len = build_beacon_body(body, akm, mfp_required);
    assert(mt7921u_parse_ap_caps(body, len, &p->candidates[0].ap) == MT_OK);
}

static mt7921u_sta_mlme_t g_mlme;
static mt7921u_connect_params_t g_params;
static mt7921u_mlme_event_out_t g_evt;

static void test_ap_caps(void)
{
    uint8_t body[512];
    const size_t len = build_beacon_body(body, 2u, false);
    mt7921u_ap_caps_t ap;
    assert(mt7921u_parse_ap_caps(body, len, &ap) == MT_OK);
    assert(ap.valid && ap.beacon_interval_tu == 100u && ap.dtim_period == 3u && ap.num_rates == 8u);
    assert(ap.has_rsn && ap.has_ht_cap && ap.has_vht_cap && ap.has_vht_op && ap.he_cap_len >= 21u && ap.he_op_len >= 6u);
    assert(ap.has_wmm && ap.wmm[0].aifsn == 3u && ap.wmm[2].txop_32us == 94u && ap.wmm[3].ecw_max == 3u);

    const mt7921u_nic_capab_t nic = test_nic();
    mt7921u_chandef_t def;
    mt7921u_select_chandef(&ap, &nic, MT_BAND_5GHZ, 36u, &def);
    assert(def.primary_ch == 36u && def.center_ch == 42u && def.bw == MT_CMD_CBW_80MHZ);

    /* Truncated bodies must be safe; ASan watches the copy. */
    for (size_t n = 0u; n < len; n++) {
        uint8_t cut[512];
        memset(cut, 0xff, sizeof(cut));
        memcpy(cut, body, n);
        (void)mt7921u_parse_ap_caps(cut, n, &ap);
    }
}

static void associate_wpa2(bool mfp_required)
{
    const mt7921u_nic_capab_t nic = test_nic();
    uint8_t f[256];
    fill_params(&g_params, MT_DOT11_AUTH_RSNA_PSK, 2u, mfp_required);
    mt7921u_mlme_init(&g_mlme, g_sta, &nic, NULL);
    assert(g_mlme.state == MT_MLME_IDLE);

    assert(mt7921u_mlme_start_connect(&g_mlme, &g_params, 0u, NULL, 1000u, &g_evt) == MT_OK);
    assert(g_mlme.state == MT_MLME_AUTH_SENT && g_evt.tx_frame_len == MT_IEEE80211_MGMT_HDR_LEN + 6u);
    assert(mt_get_le16(g_evt.tx_frame) == (11u << 4u));

    const uint8_t auth_ok[6] = { 0u, 0u, 2u, 0u, 0u, 0u };
    size_t len = build_peer_frame(f, 11u, auth_ok, sizeof(auth_ok));
    assert(mt7921u_mlme_handle_rx_mgmt(&g_mlme, f, len, false, 1010u, &g_evt) == MT_OK);
    assert(g_mlme.state == MT_MLME_ASSOC_SENT && g_evt.tx_frame_len > 100u);
    uint8_t ie_len = 0u;
    const uint8_t *ies = g_evt.tx_frame + MT_IEEE80211_MGMT_HDR_LEN + 4u;
    const size_t ies_len = g_evt.tx_frame_len - MT_IEEE80211_MGMT_HDR_LEN - 4u;
    assert(mt7921u_find_element(ies, ies_len, 48u, 0u, &ie_len) != NULL);  /* RSN */
    assert(mt7921u_find_element(ies, ies_len, 45u, 0u, &ie_len) != NULL);  /* HT */
    assert(mt7921u_find_element(ies, ies_len, 191u, 0u, &ie_len) != NULL); /* VHT */
    assert(mt7921u_find_element(ies, ies_len, 255u, 35u, &ie_len) != NULL); /* HE */

    const uint8_t assoc_ok[6] = { 0x11u, 0u, 0u, 0u, 0x05u, 0xc0u };
    len = build_peer_frame(f, 1u, assoc_ok, sizeof(assoc_ok));
    assert(mt7921u_mlme_handle_rx_mgmt(&g_mlme, f, len, false, 1020u, &g_evt) == MT_OK);
    assert(g_evt.action == MT_MLME_ACT_ASSOC_SUCCEEDED && g_evt.aid == 5u);
    assert(g_mlme.state == MT_MLME_ASSOCIATED);
}

/* An access point with spectrum management wants to know our transmit power and channels. */
static void test_spectrum_management(void)
{
    const mt7921u_nic_capab_t nic = test_nic();
    static mt7921u_radio_profile_t radio;
    uint8_t f[64];
    const uint8_t auth_ok[6] = { 0u, 0u, 2u, 0u, 0u, 0u };

    assert(mt7921u_build_radio_profile(&nic, (const uint8_t *)"CH", &radio) == MT_OK);
    for (int with = 0; with < 2; with++) {
        fill_params(&g_params, MT_DOT11_AUTH_RSNA_PSK, 2u, false);
        g_params.candidates[0].ap.capability_info |= (with != 0) ? 0x0100u : 0u;
        mt7921u_mlme_init(&g_mlme, g_sta, &nic, &radio);
        assert(mt7921u_mlme_start_connect(&g_mlme, &g_params, 0u, NULL, 0u, &g_evt) == MT_OK);
        const size_t len = build_peer_frame(f, 11u, auth_ok, sizeof(auth_ok));
        assert(mt7921u_mlme_handle_rx_mgmt(&g_mlme, f, len, false, 10u, &g_evt) == MT_OK);

        const uint8_t *body = g_evt.tx_frame + MT_IEEE80211_MGMT_HDR_LEN;
        const uint8_t *ies = body + 4u;
        const size_t ies_len = g_evt.tx_frame_len - MT_IEEE80211_MGMT_HDR_LEN - 4u;
        uint8_t n = 0u;
        const uint8_t *power = mt7921u_find_element(ies, ies_len, 33u, 0u, &n);
        const uint8_t *channels = mt7921u_find_element(ies, ies_len, 36u, 0u, &n);
        assert(((mt_get_le16(body) & 0x0100u) != 0u) == (with != 0));
        assert(mt7921u_find_element(ies, ies_len, 255u, 35u, &n) != NULL); /* what follows is intact */
        if (with == 0) {
            assert(power == NULL && channels == NULL);
            continue;
        }
        assert(power[0] == 0u && power[1] == 23u && channels[0] == 36u && channels[1] == 1u && channels[2] == 40u);
        const uint8_t *rates = mt7921u_find_element(ies, ies_len, 1u, 0u, &n);
        const uint8_t *rsn = mt7921u_find_element(ies, ies_len, 48u, 0u, &n);
        assert(rates < power && power < channels && channels < rsn);
        assert(g_mlme.last_assoc_req_body_len == g_evt.tx_frame_len - MT_IEEE80211_MGMT_HDR_LEN);
    }
}

static void test_wpa2_connect_and_disconnect(void)
{
    uint8_t f[256];
    associate_wpa2(false);

    /* A deauthentication of another BSS is ignored. */
    const uint8_t reason[2] = { 7u, 0u };
    size_t len = build_peer_frame(f, 12u, reason, 2u);
    f[10] ^= 0x04u;
    f[16] ^= 0x04u;
    assert(mt7921u_mlme_handle_rx_mgmt(&g_mlme, f, len, false, 1100u, &g_evt) == MT_OK);
    assert(g_evt.action == MT_MLME_ACT_NONE && g_mlme.state == MT_MLME_ASSOCIATED);

    /* Block ack: the AP asks for a receive session, we ask for a transmit session. */
    g_mlme.pairwise_key_installed = true;
    const uint8_t addba[9] = { 3u, 0u, 9u, 0x02u, 0x10u, 0u, 0u, 0x40u, 0x06u };
    len = build_peer_frame(f, 13u, addba, sizeof(addba));
    assert(mt7921u_mlme_handle_rx_mgmt(&g_mlme, f, len, true, 1200u, &g_evt) == MT_OK);
    assert(g_evt.action == MT_MLME_ACT_BLOCK_ACK && g_evt.tx_frame_len > 0u);
    assert(!g_evt.ba.is_tx && g_evt.ba.start && g_evt.ba.tid == 0u && g_evt.ba.ssn == 100u && g_evt.ba.win_size <= 64u);

    assert(mt7921u_mlme_request_tx_ba(&g_mlme, 0u, 1300u, &g_evt) == MT_OK);
    assert(g_evt.tx_frame_len > 0u);
    const uint8_t token = g_evt.tx_frame[MT_IEEE80211_MGMT_HDR_LEN + 2u];
    const uint8_t resp[9] = { 3u, 1u, token, 0u, 0u, 0x02u, 0x10u, 0u, 0u };
    len = build_peer_frame(f, 13u, resp, sizeof(resp));
    assert(mt7921u_mlme_handle_rx_mgmt(&g_mlme, f, len, true, 1310u, &g_evt) == MT_OK);
    assert(g_evt.action == MT_MLME_ACT_BLOCK_ACK && g_evt.ba.is_tx && g_evt.ba.start);

    /* Deauthentication by our AP */
    len = build_peer_frame(f, 12u, reason, 2u);
    assert(mt7921u_mlme_handle_rx_mgmt(&g_mlme, f, len, true, 1400u, &g_evt) == MT_OK);
    assert(g_evt.action == MT_MLME_ACT_PEER_DISCONNECTED && g_evt.status_or_reason == 7u);
    assert(g_mlme.state == MT_MLME_IDLE);

    /* Local disconnect */
    associate_wpa2(false);
    bool prot = false;
    assert(mt7921u_mlme_disconnect(&g_mlme, 3u, &prot, f, sizeof(f), &len) == MT_OK);
    assert(len == MT_IEEE80211_MGMT_HDR_LEN + 2u && mt_get_le16(f + 24u) == 3u && g_mlme.state == MT_MLME_IDLE);
}

static void test_mfp_rejects_spoofed_deauth(void)
{
    uint8_t f[256];
    associate_wpa2(true);
    assert(g_mlme.profile.use_mfp);
    g_mlme.pairwise_key_installed = true;

    const uint8_t reason[2] = { 7u, 0u };
    const size_t len = build_peer_frame(f, 12u, reason, 2u);
    assert(mt7921u_mlme_handle_rx_mgmt(&g_mlme, f, len, false, 2000u, &g_evt) == MT_OK);
    assert(g_evt.action == MT_MLME_ACT_NONE && g_mlme.state == MT_MLME_ASSOCIATED);

    /* A genuine one arrives encrypted. */
    assert(mt7921u_mlme_handle_rx_mgmt(&g_mlme, f, len, true, 2100u, &g_evt) == MT_OK);
    assert(g_evt.action == MT_MLME_ACT_PEER_DISCONNECTED);
}

static void test_timeouts(void)
{
    const mt7921u_nic_capab_t nic = test_nic();
    fill_params(&g_params, MT_DOT11_AUTH_RSNA_PSK, 2u, false);
    mt7921u_mlme_init(&g_mlme, g_sta, &nic, NULL);
    assert(mt7921u_mlme_start_connect(&g_mlme, &g_params, 0u, NULL, 0u, &g_evt) == MT_OK);
    uint32_t frames = 1u;
    bool failed = false;
    for (uint64_t t = 0u; t < 5000u && !failed; t += 100u) {
        assert(mt7921u_mlme_tick(&g_mlme, t, &g_evt) == MT_OK);
        frames += (g_evt.tx_frame_len > 0u) ? 1u : 0u;
        failed = (g_evt.action == MT_MLME_ACT_ATTEMPT_FAILED);
    }
    assert(failed && frames == MT_MLME_MAX_TRIES && g_mlme.state == MT_MLME_IDLE);
    assert(g_evt.assoc_status == MT_WDI_ASSOC_STATUS_NO_AUTH_RESPONSE);
}

static void test_sae(void)
{
    const mt7921u_nic_capab_t nic = test_nic();
    uint8_t f[256];
    fill_params(&g_params, MT_DOT11_AUTH_WPA3_SAE, 8u, true);
    mt7921u_mlme_init(&g_mlme, g_sta, &nic, NULL);
    assert(mt7921u_mlme_start_connect(&g_mlme, &g_params, 0u, NULL, 0u, &g_evt) == MT_OK);
    assert(g_evt.action == MT_MLME_ACT_SAE_PARAMS_NEEDED && g_evt.tx_frame_len == 0u);
    assert(g_evt.sae_indication == MT_WDI_SAE_IND_COMMIT_PARAMS_NEEDED);

    uint8_t scalar[32];
    uint8_t element[64];
    memset(scalar, 0x11, sizeof(scalar));
    memset(element, 0x22, sizeof(element));
    mt_wdi_sae_params_req_t req;
    memset(&req, 0, sizeof(req));
    memcpy(req.bssid, g_ap, 6u);
    req.request_type = MT_WDI_SAE_REQ_COMMIT_PARAMS;
    req.group = 19u;
    req.scalar = scalar;
    req.scalar_len = 32u;
    req.element = element;
    req.element_len = 64u;
    assert(mt7921u_mlme_sae_params(&g_mlme, &req, 10u, &g_evt) == MT_OK);
    assert(g_evt.tx_frame_len == MT_IEEE80211_MGMT_HDR_LEN + 6u + 2u + 96u);
    assert(mt_get_le16(g_evt.tx_frame + 24u) == 3u && mt_get_le16(g_evt.tx_frame + 26u) == 1u);

    uint8_t body[104];
    memset(body, 0x33, sizeof(body));
    mt_put_le16(body, 3u);
    mt_put_le16(body + 2u, 1u);
    mt_put_le16(body + 4u, 0u);
    size_t len = build_peer_frame(f, 11u, body, sizeof(body));
    assert(mt7921u_mlme_handle_rx_mgmt(&g_mlme, f, len, false, 20u, &g_evt) == MT_OK);
    assert(g_evt.action == MT_MLME_ACT_SAE_PARAMS_NEEDED && g_evt.sae_indication == MT_WDI_SAE_IND_COMMIT_FRAME);
    assert(g_evt.rx_body_len == sizeof(body) && memcmp(g_evt.rx_body, body, sizeof(body)) == 0);

    req.request_type = MT_WDI_SAE_REQ_CONFIRM_PARAMS;
    req.send_confirm = 1u;
    req.confirm = scalar;
    req.confirm_len = 32u;
    assert(mt7921u_mlme_sae_params(&g_mlme, &req, 30u, &g_evt) == MT_OK);
    assert(g_evt.tx_frame_len == MT_IEEE80211_MGMT_HDR_LEN + 6u + 2u + 32u);

    mt_put_le16(body + 2u, 2u);
    len = build_peer_frame(f, 11u, body, 40u);
    assert(mt7921u_mlme_handle_rx_mgmt(&g_mlme, f, len, false, 40u, &g_evt) == MT_OK);
    assert(g_evt.sae_indication == MT_WDI_SAE_IND_CONFIRM_FRAME);
    req.request_type = MT_WDI_SAE_REQ_SUCCESS;
    assert(mt7921u_mlme_sae_params(&g_mlme, &req, 50u, &g_evt) == MT_OK);
    assert(g_mlme.state == MT_MLME_ASSOC_SENT && g_evt.tx_frame_len > 0u);

    /* An answer for another access point is refused. */
    req.bssid[5] ^= 1u;
    assert(mt7921u_mlme_sae_params(&g_mlme, &req, 60u, &g_evt) != MT_OK);
}

static void test_wdi_connect_and_keys(void)
{
    static uint8_t buf[2048];
    uint8_t beacon[512];
    const size_t blen = build_beacon_body(beacon, 2u, false);
    mt_wdi_tlv_writer_t w;
    size_t c = 0u;
    mt_wdi_tlv_writer_init(&w, buf, sizeof(buf));
    assert(mt_wdi_tlv_begin_container(&w, MT_WDI_TLV_CONNECT_PARAMETERS, &c) == MT_OK);
    const uint8_t settings[12] = { 0u, 0u, 1u, 1u };
    assert(mt_wdi_tlv_put(&w, MT_WDI_TLV_CONNECTION_SETTINGS, settings, sizeof(settings)) == MT_OK);
    assert(mt_wdi_tlv_put(&w, MT_WDI_TLV_SSID, (const uint8_t *)"HomeWiFi", 8u) == MT_OK);
    assert(mt_wdi_tlv_put_u32(&w, MT_WDI_TLV_AUTH_ALGO_LIST, MT_DOT11_AUTH_RSNA_PSK) == MT_OK);
    assert(mt_wdi_tlv_put_u32(&w, MT_WDI_TLV_MULTICAST_CIPHER_ALGO_LIST, MT_DOT11_CIPHER_CCMP) == MT_OK);
    assert(mt_wdi_tlv_put_u32(&w, MT_WDI_TLV_UNICAST_CIPHER_ALGO_LIST, MT_DOT11_CIPHER_CCMP) == MT_OK);
    assert(mt_wdi_tlv_end_container(&w, c) == MT_OK);
    assert(mt_wdi_tlv_begin_container(&w, MT_WDI_TLV_CONNECT_BSS_ENTRY, &c) == MT_OK);
    assert(mt_wdi_tlv_put(&w, MT_WDI_TLV_BSSID, g_ap, 6u) == MT_OK);
    assert(mt_wdi_tlv_put(&w, MT_WDI_TLV_BEACON_FRAME, beacon, (uint16_t)blen) == MT_OK);
    uint8_t info[8];
    mt_put_le32(info, (uint32_t)-50);
    mt_put_le32(info + 4u, 90u);
    assert(mt_wdi_tlv_put(&w, MT_WDI_TLV_BSS_ENTRY_SIGNAL_INFO, info, 8u) == MT_OK);
    mt_put_le32(info, 36u);
    mt_put_le32(info + 4u, MT_WDI_BAND_ID_5000);
    assert(mt_wdi_tlv_put(&w, MT_WDI_TLV_BSS_ENTRY_CHANNEL_INFO, info, 8u) == MT_OK);
    assert(mt_wdi_tlv_end_container(&w, c) == MT_OK);

    assert(mt_wdi_decode_connect_request(buf, w.pos, &g_params) == MT_OK);
    assert(g_params.ssid_len == 8u && g_params.mfp_enabled && g_params.num_candidates == 1u);
    assert(g_params.candidates[0].channel_num == 36u && g_params.candidates[0].rssi_dbm == -50);
    assert(g_params.candidates[0].ap.valid && g_params.candidates[0].ap.has_rsn);

    /* Cipher keys: one pairwise CCMP key */
    mt_wdi_tlv_writer_init(&w, buf, sizeof(buf));
    uint8_t type[13] = { 0u };
    mt_put_le32(type, MT_DOT11_CIPHER_CCMP);
    mt_put_le32(type + 9u, (uint32_t)MT_KEY_PAIRWISE);
    uint8_t key[16];
    memset(key, 0xa5, sizeof(key));
    assert(mt_wdi_tlv_begin_container(&w, MT_WDI_TLV_SET_CIPHER_KEY_INFO, &c) == MT_OK);
    assert(mt_wdi_tlv_put(&w, MT_WDI_TLV_PEER_MAC_ADDRESS, g_ap, 6u) == MT_OK);
    assert(mt_wdi_tlv_put_u32(&w, MT_WDI_TLV_CIPHER_KEY_ID, 0u) == MT_OK);
    assert(mt_wdi_tlv_put(&w, MT_WDI_TLV_CIPHER_KEY_TYPE_INFO, type, sizeof(type)) == MT_OK);
    assert(mt_wdi_tlv_put(&w, MT_WDI_TLV_CIPHER_KEY_CCMP_KEY, key, sizeof(key)) == MT_OK);
    assert(mt_wdi_tlv_end_container(&w, c) == MT_OK);
    mt7921u_cipher_key_params_t keys[2];
    size_t count = 0u;
    assert(mt_wdi_decode_cipher_keys(buf, w.pos, true, keys, 2u, &count) == MT_OK);
    assert(count == 1u && keys[0].key_type == MT_KEY_PAIRWISE && keys[0].key_len == 16u && keys[0].has_peer_mac);
    assert(keys[0].cipher_id == MT_MCU_CIPHER_AES_CCMP && memcmp(keys[0].key, key, 16u) == 0);

    /* A key whose length does not fit its cipher is refused. */
    mt_put_le32(buf + 4u + 10u + 8u + 4u, MT_DOT11_CIPHER_GCMP_256);
    assert(mt_wdi_decode_cipher_keys(buf, w.pos, true, keys, 2u, &count) != MT_OK);
}

/* Check the TLV chain of a STA_REC body: lengths add up and the header counts them. */
static const uint8_t *sta_find_tlv(const uint8_t *cmd, size_t cmd_len, uint16_t tag, bool nested)
{
    const uint8_t *body = cmd + 4u + sizeof(mt7921u_mcu_uni_txd_t);
    const size_t txd_bytes = mt_get_le16(cmd) - sizeof(mt7921u_mcu_uni_txd_t);
    assert(txd_bytes + 4u + sizeof(mt7921u_mcu_uni_txd_t) <= cmd_len);
    const uint8_t *found = NULL;
    const uint8_t *wtbl = NULL;
    size_t pos = 8u;
    uint32_t count = 0u;
    while (pos < txd_bytes) {
        const uint16_t len = mt_get_le16(body + pos + 2u);
        assert(len >= 4u && pos + len <= txd_bytes);
        if (mt_get_le16(body + pos) == MT_STA_REC_WTBL) {
            wtbl = body + pos;
        }
        if (mt_get_le16(body + pos) == tag && !nested) {
            found = body + pos;
        }
        pos += len;
        count++;
    }
    assert(pos == txd_bytes && count == mt_get_le16(body + 2u));
    if (nested) {
        assert(wtbl != NULL);
        const size_t end = mt_get_le16(wtbl + 2u);
        count = 0u;
        for (pos = 12u; pos < end; pos += mt_get_le16(wtbl + pos + 2u)) {
            if (mt_get_le16(wtbl + pos) == tag) {
                found = wtbl + pos;
            }
            count++;
        }
        assert(pos == end && count == mt_get_le16(wtbl + 6u));
    }
    return found;
}

static void test_bss_and_station_commands(void)
{
    associate_wpa2(false);
    mt7921u_link_params_t link;
    memset(&link, 0, sizeof(link));
    link.bmc_wlan_idx = MT_MLME_BMC_WCID;
    link.sta_wlan_idx = MT_MLME_PEER_WCID;
    memcpy(link.bssid, g_ap, 6u);
    link.aid = 5u;
    link.rssi_dbm = -50;
    link.nic = &g_mlme.nic;
    link.ap = &g_mlme.ap;
    link.profile = &g_mlme.profile;

    mt7921u_mcu_seq_t seq = { 0 };
    uint8_t cmd[512];
    size_t len = 0u;
    uint8_t s = 0u;
    const uint8_t *body = cmd + 4u + sizeof(mt7921u_mcu_uni_txd_t);

    assert(mt7921u_mcu_build_bss_basic_cmd(&seq, &link, true, cmd, sizeof(cmd), &len, &s) == MT_OK);
    assert(mt_get_le16(body + 4u) == MT_UNI_BSS_INFO_BASIC && mt_get_le16(body + 6u) == 32u);
    assert(body[8] == 1u && body[16] == 0u);           /* active, connected */
    assert(memcmp(body + 18u, g_ap, 6u) == 0);
    assert(mt_get_le16(body + 32u) == 0x78u);          /* OFDM, HT, VHT, HE */
    assert(body[36] == MT_UNI_BSS_INFO_QBSS && body[40] == 1u);

    assert(mt7921u_mcu_build_bss_rlm_cmd(&seq, &link, cmd, sizeof(cmd), &len, &s) == MT_OK);
    assert(body[8] == 36u && body[9] == 42u && body[11] == MT_CMD_CBW_80MHZ && body[13] == 3u && body[16] == 1u);
    g_mlme.profile.chandef.primary_ch = 40u;
    assert(mt7921u_mcu_build_bss_rlm_cmd(&seq, &link, cmd, sizeof(cmd), &len, &s) == MT_OK);
    assert(body[16] == 3u); /* 40 is the upper half of its 40 MHz pair */
    g_mlme.profile.chandef.primary_ch = 36u;
    assert(body[17] == 1u);
    g_mlme.profile.chandef.band = MT_BAND_6GHZ;
    assert(mt7921u_mcu_build_bss_rlm_cmd(&seq, &link, cmd, sizeof(cmd), &len, &s) == MT_OK);
    assert(body[17] == 3u); /* not 2, which the channel switch uses */
    g_mlme.profile.chandef.band = MT_BAND_5GHZ;

    /* The BSS of the interface before there is a connection */
    assert(mt7921u_mcu_build_bss_init_cmd(&seq, MT_MLME_BMC_WCID, true, cmd, sizeof(cmd), &len, &s) == MT_OK);
    assert(mt_get_le16(body + 6u) == 32u && body[8] == 1u && mt_get_le32(body + 12u) == MT_CONNECTION_INFRA_STA);
    assert(body[16] == 1u && mt_get_le16(body + 24u) == MT_MLME_BMC_WCID && mt_get_le16(body + 30u) == MT_MLME_BMC_WCID);
    assert(mt7921u_mcu_build_bss_init_cmd(&seq, MT_MLME_BMC_WCID, false, cmd, sizeof(cmd), &len, &s) == MT_OK && body[8] == 0u);

    assert(mt7921u_mcu_build_bss_he_cmd(&seq, &link, cmd, sizeof(cmd), &len, &s) == MT_OK);
    assert(mt_get_le16(body + 4u) == MT_UNI_BSS_INFO_HE_BASIC && body[10] == 4u);
    assert(body[20] == MT_UNI_BSS_INFO_BSS_COLOR && body[24] == 1u && body[25] == 0x2bu);

    assert(mt7921u_mcu_build_sta_rec_cmd(&seq, &link, true, true, MT_STA_STATE_ASSOC, cmd, sizeof(cmd), &len, &s) == MT_OK);
    const uint8_t *t = sta_find_tlv(cmd, len, MT_STA_REC_BASIC, false);
    assert(t != NULL && mt_get_le32(t + 4u) == MT_CONNECTION_INFRA_AP && mt_get_le16(t + 18u) == 3u);
    t = sta_find_tlv(cmd, len, MT_STA_REC_RA, false);
    assert(t != NULL && mt_get_le16(t + 4u) == 0x3fc0u && t[6] == 0xffu && t[7] == 0xffu);
    t = sta_find_tlv(cmd, len, MT_STA_REC_PHY, false);
    assert(t != NULL && mt_get_le16(t + 4u) == 0x15u && t[6] == 0x78u);
    t = sta_find_tlv(cmd, len, MT_STA_REC_STATE, false);
    assert(t != NULL && t[8] == MT_STA_STATE_ASSOC && t[9] == (MT_CMD_CBW_80MHZ | 0x10u));
    assert(sta_find_tlv(cmd, len, MT_STA_REC_HE, false) != NULL && sta_find_tlv(cmd, len, MT_STA_REC_HE_V2, false) != NULL);
    t = sta_find_tlv(cmd, len, MT_WTBL_GENERIC, true);
    assert(t != NULL && memcmp(t + 4u, g_ap, 6u) == 0 && t[13] == 1u);
    t = sta_find_tlv(cmd, len, MT_WTBL_HDR_TRANS, true);
    assert(t != NULL && t[4] == 1u && t[5] == 0u);

    assert(mt7921u_mcu_build_bmc_sta_rec_cmd(&seq, &link, true, cmd, sizeof(cmd), &len, &s) == MT_OK);
    assert(body[5] == 0x0eu && sta_find_tlv(cmd, len, MT_WTBL_GENERIC, true) != NULL);
    assert(sta_find_tlv(cmd, len, MT_STA_REC_BASIC, false) == NULL && mt_get_le16(body + 2u) == 1u);
    assert(mt7921u_mcu_build_sta_rec_cmd(&seq, &link, false, false, 0u, cmd, sizeof(cmd), &len, &s) == MT_OK);
    t = sta_find_tlv(cmd, len, MT_STA_REC_BASIC, false);
    assert(t != NULL && t[8] == MT_CONN_STATE_DISCONNECT);

    /* Key records: 44 bytes with one key, 80 with two, 8 to remove */
    mt7921u_cipher_key_params_t key;
    memset(&key, 0, sizeof(key));
    key.is_install = true;
    key.key_type = MT_KEY_GROUP;
    key.cipher_id = MT_MCU_CIPHER_AES_CCMP;
    key.key_id = 1u;
    key.key_len = 16u;
    assert(mt7921u_mcu_build_key_cmd(&seq, 0u, 0u, &key, NULL, cmd, sizeof(cmd), &len, &s) == MT_OK);
    t = sta_find_tlv(cmd, len, MT_STA_REC_KEY_V2, false);
    assert(t != NULL && mt_get_le16(t + 2u) == 44u && t[4] == 0u && t[5] == 1u && t[10] == 1u);
    mt7921u_cipher_key_params_t igtk = key;
    igtk.key_type = MT_KEY_IGTK;
    igtk.cipher_id = MT_MCU_CIPHER_BIP_CMAC_128;
    igtk.key_id = 4u;
    assert(mt7921u_mcu_build_key_cmd(&seq, 0u, 0u, &igtk, NULL, cmd, sizeof(cmd), &len, &s) != MT_OK);
    assert(mt7921u_mcu_build_key_cmd(&seq, 0u, 0u, &igtk, &key, cmd, sizeof(cmd), &len, &s) == MT_OK);
    t = sta_find_tlv(cmd, len, MT_STA_REC_KEY_V2, false);
    assert(t != NULL && mt_get_le16(t + 2u) == 80u && t[5] == 2u && t[8] == MT_MCU_CIPHER_AES_CCMP);
    key.is_install = false;
    assert(mt7921u_mcu_build_key_cmd(&seq, 0u, 0u, &key, NULL, cmd, sizeof(cmd), &len, &s) == MT_OK);
    t = sta_find_tlv(cmd, len, MT_STA_REC_KEY_V2, false);
    assert(t != NULL && mt_get_le16(t + 2u) == 8u && t[4] == 1u);

    /* Block ack on TID 5: ba_en is a bitmap in the station record */
    mt7921u_ba_params_t ba;
    memset(&ba, 0, sizeof(ba));
    ba.wlan_idx = 1u;
    ba.tid = 5u;
    ba.is_tx = true;
    ba.enable = true;
    ba.ssn = 123u;
    ba.win_size = 64u;
    assert(mt7921u_mcu_build_sta_ba_cmd(&seq, &ba, cmd, sizeof(cmd), &len, &s) == MT_OK);
    t = sta_find_tlv(cmd, len, MT_STA_REC_BA, false);
    assert(t != NULL && t[4] == 5u && t[5] == MT_BA_TYPE_ORIGINATOR && t[7] == 0x20u && mt_get_le16(t + 8u) == 123u);
    assert(mt7921u_mcu_build_wtbl_ba_cmd(&seq, &ba, cmd, sizeof(cmd), &len, &s) == MT_OK);
    t = sta_find_tlv(cmd, len, MT_WTBL_BA, true);
    assert(t != NULL && mt_get_le16(t + 2u) == 28u && t[4] == 5u && t[10] == 1u && mt_get_le16(t + 12u) == 64u);

    assert(mt7921u_mcu_build_edca_cmd(&seq, 0u, 0u, true, g_mlme.ap.wmm, cmd, sizeof(cmd), &len, &s) == MT_OK);

    /* Commands with the other header */
    const mt7921u_mcu_txd_t *txd = (const mt7921u_mcu_txd_t *)(cmd + 4u);
    const uint8_t *ce = cmd + 4u + sizeof(*txd);
    assert(mt7921u_mcu_build_chip_config_cmd(&seq, "KeepFullPwr 1", cmd, sizeof(cmd), &len, &s) == MT_OK);
    assert(txd->cid == 0xcau && txd->set_query == MT_MCU_Q_SET && mt_get_le16(txd->len_le) == 32u + 328u);
    assert(mt_get_le32(ce) == 0u && strcmp((const char *)ce + 8u, "KeepFullPwr 1") == 0);
    assert(mt7921u_mcu_build_bss_abort_cmd(&seq, 0u, cmd, sizeof(cmd), &len, &s) == MT_OK && txd->cid == 0x17u);
    assert(mt7921u_mcu_build_reg_read_cmd(&seq, 0x820c8000u, cmd, sizeof(cmd), &len, &s) == MT_OK);
    assert(txd->cid == 0xc0u && txd->set_query == MT_MCU_Q_QUERY && mt_get_le32(ce) == 0x820c8000u);
}

static void test_command_responses(void)
{
    mt7921u_mcu_resp_view_t view;
    memset(&view, 0, sizeof(view));
    view.seq = 3u;
    view.option = MT_MCU_OPTION_UNI_EVENT;
    assert(!mt7921u_mcu_is_unsolicited(&view)); /* every unified response carries this flag */
    view.option |= MT_MCU_OPTION_UNSOLICITED;
    assert(mt7921u_mcu_is_unsolicited(&view));
    view.option = 0u;
    view.eid = MT_MCU_EVENT_SCAN_DONE;
    assert(mt7921u_mcu_is_unsolicited(&view));

    uint8_t rsp[8] = { (uint8_t)MT_MCU_UNI_CMD_STA_REC_UPDATE, 0u, 0u, 0u, 0u, 0u, 0u, 0u };
    const uint32_t cmd = MT_MCU_UNI_CMD(MT_MCU_UNI_CMD_STA_REC_UPDATE);
    assert(mt7921u_mcu_check_response(cmd, rsp, sizeof(rsp)) == MT_OK);
    rsp[4] = 1u;
    assert(mt7921u_mcu_check_response(cmd, rsp, sizeof(rsp)) == MT_ERR_FW_REJECTED);
    rsp[0] = (uint8_t)MT_MCU_UNI_CMD_BSS_INFO_UPDATE;
    assert(mt7921u_mcu_check_response(cmd, rsp, sizeof(rsp)) == MT_ERR_SEQ_MISMATCH);
}

int main(void)
{
    test_ap_caps();
    test_spectrum_management();
    test_wpa2_connect_and_disconnect();
    test_mfp_rejects_spoofed_deauth();
    test_timeouts();
    test_sae();
    test_wdi_connect_and_keys();
    test_bss_and_station_commands();
    test_command_responses();

    printf("All MT7921U Phase 4 MLME, station record, key and block-ack tests PASSED.\n");
    return 0;
}
