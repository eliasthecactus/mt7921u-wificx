/*
 * SPDX-License-Identifier: BSD-3-Clause
 * Portable WDI Message Header & TLV codec implementation.
 */

#include "mt7921u/wdi_tlv.h"
#include "mt7921u/mcu.h"
#include "mt7921u/mlme.h"
#include "mt7921u/scan.h"

#include <string.h>

mt_status_t mt_wdi_parse_msg_hdr(const uint8_t *buf, size_t len, mt_wdi_msg_hdr_t *out_hdr)
{
    if (buf == NULL || out_hdr == NULL) {
        return MT_ERR_INVALID_ARG;
    }
    if (len < MT_WDI_MSG_HDR_SIZE) {
        return MT_ERR_BAD_FORMAT;
    }

    const mt_wdi_msg_hdr_raw_t *raw = (const mt_wdi_msg_hdr_raw_t *)buf;
    out_hdr->port_id = mt_get_le16(raw->port_id_le);
    out_hdr->reserved = mt_get_le16(raw->reserved_le);
    out_hdr->status = mt_get_le32(raw->status_le);
    out_hdr->transaction_id = mt_get_le32(raw->transaction_id_le);
    out_hdr->ihv_specific_id = mt_get_le32(raw->ihv_specific_id_le);
    return MT_OK;
}

mt_status_t mt_wdi_write_msg_hdr(uint8_t *buf, size_t cap, const mt_wdi_msg_hdr_t *hdr)
{
    if (buf == NULL || hdr == NULL) {
        return MT_ERR_INVALID_ARG;
    }
    if (cap < MT_WDI_MSG_HDR_SIZE) {
        return MT_ERR_BUFFER_TOO_SMALL;
    }

    mt_wdi_msg_hdr_raw_t *raw = (mt_wdi_msg_hdr_raw_t *)buf;
    mt_put_le16(raw->port_id_le, hdr->port_id);
    mt_put_le16(raw->reserved_le, hdr->reserved);
    mt_put_le32(raw->status_le, hdr->status);
    mt_put_le32(raw->transaction_id_le, hdr->transaction_id);
    mt_put_le32(raw->ihv_specific_id_le, hdr->ihv_specific_id);
    return MT_OK;
}

void mt_wdi_tlv_iter_init(mt_wdi_tlv_iter_t *iter, const uint8_t *tlv_buf, size_t tlv_len)
{
    if (iter == NULL) {
        return;
    }
    iter->buf = tlv_buf;
    iter->len = tlv_len;
    iter->pos = 0u;
}

mt_status_t mt_wdi_tlv_iter_next(mt_wdi_tlv_iter_t *iter, mt_wdi_tlv_view_t *out_tlv, bool *out_has_more)
{
    if (iter == NULL || out_tlv == NULL || out_has_more == NULL) {
        return MT_ERR_INVALID_ARG;
    }

    *out_has_more = false;
    if (iter->pos == iter->len) {
        return MT_OK;
    }
    if (iter->buf == NULL || iter->len - iter->pos < MT_WDI_TLV_HDR_SIZE) {
        return MT_ERR_BAD_FORMAT;
    }

    const mt_wdi_tlv_hdr_raw_t *hdr = (const mt_wdi_tlv_hdr_raw_t *)(iter->buf + iter->pos);
    uint16_t type = mt_get_le16(hdr->type_le);
    uint16_t length = mt_get_le16(hdr->length_le);
    size_t value_start = iter->pos + MT_WDI_TLV_HDR_SIZE;

    if ((size_t)length > iter->len - value_start) {
        return MT_ERR_BAD_FORMAT;
    }

    out_tlv->type = type;
    out_tlv->length = length;
    out_tlv->value = iter->buf + value_start;
    iter->pos = value_start + (size_t)length;
    *out_has_more = true;
    return MT_OK;
}

mt_status_t mt_wdi_tlv_find(const uint8_t *tlv_buf, size_t tlv_len, uint16_t target_type, mt_wdi_tlv_view_t *out_tlv)
{
    if (out_tlv == NULL) {
        return MT_ERR_INVALID_ARG;
    }
    mt_wdi_tlv_iter_t it;
    mt_wdi_tlv_iter_init(&it, tlv_buf, tlv_len);

    for (;;) {
        mt_wdi_tlv_view_t view;
        bool has_more = false;
        mt_status_t st = mt_wdi_tlv_iter_next(&it, &view, &has_more);
        if (st != MT_OK) {
            return st;
        }
        if (!has_more) {
            return MT_ERR_BAD_FORMAT;
        }
        if (view.type == target_type) {
            *out_tlv = view;
            return MT_OK;
        }
    }
}

void mt_wdi_tlv_writer_init(mt_wdi_tlv_writer_t *w, uint8_t *buf, size_t cap)
{
    if (w == NULL) {
        return;
    }
    w->buf = buf;
    w->cap = cap;
    w->pos = 0u;
}

mt_status_t mt_wdi_tlv_put(mt_wdi_tlv_writer_t *w, uint16_t type, const uint8_t *data, uint16_t len)
{
    if (w == NULL || w->buf == NULL) {
        return MT_ERR_INVALID_ARG;
    }
    if (len > 0u && data == NULL) {
        return MT_ERR_INVALID_ARG;
    }

    size_t needed = MT_WDI_TLV_HDR_SIZE + (size_t)len;
    if (needed > w->cap - w->pos) {
        return MT_ERR_BUFFER_TOO_SMALL;
    }

    mt_wdi_tlv_hdr_raw_t *hdr = (mt_wdi_tlv_hdr_raw_t *)(w->buf + w->pos);
    mt_put_le16(hdr->type_le, type);
    mt_put_le16(hdr->length_le, len);
    w->pos += MT_WDI_TLV_HDR_SIZE;

    if (len > 0u) {
        memcpy(w->buf + w->pos, data, len);
        w->pos += len;
    }
    return MT_OK;
}

mt_status_t mt_wdi_tlv_put_u8(mt_wdi_tlv_writer_t *w, uint16_t type, uint8_t val)
{
    return mt_wdi_tlv_put(w, type, &val, 1u);
}

mt_status_t mt_wdi_tlv_put_u16(mt_wdi_tlv_writer_t *w, uint16_t type, uint16_t val)
{
    uint8_t raw[2];
    mt_put_le16(raw, val);
    return mt_wdi_tlv_put(w, type, raw, 2u);
}

mt_status_t mt_wdi_tlv_put_u32(mt_wdi_tlv_writer_t *w, uint16_t type, uint32_t val)
{
    uint8_t raw[4];
    mt_put_le32(raw, val);
    return mt_wdi_tlv_put(w, type, raw, 4u);
}

mt_status_t mt_wdi_tlv_begin_container(mt_wdi_tlv_writer_t *w, uint16_t type, size_t *out_hdr_offset)
{
    if (w == NULL || w->buf == NULL || out_hdr_offset == NULL) {
        return MT_ERR_INVALID_ARG;
    }
    if (MT_WDI_TLV_HDR_SIZE > w->cap - w->pos) {
        return MT_ERR_BUFFER_TOO_SMALL;
    }

    *out_hdr_offset = w->pos;
    mt_wdi_tlv_hdr_raw_t *hdr = (mt_wdi_tlv_hdr_raw_t *)(w->buf + w->pos);
    mt_put_le16(hdr->type_le, type);
    mt_put_le16(hdr->length_le, 0u);
    w->pos += MT_WDI_TLV_HDR_SIZE;
    return MT_OK;
}

mt_status_t mt_wdi_tlv_end_container(mt_wdi_tlv_writer_t *w, size_t hdr_offset)
{
    if (w == NULL || w->buf == NULL) {
        return MT_ERR_INVALID_ARG;
    }
    if (hdr_offset + MT_WDI_TLV_HDR_SIZE > w->pos) {
        return MT_ERR_INVALID_ARG;
    }

    size_t content_len = w->pos - (hdr_offset + MT_WDI_TLV_HDR_SIZE);
    if (content_len > 0xffffu) {
        return MT_ERR_BAD_FORMAT;
    }

    mt_wdi_tlv_hdr_raw_t *hdr = (mt_wdi_tlv_hdr_raw_t *)(w->buf + hdr_offset);
    mt_put_le16(hdr->length_le, (uint16_t)content_len);
    return MT_OK;
}

mt_status_t mt_wdi_decode_set_radio_state(const uint8_t *tlvs, size_t len, mt_wdi_radio_state_req_t *out)
{
    if (out == NULL) {
        return MT_ERR_INVALID_ARG;
    }
    memset(out, 0, sizeof(*out));

    mt_wdi_tlv_view_t view;
    mt_status_t st = mt_wdi_tlv_find(tlvs, len, WDI_TLV_SOFTWARE_RADIO_STATE, &view);
    if (st != MT_OK) {
        st = mt_wdi_tlv_find(tlvs, len, WDI_TLV_RADIO_STATE, &view);
        if (st != MT_OK) {
            return st;
        }
    }

    if (view.length == 1u) {
        out->software_radio_on = (view.value[0] != 0u);
        return MT_OK;
    }
    if (view.length >= 2u) {
        /* WDI_TLV_RADIO_STATE carries { SoftwareRadioState, HardwareRadioState } */
        out->software_radio_on = (view.value[0] != 0u);
        return MT_OK;
    }
    return MT_ERR_BAD_FORMAT;
}

mt_status_t mt_wdi_decode_set_power_state(const uint8_t *tlvs, size_t len, mt_wdi_power_state_req_t *out)
{
    if (out == NULL) {
        return MT_ERR_INVALID_ARG;
    }
    memset(out, 0, sizeof(*out));

    mt_wdi_tlv_view_t ps_view;
    mt_status_t st = mt_wdi_tlv_find(tlvs, len, WDI_TLV_POWER_STATE, &ps_view);
    if (st != MT_OK) {
        return st;
    }
    if (ps_view.length < 4u) {
        return MT_ERR_BAD_FORMAT;
    }
    out->power_state = mt_get_le32(ps_view.value);

    mt_wdi_tlv_view_t reason_view;
    if (mt_wdi_tlv_find(tlvs, len, WDI_TLV_SET_POWER_DX_REASON, &reason_view) == MT_OK &&
        reason_view.length >= 4u) {
        out->has_dx_reason = true;
        out->dx_reason = mt_get_le32(reason_view.value);
    }

    return MT_OK;
}

mt_status_t mt_wdi_decode_privacy_exemption_list(
    const uint8_t *tlvs,
    size_t len,
    mt_wdi_privacy_exemption_list_t *out
)
{
    if (out == NULL) {
        return MT_ERR_INVALID_ARG;
    }
    memset(out, 0, sizeof(*out));

    mt_wdi_tlv_iter_t it;
    mt_wdi_tlv_iter_init(&it, tlvs, len);

    for (;;) {
        mt_wdi_tlv_view_t view;
        bool has_more = false;
        mt_status_t st = mt_wdi_tlv_iter_next(&it, &view, &has_more);
        if (st != MT_OK) {
            return st;
        }
        if (!has_more) {
            break;
        }

        if (view.type == WDI_TLV_PRIVACY_EXEMPTION) {
            /* Each WDI_PRIVACY_EXEMPTION entry is 6 bytes: 3 x UINT16 */
            if (view.length < 6u || (view.length % 6u) != 0u) {
                return MT_ERR_BAD_FORMAT;
            }
            size_t n = view.length / 6u;
            for (size_t i = 0; i < n && out->count < MT_WDI_MAX_PRIVACY_EXEMPTIONS; i++) {
                const uint8_t *e = view.value + (i * 6u);
                mt_wdi_privacy_exemption_t *dst = &out->entries[out->count++];
                dst->ether_type = mt_get_le16(e + 0u);
                dst->exempt_action_type = mt_get_le16(e + 2u);
                dst->exempt_packet_type = mt_get_le16(e + 4u);
            }
        }
    }

    return MT_OK;
}

mt_status_t mt_wdi_decode_multicast_list(const uint8_t *tlvs, size_t len, mt_wdi_multicast_list_t *out)
{
    if (out == NULL) {
        return MT_ERR_INVALID_ARG;
    }
    memset(out, 0, sizeof(*out));

    mt_wdi_tlv_view_t view;
    mt_status_t st = mt_wdi_tlv_find(tlvs, len, WDI_TLV_MULTICAST_LIST, &view);
    if (st != MT_OK) {
        /* Empty list (no multicast TLV) clears the filter */
        return (len == 0u) ? MT_OK : st;
    }
    if ((view.length % 6u) != 0u) {
        return MT_ERR_BAD_FORMAT;
    }

    size_t n = view.length / 6u;
    for (size_t i = 0; i < n && out->count < MT_WDI_MAX_MULTICAST_ADDRS; i++) {
        memcpy(out->addrs[out->count++], view.value + (i * 6u), 6u);
    }
    return MT_OK;
}

mt_status_t mt_wdi_decode_packet_filter(const uint8_t *tlvs, size_t len, mt_wdi_packet_filter_req_t *out)
{
    if (out == NULL) {
        return MT_ERR_INVALID_ARG;
    }
    memset(out, 0, sizeof(*out));

    mt_wdi_tlv_view_t view;
    mt_status_t st = mt_wdi_tlv_find(tlvs, len, WDI_TLV_PACKET_FILTER, &view);
    if (st != MT_OK) {
        return st;
    }
    if (view.length < 4u) {
        return MT_ERR_BAD_FORMAT;
    }

    out->filter_mask = mt_get_le32(view.value);
    return MT_OK;
}

mt_status_t mt_wdi_build_simple_response(
    const mt_wdi_msg_hdr_t *req_hdr,
    uint32_t wdi_status,
    uint8_t *out_buf,
    size_t out_cap,
    size_t *out_len
)
{
    if (req_hdr == NULL || out_buf == NULL || out_len == NULL) {
        return MT_ERR_INVALID_ARG;
    }

    mt_wdi_msg_hdr_t rsp = *req_hdr;
    rsp.status = wdi_status;

    mt_status_t st = mt_wdi_write_msg_hdr(out_buf, out_cap, &rsp);
    if (st != MT_OK) {
        return st;
    }

    *out_len = MT_WDI_MSG_HDR_SIZE;
    return MT_OK;
}

mt_status_t mt_wdi_build_radio_state_indication(
    uint16_t port_id,
    bool hw_radio_on,
    bool sw_radio_on,
    uint8_t *out_buf,
    size_t out_cap,
    size_t *out_len
)
{
    if (out_buf == NULL || out_len == NULL) {
        return MT_ERR_INVALID_ARG;
    }
    if (out_cap < MT_WDI_MSG_HDR_SIZE) {
        return MT_ERR_BUFFER_TOO_SMALL;
    }

    mt_wdi_msg_hdr_t hdr;
    memset(&hdr, 0, sizeof(hdr));
    hdr.port_id = port_id;
    hdr.transaction_id = 0u; /* Unsolicited indication */

    mt_status_t st = mt_wdi_write_msg_hdr(out_buf, out_cap, &hdr);
    if (st != MT_OK) {
        return st;
    }

    mt_wdi_tlv_writer_t w;
    mt_wdi_tlv_writer_init(&w, out_buf + MT_WDI_MSG_HDR_SIZE, out_cap - MT_WDI_MSG_HDR_SIZE);

    uint8_t radio_val[2];
    radio_val[0] = sw_radio_on ? 1u : 0u;
    radio_val[1] = hw_radio_on ? 1u : 0u;
    st = mt_wdi_tlv_put(&w, WDI_TLV_RADIO_STATE, radio_val, 2u);
    if (st != MT_OK) {
        return st;
    }

    *out_len = MT_WDI_MSG_HDR_SIZE + w.pos;
    return MT_OK;
}

static uint32_t band_to_wdi_band_id(mt_band_id_t band)
{
    switch (band) {
    case MT_BAND_2GHZ:
        return MT_WDI_BAND_ID_2400;
    case MT_BAND_5GHZ:
        return MT_WDI_BAND_ID_5000;
    case MT_BAND_6GHZ:
        return MT_WDI_BAND_ID_6000;
    default:
        return MT_WDI_BAND_ID_2400;
    }
}

static mt_band_id_t wdi_band_id_to_band(uint32_t band_id)
{
    if (band_id == MT_WDI_BAND_ID_6000) {
        return MT_BAND_6GHZ;
    }
    if (band_id == MT_WDI_BAND_ID_5000) {
        return MT_BAND_5GHZ;
    }
    return MT_BAND_2GHZ;
}

mt_status_t mt_wdi_decode_scan_request(
    const uint8_t *tlvs,
    size_t len,
    mt7921u_scan_req_params_t *out_req
)
{
    if (out_req == NULL) {
        return MT_ERR_INVALID_ARG;
    }
    memset(out_req, 0, sizeof(*out_req));
    out_req->active_scan = true;
    out_req->active_dwell_ms = 40u;
    out_req->passive_dwell_ms = 110u;

    mt_wdi_tlv_iter_t it;
    mt_wdi_tlv_iter_init(&it, tlvs, len);

    for (;;) {
        mt_wdi_tlv_view_t view;
        bool has_more = false;
        mt_status_t st = mt_wdi_tlv_iter_next(&it, &view, &has_more);
        if (st != MT_OK) {
            return st;
        }
        if (!has_more) {
            break;
        }

        switch (view.type) {
        case WDI_TLV_SCAN_MODE:
            if (view.length >= 4u) {
                /* 0 = passive only, 1/2/3 = active allowed */
                uint32_t mode = mt_get_le32(view.value);
                out_req->active_scan = (mode != 0u);
            }
            break;

        case WDI_TLV_SCAN_DWELL_TIME:
            if (view.length >= 8u) {
                uint32_t passive_ms = mt_get_le32(view.value + 0u);
                uint32_t active_ms = mt_get_le32(view.value + 4u);
                if (passive_ms > 0u && passive_ms <= 0xffffu) {
                    out_req->passive_dwell_ms = (uint16_t)passive_ms;
                }
                if (active_ms > 0u && active_ms <= 0xffffu) {
                    out_req->active_dwell_ms = (uint16_t)active_ms;
                }
            }
            break;

        case WDI_TLV_SSID:
            if (view.length > 0u && view.length <= MT_IEEE80211_MAX_SSID_LEN &&
                out_req->num_ssids < MT_SCAN_MAX_SSIDS) {
                mt_scan_ssid_t *dst = &out_req->ssids[out_req->num_ssids++];
                dst->len = (uint8_t)view.length;
                memcpy(dst->ssid, view.value, view.length);
            }
            break;

        case WDI_TLV_BAND_CHANNEL_LIST:
            /* Layout: UINT32 BandID + N x UINT32 ChannelNumbers */
            if (view.length >= 8u && ((view.length - 4u) % 4u) == 0u) {
                mt_band_id_t band = wdi_band_id_to_band(mt_get_le32(view.value));
                size_t n_ch = (view.length - 4u) / 4u;
                for (size_t i = 0u; i < n_ch && out_req->num_channels < MT_SCAN_MAX_CHANNELS; i++) {
                    uint32_t ch = mt_get_le32(view.value + 4u + (i * 4u));
                    if (ch > 0u && ch <= 255u) {
                        out_req->channels[out_req->num_channels].band = band;
                        out_req->channels[out_req->num_channels].channel_num = (uint8_t)ch;
                        out_req->num_channels++;
                    }
                }
            }
            break;

        default:
            break;
        }
    }

    return MT_OK;
}

mt_status_t mt_wdi_build_bss_entry_list_indication(
    uint16_t port_id,
    const mt7921u_bss_cache_t *cache,
    uint8_t *out_buf,
    size_t out_cap,
    size_t *out_len,
    uint32_t *out_entries_written
)
{
    if (cache == NULL || out_buf == NULL || out_len == NULL) {
        return MT_ERR_INVALID_ARG;
    }
    if (out_cap < MT_WDI_MSG_HDR_SIZE) {
        return MT_ERR_BUFFER_TOO_SMALL;
    }

    mt_wdi_msg_hdr_t hdr;
    memset(&hdr, 0, sizeof(hdr));
    hdr.port_id = port_id;
    hdr.transaction_id = 0u; /* Unsolicited indication */

    mt_status_t st = mt_wdi_write_msg_hdr(out_buf, out_cap, &hdr);
    if (st != MT_OK) {
        return st;
    }

    mt_wdi_tlv_writer_t w;
    mt_wdi_tlv_writer_init(&w, out_buf + MT_WDI_MSG_HDR_SIZE, out_cap - MT_WDI_MSG_HDR_SIZE);

    uint32_t written = 0u;
    for (uint32_t i = 0u; i < cache->count; i++) {
        const mt7921u_parsed_bss_t *bss = &cache->entries[i];
        size_t save_pos = w.pos;
        size_t entry_hdr_offs = 0u;

        st = mt_wdi_tlv_begin_container(&w, WDI_TLV_BSS_ENTRY, &entry_hdr_offs);
        if (st != MT_OK) {
            w.pos = save_pos;
            break;
        }

        /* 1. BSSID (6 bytes) */
        st = mt_wdi_tlv_put(&w, WDI_TLV_BSSID, bss->bssid, 6u);

        /* 2. Signal info: INT32 RSSI + UINT32 LinkQuality */
        if (st == MT_OK) {
            uint8_t sig[8];
            mt_put_le32(sig + 0u, (uint32_t)(int32_t)bss->rssi_dbm);
            mt_put_le32(sig + 4u, (uint32_t)bss->link_quality);
            st = mt_wdi_tlv_put(&w, WDI_TLV_BSS_ENTRY_SIGNAL_INFO, sig, sizeof(sig));
        }

        /* 3. Channel info: UINT32 BandID + UINT32 ChannelNumber */
        if (st == MT_OK) {
            uint8_t ch_info[8];
            mt_put_le32(ch_info + 0u, band_to_wdi_band_id(bss->band));
            mt_put_le32(ch_info + 4u, (uint32_t)bss->channel_num);
            st = mt_wdi_tlv_put(&w, WDI_TLV_BSS_ENTRY_CHANNEL_INFO, ch_info, sizeof(ch_info));
        }

        /* 4. Raw Beacon or Probe Response frame body */
        if (st == MT_OK && bss->raw_body_len > 0u) {
            uint16_t frame_tlv = bss->is_probe_response
                ? (uint16_t)WDI_TLV_PROBE_RESPONSE_FRAME
                : (uint16_t)WDI_TLV_BEACON_FRAME;
            st = mt_wdi_tlv_put(&w, frame_tlv, bss->raw_body, bss->raw_body_len);
        }

        if (st == MT_OK) {
            st = mt_wdi_tlv_end_container(&w, entry_hdr_offs);
        }

        if (st != MT_OK) {
            /* Roll back partial entry cleanly if output buffer filled up */
            w.pos = save_pos;
            break;
        }
        written++;
    }

    *out_len = MT_WDI_MSG_HDR_SIZE + w.pos;
    if (out_entries_written != NULL) {
        *out_entries_written = written;
    }
    return MT_OK;
}

mt_status_t mt_wdi_build_scan_complete_indication(
    uint16_t port_id,
    uint32_t wdi_status,
    uint8_t *out_buf,
    size_t out_cap,
    size_t *out_len
)
{
    if (out_buf == NULL || out_len == NULL) {
        return MT_ERR_INVALID_ARG;
    }

    mt_wdi_msg_hdr_t hdr;
    memset(&hdr, 0, sizeof(hdr));
    hdr.port_id = port_id;
    hdr.status = wdi_status;
    hdr.transaction_id = 0u;

    mt_status_t st = mt_wdi_write_msg_hdr(out_buf, out_cap, &hdr);
    if (st != MT_OK) {
        return st;
    }

    *out_len = MT_WDI_MSG_HDR_SIZE;
    return MT_OK;
}

static void parse_connect_inner_tlvs(const uint8_t *tlvs, size_t len, mt7921u_connect_params_t *out)
{
    mt_wdi_tlv_iter_t it;
    mt_wdi_tlv_iter_init(&it, tlvs, len);

    for (;;) {
        mt_wdi_tlv_view_t v;
        bool has_more = false;
        if (mt_wdi_tlv_iter_next(&it, &v, &has_more) != MT_OK || !has_more) {
            break;
        }

        switch (v.type) {
        case WDI_TLV_CONNECT_PARAMETERS:
        case WDI_TLV_CONNECT_BSS_ENTRY:
            parse_connect_inner_tlvs(v.value, v.length, out);
            break;

        case WDI_TLV_BSSID:
            if (v.length >= 6u) {
                memcpy(out->bssid, v.value, 6u);
                out->has_bssid = true;
            }
            break;

        case WDI_TLV_SSID:
            if (v.length <= MT_IEEE80211_MAX_SSID_LEN) {
                out->ssid_len = (uint8_t)v.length;
                if (v.length > 0u) {
                    memcpy(out->ssid, v.value, v.length);
                }
            }
            break;

        case WDI_TLV_BSS_ENTRY_CHANNEL_INFO:
            if (v.length >= 8u) {
                out->band = wdi_band_id_to_band(mt_get_le32(v.value + 0u));
                out->channel_num = (uint8_t)mt_get_le32(v.value + 4u);
            }
            break;

        case WDI_TLV_AUTH_ALGO_LIST:
            if (v.length >= 4u) {
                out->wdi_auth_algo = mt_get_le32(v.value);
            }
            break;

        case WDI_TLV_UNICAST_ALGORITHM_LIST:
            if (v.length >= 4u) {
                out->wdi_unicast_cipher = mt_get_le32(v.value);
            }
            break;

        case WDI_TLV_MULTICAST_DATA_ALGORITHM_LIST:
            if (v.length >= 4u) {
                out->wdi_multicast_cipher = mt_get_le32(v.value);
            }
            break;

        case WDI_TLV_ASSOC_REQ_IE:
            if (v.length > 0u) {
                size_t copy_len = (v.length <= MT_MLME_MAX_EXTRA_IES) ? v.length : MT_MLME_MAX_EXTRA_IES;
                memcpy(out->extra_ies, v.value, copy_len);
                out->extra_ies_len = (uint16_t)copy_len;
            }
            break;

        default:
            break;
        }
    }
}

mt_status_t mt_wdi_decode_connect_request(
    const uint8_t *tlvs,
    size_t len,
    mt7921u_connect_params_t *out_params
)
{
    if (out_params == NULL) {
        return MT_ERR_INVALID_ARG;
    }
    memset(out_params, 0, sizeof(*out_params));
    out_params->auth_alg = MT_WLAN_AUTH_OPEN;
    out_params->qos_enabled = true;
    out_params->beacon_interval_tu = 100u;

    parse_connect_inner_tlvs(tlvs, len, out_params);
    if (!out_params->has_bssid && out_params->ssid_len == 0u) {
        return MT_ERR_BAD_FORMAT;
    }
    return MT_OK;
}

mt_status_t mt_wdi_decode_cipher_key_req(
    const uint8_t *tlvs,
    size_t len,
    bool is_install,
    mt7921u_cipher_key_params_t *out_key
)
{
    if (out_key == NULL) {
        return MT_ERR_INVALID_ARG;
    }
    memset(out_key, 0, sizeof(*out_key));
    out_key->is_install = is_install;

    const uint8_t *search_buf = tlvs;
    size_t search_len = len;
    mt_wdi_tlv_view_t container;
    if (mt_wdi_tlv_find(tlvs, len, WDI_TLV_SET_CIPHER_KEY_INFO, &container) == MT_OK) {
        search_buf = container.value;
        search_len = container.length;
    }

    mt_wdi_tlv_iter_t it;
    mt_wdi_tlv_iter_init(&it, search_buf, search_len);

    for (;;) {
        mt_wdi_tlv_view_t v;
        bool has_more = false;
        mt_status_t st = mt_wdi_tlv_iter_next(&it, &v, &has_more);
        if (st != MT_OK) {
            return st;
        }
        if (!has_more) {
            break;
        }

        switch (v.type) {
        case WDI_TLV_BSSID:
            if (v.length >= 6u) {
                memcpy(out_key->peer_mac, v.value, 6u);
            }
            break;

        case WDI_TLV_CIPHER_KEY_TYPE_INFO:
            /* Layout: UINT32 KeyType + UINT32 KeyDirection + UINT32 CipherAlgo */
            if (v.length >= 4u) {
                uint32_t key_type = mt_get_le32(v.value);
                out_key->is_pairwise = (key_type == MT_WDI_KEY_TYPE_PAIRWISE);
            }
            break;

        case WDI_TLV_CIPHER_KEY_ID:
            if (v.length >= 4u) {
                out_key->key_id = (uint8_t)mt_get_le32(v.value);
            } else if (v.length >= 1u) {
                out_key->key_id = v.value[0];
            }
            break;

        case WDI_TLV_CIPHER_KEY_CCMP_KEY:
            if (v.length == 16u || v.length == 32u) {
                out_key->cipher_id = (v.length == 32u)
                    ? (uint8_t)MT_MCU_CIPHER_CCMP_256
                    : (uint8_t)MT_MCU_CIPHER_AES_CCMP;
                out_key->key_len = (uint8_t)v.length;
                memcpy(out_key->key, v.value, v.length);
            }
            break;

        case WDI_TLV_CIPHER_KEY_GCMP_KEY:
            if (v.length == 16u || v.length == 32u) {
                out_key->cipher_id = (v.length == 32u)
                    ? (uint8_t)MT_MCU_CIPHER_GCMP_256
                    : (uint8_t)MT_MCU_CIPHER_GCMP;
                out_key->key_len = (uint8_t)v.length;
                memcpy(out_key->key, v.value, v.length);
            }
            break;

        case WDI_TLV_CIPHER_KEY_BIP_KEY:
            if (v.length == 16u) {
                out_key->cipher_id = (uint8_t)MT_MCU_CIPHER_BIP_CMAC_128;
                out_key->key_len = 16u;
                memcpy(out_key->key, v.value, 16u);
            }
            break;

        default:
            break;
        }
    }

    if (is_install && out_key->cipher_id == MT_MCU_CIPHER_NONE) {
        return MT_ERR_BAD_FORMAT;
    }
    return MT_OK;
}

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
)
{
    if (bssid == NULL || out_buf == NULL || out_len == NULL) {
        return MT_ERR_INVALID_ARG;
    }
    if (out_cap < MT_WDI_MSG_HDR_SIZE) {
        return MT_ERR_BUFFER_TOO_SMALL;
    }

    mt_wdi_msg_hdr_t hdr;
    memset(&hdr, 0, sizeof(hdr));
    hdr.port_id = port_id;
    hdr.status = assoc_status;
    hdr.transaction_id = 0u;

    mt_status_t st = mt_wdi_write_msg_hdr(out_buf, out_cap, &hdr);
    if (st != MT_OK) {
        return st;
    }

    mt_wdi_tlv_writer_t w;
    mt_wdi_tlv_writer_init(&w, out_buf + MT_WDI_MSG_HDR_SIZE, out_cap - MT_WDI_MSG_HDR_SIZE);

    size_t res_offs = 0u;
    st = mt_wdi_tlv_begin_container(&w, WDI_TLV_ASSOCIATION_RESULT_PARAMETERS, &res_offs);
    if (st == MT_OK) {
        st = mt_wdi_tlv_put(&w, WDI_TLV_BSSID, bssid, 6u);
    }
    if (st == MT_OK) {
        uint8_t status_payload[8];
        mt_put_le32(status_payload + 0u, assoc_status);
        mt_put_le16(status_payload + 4u, dot11_status_code);
        mt_put_le16(status_payload + 6u, 0u);
        st = mt_wdi_tlv_put(&w, WDI_TLV_STATUS, status_payload, sizeof(status_payload));
    }
    if (st == MT_OK && assoc_req_body != NULL && assoc_req_body_len > 0u && assoc_req_body_len <= 0xffffu) {
        st = mt_wdi_tlv_put(&w, WDI_TLV_ASSOCIATION_REQUEST_FRAME, assoc_req_body, (uint16_t)assoc_req_body_len);
    }
    if (st == MT_OK && assoc_resp_body != NULL && assoc_resp_body_len > 0u && assoc_resp_body_len <= 0xffffu) {
        st = mt_wdi_tlv_put(&w, WDI_TLV_ASSOCIATION_RESPONSE_FRAME, assoc_resp_body, (uint16_t)assoc_resp_body_len);
    }
    if (st == MT_OK) {
        st = mt_wdi_tlv_end_container(&w, res_offs);
    }
    if (st != MT_OK) {
        return st;
    }

    *out_len = MT_WDI_MSG_HDR_SIZE + w.pos;
    return MT_OK;
}

mt_status_t mt_wdi_build_disassociation_indication(
    uint16_t port_id,
    const uint8_t bssid[6],
    uint16_t reason_code,
    uint8_t *out_buf,
    size_t out_cap,
    size_t *out_len
)
{
    if (bssid == NULL || out_buf == NULL || out_len == NULL) {
        return MT_ERR_INVALID_ARG;
    }
    if (out_cap < MT_WDI_MSG_HDR_SIZE) {
        return MT_ERR_BUFFER_TOO_SMALL;
    }

    mt_wdi_msg_hdr_t hdr;
    memset(&hdr, 0, sizeof(hdr));
    hdr.port_id = port_id;
    hdr.transaction_id = 0u;

    mt_status_t st = mt_wdi_write_msg_hdr(out_buf, out_cap, &hdr);
    if (st != MT_OK) {
        return st;
    }

    mt_wdi_tlv_writer_t w;
    mt_wdi_tlv_writer_init(&w, out_buf + MT_WDI_MSG_HDR_SIZE, out_cap - MT_WDI_MSG_HDR_SIZE);

    st = mt_wdi_tlv_put(&w, WDI_TLV_BSSID, bssid, 6u);
    if (st == MT_OK) {
        st = mt_wdi_tlv_put_u32(&w, WDI_TLV_STATUS, (uint32_t)reason_code);
    }
    if (st != MT_OK) {
        return st;
    }

    *out_len = MT_WDI_MSG_HDR_SIZE + w.pos;
    return MT_OK;
}
