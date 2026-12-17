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

/* ------------------------------------------------------------------ */
/* Enum conversion                                                     */
/* ------------------------------------------------------------------ */

uint32_t mt_wdi_band_from_mt(mt_band_id_t band)
{
    switch (band) {
    case MT_BAND_5GHZ:
        return MT_WDI_BAND_ID_5000;
    case MT_BAND_6GHZ:
        return MT_WDI_BAND_ID_6000;
    case MT_BAND_2GHZ:
    default:
        return MT_WDI_BAND_ID_2400;
    }
}

bool mt_wdi_band_to_mt(uint32_t wdi_band, mt_band_id_t *out_band)
{
    switch (wdi_band) {
    case MT_WDI_BAND_ID_2400:
        *out_band = MT_BAND_2GHZ;
        return true;
    case MT_WDI_BAND_ID_5000:
        *out_band = MT_BAND_5GHZ;
        return true;
    case MT_WDI_BAND_ID_6000:
        *out_band = MT_BAND_6GHZ;
        return true;
    default:
        return false;
    }
}

/* ------------------------------------------------------------------ */
/* Command decoders                                                    */
/* ------------------------------------------------------------------ */

/* Find a TLV that must be present with at least `min_len` bytes. */
static mt_status_t find_min(
    const uint8_t *tlvs,
    size_t len,
    uint16_t type,
    size_t min_len,
    mt_wdi_tlv_view_t *view
)
{
    mt_status_t st = mt_wdi_tlv_find(tlvs, len, type, view);
    if (st != MT_OK) {
        return st;
    }
    return (view->length >= min_len) ? MT_OK : MT_ERR_BAD_FORMAT;
}

mt_status_t mt_wdi_decode_set_radio_state(const uint8_t *tlvs, size_t len, mt_wdi_radio_state_req_t *out)
{
    if (out == NULL) {
        return MT_ERR_INVALID_ARG;
    }
    memset(out, 0, sizeof(*out));

    mt_wdi_tlv_view_t view;
    mt_status_t st = find_min(tlvs, len, MT_WDI_TLV_RADIO_STATE_PARAMETERS, 1u, &view);
    if (st != MT_OK) {
        return st;
    }
    out->software_radio_on = (view.value[0] != 0u);
    return MT_OK;
}

mt_status_t mt_wdi_decode_set_power_state(const uint8_t *tlvs, size_t len, mt_wdi_power_state_req_t *out)
{
    if (out == NULL) {
        return MT_ERR_INVALID_ARG;
    }
    memset(out, 0, sizeof(*out));

    mt_wdi_tlv_view_t view;
    mt_status_t st = find_min(tlvs, len, MT_WDI_TLV_POWER_STATE, 4u, &view);
    if (st != MT_OK) {
        return st;
    }
    out->power_state = mt_get_le32(view.value);

    if (find_min(tlvs, len, MT_WDI_TLV_SET_POWER_DX_REASON, 4u, &view) == MT_OK) {
        out->has_dx_reason = true;
        out->dx_reason = mt_get_le32(view.value);
    }
    return MT_OK;
}

/* One PRIVACY_EXEMPTION_ENTRY TLV per entry: UINT16 EtherType (network order), UINT32 action, UINT32 packet type. */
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
        mt_wdi_tlv_view_t v;
        bool has_more = false;
        mt_status_t st = mt_wdi_tlv_iter_next(&it, &v, &has_more);
        if (st != MT_OK) {
            return st;
        }
        if (!has_more) {
            return MT_OK;
        }
        if (v.type != MT_WDI_TLV_PRIVACY_EXEMPTION_ENTRY) {
            continue;
        }
        if (v.length < 10u) {
            return MT_ERR_BAD_FORMAT;
        }
        if (out->count >= MT_WDI_MAX_PRIVACY_EXEMPTIONS) {
            return MT_ERR_BUFFER_TOO_SMALL;
        }
        mt_wdi_privacy_exemption_t *e = &out->entries[out->count++];
        e->ether_type = mt_get_be16(v.value);
        e->action_type = mt_get_le32(v.value + 2u);
        e->packet_type = mt_get_le32(v.value + 6u);
    }
}

mt_status_t mt_wdi_decode_multicast_list(const uint8_t *tlvs, size_t len, mt_wdi_multicast_list_t *out)
{
    if (out == NULL) {
        return MT_ERR_INVALID_ARG;
    }
    memset(out, 0, sizeof(*out));

    mt_wdi_tlv_view_t view;
    if (mt_wdi_tlv_find(tlvs, len, MT_WDI_TLV_MULTICAST_LIST, &view) != MT_OK) {
        return MT_OK; /* an absent list clears the filter */
    }
    if ((view.length % 6u) != 0u) {
        return MT_ERR_BAD_FORMAT;
    }

    uint32_t count = (uint32_t)view.length / 6u;
    if (count > MT_WDI_MAX_MULTICAST_ADDRS) {
        out->overflow = true;
        count = MT_WDI_MAX_MULTICAST_ADDRS;
    }
    if (count > 0u) {
        memcpy(out->addrs, view.value, (size_t)count * 6u);
    }
    out->count = count;
    return MT_OK;
}

mt_status_t mt_wdi_decode_packet_filter(const uint8_t *tlvs, size_t len, mt_wdi_packet_filter_req_t *out)
{
    if (out == NULL) {
        return MT_ERR_INVALID_ARG;
    }
    memset(out, 0, sizeof(*out));

    mt_wdi_tlv_view_t view;
    mt_status_t st = find_min(tlvs, len, MT_WDI_TLV_PACKET_FILTER_PARAMETERS, 4u, &view);
    if (st != MT_OK) {
        return st;
    }
    out->filter_mask = mt_get_le32(view.value);
    return MT_OK;
}

mt_status_t mt_wdi_decode_cancel(const uint8_t *tlvs, size_t len, mt_wdi_cancel_req_t *out)
{
    if (out == NULL) {
        return MT_ERR_INVALID_ARG;
    }
    memset(out, 0, sizeof(*out));

    mt_wdi_tlv_view_t view;
    mt_status_t st = find_min(tlvs, len, MT_WDI_TLV_CANCEL_PARAMETERS, 10u, &view);
    if (st != MT_OK) {
        return st;
    }
    out->task_message_id = mt_get_le32(view.value);
    out->transaction_id = mt_get_le32(view.value + 4u);
    out->port_id = mt_get_le16(view.value + 8u);
    return MT_OK;
}

mt_status_t mt_wdi_decode_disconnect(const uint8_t *tlvs, size_t len, mt_wdi_disconnect_req_t *out)
{
    if (out == NULL) {
        return MT_ERR_INVALID_ARG;
    }
    memset(out, 0, sizeof(*out));

    mt_wdi_tlv_view_t view;
    mt_status_t st = find_min(tlvs, len, MT_WDI_TLV_DISCONNECT_PARAMETERS, 8u, &view);
    if (st != MT_OK) {
        return st;
    }
    memcpy(out->mac, view.value, 6u);
    out->reason_code = mt_get_le16(view.value + 6u);
    return MT_OK;
}

mt_status_t mt_wdi_decode_dot11_reset(const uint8_t *tlvs, size_t len, mt_wdi_dot11_reset_req_t *out)
{
    if (out == NULL) {
        return MT_ERR_INVALID_ARG;
    }
    memset(out, 0, sizeof(*out));

    mt_wdi_tlv_view_t view;
    mt_status_t st = find_min(tlvs, len, MT_WDI_TLV_DOT11_RESET_PARAMETERS, 1u, &view);
    if (st != MT_OK) {
        return st;
    }
    out->set_default_mib = (view.value[0] != 0u);
    if (find_min(tlvs, len, MT_WDI_TLV_CONFIGURED_MAC_ADDRESS, 6u, &view) == MT_OK) {
        out->has_mac = true;
        memcpy(out->mac, view.value, 6u);
    }
    return MT_OK;
}

mt_status_t mt_wdi_decode_adapter_config(const uint8_t *tlvs, size_t len, mt_wdi_adapter_config_req_t *out)
{
    if (out == NULL) {
        return MT_ERR_INVALID_ARG;
    }
    memset(out, 0, sizeof(*out));

    mt_wdi_tlv_view_t view;
    if (find_min(tlvs, len, MT_WDI_TLV_CONFIGURED_MAC_ADDRESS, 6u, &view) == MT_OK) {
        out->has_mac = true;
        memcpy(out->mac, view.value, 6u);
    }
    if (mt_wdi_tlv_find(tlvs, len, MT_WDI_TLV_BAND_ID_LIST, &view) == MT_OK) {
        out->has_band_list = true;
        for (size_t i = 0u; i + 4u <= view.length; i += 4u) {
            mt_band_id_t band;
            if (mt_wdi_band_to_mt(mt_get_le32(view.value + i), &band)) {
                out->band_disallowed[band] = true;
            }
        }
    }
    return MT_OK;
}

mt_status_t mt_wdi_decode_default_key_id(const uint8_t *tlvs, size_t len, uint32_t *out_key_id)
{
    if (out_key_id == NULL) {
        return MT_ERR_INVALID_ARG;
    }
    mt_wdi_tlv_view_t view;
    mt_status_t st = find_min(tlvs, len, MT_WDI_TLV_DEFAULT_TX_KEY_ID_PARAMETERS, 4u, &view);
    if (st == MT_OK) {
        *out_key_id = mt_get_le32(view.value);
    }
    return st;
}

mt_status_t mt_wdi_decode_operation_mode(const uint8_t *tlvs, size_t len, uint32_t *out_mode)
{
    if (out_mode == NULL) {
        return MT_ERR_INVALID_ARG;
    }
    mt_wdi_tlv_view_t view;
    mt_status_t st = find_min(tlvs, len, MT_WDI_TLV_OPERATION_MODE, 4u, &view);
    if (st == MT_OK) {
        *out_mode = mt_get_le32(view.value);
    }
    return st;
}

mt_status_t mt_wdi_decode_sae_params(const uint8_t *tlvs, size_t len, mt_wdi_sae_params_req_t *out)
{
    if (out == NULL) {
        return MT_ERR_INVALID_ARG;
    }
    memset(out, 0, sizeof(*out));

    mt_wdi_tlv_view_t view;
    mt_status_t st = find_min(tlvs, len, MT_WDI_TLV_BSSID, 6u, &view);
    if (st != MT_OK) {
        return st;
    }
    memcpy(out->bssid, view.value, 6u);

    st = find_min(tlvs, len, MT_WDI_TLV_SAE_REQUEST_TYPE, 4u, &view);
    if (st != MT_OK) {
        return st;
    }
    out->request_type = mt_get_le32(view.value);

    if (out->request_type == MT_WDI_SAE_REQ_COMMIT_PARAMS ||
        out->request_type == MT_WDI_SAE_REQ_COMMIT_H2E_PARAMS) {
        mt_wdi_tlv_view_t c;
        st = mt_wdi_tlv_find(tlvs, len, MT_WDI_TLV_SAE_COMMIT_PARAMS, &c);
        if (st != MT_OK) {
            return st;
        }
        st = find_min(c.value, c.length, MT_WDI_TLV_SAE_FINITE_CYCLIC_GROUP, 2u, &view);
        if (st != MT_OK) {
            return st;
        }
        out->group = mt_get_le16(view.value);
        st = find_min(c.value, c.length, MT_WDI_TLV_SAE_SCALAR, 1u, &view);
        if (st != MT_OK) {
            return st;
        }
        out->scalar = view.value;
        out->scalar_len = view.length;
        st = find_min(c.value, c.length, MT_WDI_TLV_SAE_ELEMENT, 1u, &view);
        if (st != MT_OK) {
            return st;
        }
        out->element = view.value;
        out->element_len = view.length;
        if (find_min(c.value, c.length, MT_WDI_TLV_SAE_ANTI_CLOGGING_TOKEN, 1u, &view) == MT_OK) {
            out->token = view.value;
            out->token_len = view.length;
        }
        if (find_min(c.value, c.length, MT_WDI_TLV_SAE_REJECTED_GROUPS, 2u, &view) == MT_OK) {
            out->rejected_groups = view.value;
            out->rejected_groups_len = view.length;
        }
        if (find_min(c.value, c.length, MT_WDI_TLV_SAE_STATUS_CODE, 2u, &view) == MT_OK) {
            out->status_code = mt_get_le16(view.value);
        } else if (out->request_type == MT_WDI_SAE_REQ_COMMIT_H2E_PARAMS) {
            out->status_code = MT_WLAN_STATUS_SAE_HASH_TO_ELEMENT;
        }
    } else if (out->request_type == MT_WDI_SAE_REQ_CONFIRM_PARAMS) {
        mt_wdi_tlv_view_t c;
        st = mt_wdi_tlv_find(tlvs, len, MT_WDI_TLV_SAE_CONFIRM_PARAMS, &c);
        if (st != MT_OK) {
            return st;
        }
        st = find_min(c.value, c.length, MT_WDI_TLV_SAE_SEND_CONFIRM, 2u, &view);
        if (st != MT_OK) {
            return st;
        }
        out->send_confirm = mt_get_le16(view.value);
        st = find_min(c.value, c.length, MT_WDI_TLV_SAE_CONFIRM, 1u, &view);
        if (st != MT_OK) {
            return st;
        }
        out->confirm = view.value;
        out->confirm_len = view.length;
    } else if (out->request_type != MT_WDI_SAE_REQ_SUCCESS &&
               out->request_type != MT_WDI_SAE_REQ_FAILURE) {
        return MT_ERR_UNSUPPORTED;
    }
    return MT_OK;
}

static void scan_add_channel(mt7921u_scan_req_params_t *req, mt_band_id_t band, uint32_t ch)
{
    if (ch == 0u || ch > 255u || req->num_channels >= MT_SCAN_MAX_CHANNELS) {
        return;
    }
    for (uint32_t i = 0u; i < req->num_channels; i++) {
        if (req->channels[i].band == band && req->channels[i].channel_num == (uint8_t)ch) {
            return;
        }
    }
    req->channels[req->num_channels].band = band;
    req->channels[req->num_channels].channel_num = (uint8_t)ch;
    req->num_channels++;
}

static mt_status_t scan_decode_band(const mt_wdi_tlv_view_t *c, mt7921u_scan_req_params_t *req)
{
    mt_wdi_tlv_view_t view;
    mt_band_id_t band;
    mt_status_t st = find_min(c->value, c->length, MT_WDI_TLV_BANDID, 4u, &view);
    if (st != MT_OK) {
        return st;
    }
    if (!mt_wdi_band_to_mt(mt_get_le32(view.value), &band)) {
        return MT_OK; /* a band we do not have: nothing to scan there */
    }
    if (mt_wdi_tlv_find(c->value, c->length, MT_WDI_TLV_CHANNEL_INFO_LIST, &view) != MT_OK) {
        return MT_OK;
    }
    for (size_t i = 0u; i + 4u <= view.length; i += 4u) {
        scan_add_channel(req, band, mt_get_le32(view.value + i));
    }
    return MT_OK;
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
        case MT_WDI_TLV_BSSID:
            if (view.length >= 6u) {
                memcpy(out_req->bssid, view.value, 6u);
                out_req->has_bssid = !mt_mac_is_broadcast(view.value) && !mt_mac_is_zero(view.value);
            }
            break;

        case MT_WDI_TLV_SCAN_MODE:
            /* bool DiscoveryPersist, UINT32 ScanType, bool LiveUpdates, UINT32 Trigger */
            if (view.length < 5u) {
                return MT_ERR_BAD_FORMAT;
            }
            out_req->active_scan = (mt_get_le32(view.value + 1u) != MT_WDI_SCAN_TYPE_PASSIVE);
            break;

        case MT_WDI_TLV_SCAN_DWELL_TIME:
            /* UINT32 active, UINT32 passive, UINT32 maximum total: all in milliseconds */
            if (view.length < 12u) {
                return MT_ERR_BAD_FORMAT;
            }
            {
                uint32_t active_ms = mt_get_le32(view.value + 0u);
                uint32_t passive_ms = mt_get_le32(view.value + 4u);
                out_req->active_dwell_ms = (active_ms <= 0xffffu) ? (uint16_t)active_ms : 0u;
                out_req->passive_dwell_ms = (passive_ms <= 0xffffu) ? (uint16_t)passive_ms : 0u;
                out_req->max_scan_ms = mt_get_le32(view.value + 8u);
            }
            break;

        case MT_WDI_TLV_SSID:
            if (view.length == 0u) {
                out_req->wildcard_ssid = true;
            } else if (view.length <= MT_IEEE80211_MAX_SSID_LEN && out_req->num_ssids < MT_SCAN_MAX_SSIDS) {
                mt_scan_ssid_t *dst = &out_req->ssids[out_req->num_ssids++];
                dst->len = (uint8_t)view.length;
                memcpy(dst->ssid, view.value, view.length);
            }
            break;

        case MT_WDI_TLV_VENDOR_SPECIFIC_IE:
            if (view.length <= sizeof(out_req->ies)) {
                memcpy(out_req->ies, view.value, view.length);
                out_req->ies_len = view.length;
            }
            break;

        case MT_WDI_TLV_BAND_CHANNEL:
            st = scan_decode_band(&view, out_req);
            if (st != MT_OK) {
                return st;
            }
            break;

        case MT_WDI_TLV_6_GHZ_BAND_CHANNEL:
            {
                mt_wdi_tlv_view_t ch;
                if (find_min(view.value, view.length, MT_WDI_TLV_CHANNEL_NUMBER, 1u, &ch) == MT_OK) {
                    scan_add_channel(out_req, MT_BAND_6GHZ, ch.value[0]);
                }
            }
            break;

        default:
            break;
        }
    }
    return MT_OK;
}

static size_t copy_u32_list(const mt_wdi_tlv_view_t *v, uint32_t *out, size_t max)
{
    size_t n = 0u;
    for (size_t i = 0u; i + 4u <= v->length && n < max; i += 4u) {
        out[n++] = mt_get_le32(v->value + i);
    }
    return n;
}

static mt_status_t append_extra_ies(mt7921u_connect_params_t *out, const mt_wdi_tlv_view_t *v)
{
    if (v->length == 0u) {
        return MT_OK;
    }
    if ((size_t)out->extra_ies_len + v->length > MT_MLME_MAX_EXTRA_IES) {
        return MT_ERR_BUFFER_TOO_SMALL; /* a truncated element list would be malformed on air */
    }
    memcpy(out->extra_ies + out->extra_ies_len, v->value, v->length);
    out->extra_ies_len = (uint16_t)(out->extra_ies_len + v->length);
    return MT_OK;
}

static mt_status_t decode_connect_parameters(const mt_wdi_tlv_view_t *c, mt7921u_connect_params_t *out)
{
    mt_wdi_tlv_iter_t it;
    mt_wdi_tlv_iter_init(&it, c->value, c->length);
    for (;;) {
        mt_wdi_tlv_view_t v;
        bool has_more = false;
        mt_status_t st = mt_wdi_tlv_iter_next(&it, &v, &has_more);
        if (st != MT_OK) {
            return st;
        }
        if (!has_more) {
            return MT_OK;
        }

        switch (v.type) {
        case MT_WDI_TLV_CONNECTION_SETTINGS:
            /* bool roam, bool hidden, bool exclude unencrypted, bool MFP enabled, ... */
            if (v.length < 4u) {
                return MT_ERR_BAD_FORMAT;
            }
            out->hidden_network = (v.value[1] != 0u);
            out->exclude_unencrypted = (v.value[2] != 0u);
            out->mfp_enabled = (v.value[3] != 0u);
            break;

        case MT_WDI_TLV_SSID:
            /* Several SSIDs are allowed; the first one is the profile's. */
            if (out->ssid_len == 0u && v.length > 0u && v.length <= MT_IEEE80211_MAX_SSID_LEN) {
                out->ssid_len = (uint8_t)v.length;
                memcpy(out->ssid, v.value, v.length);
            }
            break;

        case MT_WDI_TLV_AUTH_ALGO_LIST:
            out->num_auth_algos = (uint32_t)copy_u32_list(&v, out->auth_algos, MT_CONNECT_MAX_ALGOS);
            break;

        case MT_WDI_TLV_UNICAST_CIPHER_ALGO_LIST:
            out->num_unicast_ciphers = (uint32_t)copy_u32_list(&v, out->unicast_ciphers, MT_CONNECT_MAX_ALGOS);
            break;

        case MT_WDI_TLV_MULTICAST_CIPHER_ALGO_LIST:
            out->num_multicast_ciphers = (uint32_t)copy_u32_list(&v, out->multicast_ciphers, MT_CONNECT_MAX_ALGOS);
            break;

        case MT_WDI_TLV_EXTRA_ASSOCIATION_REQUEST_IES:
            st = append_extra_ies(out, &v);
            if (st != MT_OK) {
                return st;
            }
            break;

        default:
            break;
        }
    }
}

static mt_status_t decode_connect_bss(const mt_wdi_tlv_view_t *c, mt7921u_connect_params_t *out)
{
    if (out->num_candidates >= MT_CONNECT_MAX_CANDIDATES) {
        return MT_OK; /* keep the OS's most preferred ones */
    }

    mt7921u_connect_candidate_t *cand = &out->candidates[out->num_candidates];
    mt_wdi_tlv_view_t v;
    mt_status_t st = find_min(c->value, c->length, MT_WDI_TLV_BSSID, 6u, &v);
    if (st != MT_OK) {
        return st;
    }
    memcpy(cand->bssid, v.value, 6u);

    if (find_min(c->value, c->length, MT_WDI_TLV_BSS_ENTRY_SIGNAL_INFO, 4u, &v) == MT_OK) {
        int32_t rssi = (int32_t)mt_get_le32(v.value);
        cand->rssi_dbm = (int8_t)((rssi < -127) ? -127 : ((rssi > 0) ? 0 : rssi));
    }
    if (find_min(c->value, c->length, MT_WDI_TLV_BSS_ENTRY_CHANNEL_INFO, 8u, &v) == MT_OK) {
        uint32_t ch = mt_get_le32(v.value);
        if (!mt_wdi_band_to_mt(mt_get_le32(v.value + 4u), &cand->band) || ch == 0u || ch > 255u) {
            return MT_OK; /* not a band we can join: leave the candidate out */
        }
        cand->channel_num = (uint8_t)ch;
    }
    if (find_min(c->value, c->length, MT_WDI_TLV_PMKID, 16u, &v) == MT_OK) {
        cand->has_pmkid = true;
        memcpy(cand->pmkid, v.value, 16u);
    }
    /* Beacons carry the TIM (DTIM period); probe responses are the fallback. */
    if (mt_wdi_tlv_find(c->value, c->length, MT_WDI_TLV_BEACON_FRAME, &v) != MT_OK || v.length == 0u ||
        mt7921u_parse_ap_caps(v.value, v.length, &cand->ap) != MT_OK) {
        if (mt_wdi_tlv_find(c->value, c->length, MT_WDI_TLV_PROBE_RESPONSE_FRAME, &v) == MT_OK) {
            (void)mt7921u_parse_ap_caps(v.value, v.length, &cand->ap);
        }
    }
    out->num_candidates++;
    return MT_OK;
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

    bool have_params = false;
    mt_wdi_tlv_iter_t it;
    mt_wdi_tlv_iter_init(&it, tlvs, len);
    for (;;) {
        mt_wdi_tlv_view_t v;
        bool has_more = false;
        mt_status_t st = mt_wdi_tlv_iter_next(&it, &v, &has_more);
        if (st == MT_OK && has_more) {
            if (v.type == MT_WDI_TLV_CONNECT_PARAMETERS) {
                have_params = true;
                st = decode_connect_parameters(&v, out_params);
            } else if (v.type == MT_WDI_TLV_CONNECT_BSS_ENTRY) {
                st = decode_connect_bss(&v, out_params);
            }
        }
        if (st != MT_OK) {
            return st;
        }
        if (!has_more) {
            break;
        }
    }

    if (!have_params || (out_params->num_candidates == 0u && out_params->ssid_len == 0u)) {
        return MT_ERR_BAD_FORMAT;
    }
    return MT_OK;
}

/* Map an OS cipher and key length to the MCU cipher ID; 0 (NONE) when the pair is invalid. */
static uint8_t mcu_cipher_for(uint32_t dot11_cipher, size_t key_len)
{
    switch (dot11_cipher) {
    case MT_DOT11_CIPHER_CCMP:
        return (key_len == 16u) ? (uint8_t)MT_MCU_CIPHER_AES_CCMP : 0u;
    case MT_DOT11_CIPHER_BIP:
        return (key_len == 16u) ? (uint8_t)MT_MCU_CIPHER_BIP_CMAC_128 : 0u;
    case MT_DOT11_CIPHER_GCMP:
        return (key_len == 16u) ? (uint8_t)MT_MCU_CIPHER_GCMP : 0u;
    case MT_DOT11_CIPHER_GCMP_256:
        return (key_len == 32u) ? (uint8_t)MT_MCU_CIPHER_GCMP_256 : 0u;
    case MT_DOT11_CIPHER_CCMP_256:
        return (key_len == 32u) ? (uint8_t)MT_MCU_CIPHER_CCMP_256 : 0u;
    default:
        return 0u;
    }
}

static mt_status_t decode_one_key(
    const mt_wdi_tlv_view_t *c,
    bool is_install,
    mt7921u_cipher_key_params_t *key
)
{
    memset(key, 0, sizeof(*key));
    key->is_install = is_install;

    mt_wdi_tlv_view_t v;
    if (find_min(c->value, c->length, MT_WDI_TLV_PEER_MAC_ADDRESS, 6u, &v) == MT_OK) {
        key->has_peer_mac = true;
        memcpy(key->peer_mac, v.value, 6u);
    }
    if (find_min(c->value, c->length, MT_WDI_TLV_CIPHER_KEY_ID, 4u, &v) == MT_OK) {
        uint32_t id = mt_get_le32(v.value);
        if (id > 7u) {
            return MT_ERR_BAD_FORMAT;
        }
        key->key_id = (uint8_t)id;
    }

    /* UINT32 cipher, UINT32 direction, UINT8 static, UINT32 key type */
    mt_status_t st = find_min(c->value, c->length, MT_WDI_TLV_CIPHER_KEY_TYPE_INFO, 13u, &v);
    if (st != MT_OK) {
        return st;
    }
    uint32_t cipher = mt_get_le32(v.value);
    uint32_t type = mt_get_le32(v.value + 9u);
    if (type < (uint32_t)MT_KEY_PAIRWISE || type > (uint32_t)MT_KEY_BIGTK) {
        return MT_ERR_BAD_FORMAT;
    }
    key->direction = mt_get_le32(v.value + 4u);
    key->key_type = (mt_key_type_t)type;

    if (!is_install) {
        return MT_OK;
    }

    if (find_min(c->value, c->length, MT_WDI_TLV_CIPHER_KEY_RSC, 6u, &v) == MT_OK) {
        key->has_rsc = true;
        memcpy(key->rsc, v.value, 6u);
    }

    static const uint16_t key_tlvs[] = {
        MT_WDI_TLV_CIPHER_KEY_CCMP_KEY,
        MT_WDI_TLV_CIPHER_KEY_GCMP_KEY,
        MT_WDI_TLV_CIPHER_KEY_GCMP_256_KEY,
        MT_WDI_TLV_CIPHER_KEY_BIP_KEY
    };
    for (size_t i = 0u; i < MT_ARRAY_SIZE(key_tlvs); i++) {
        if (mt_wdi_tlv_find(c->value, c->length, key_tlvs[i], &v) == MT_OK) {
            key->cipher_id = mcu_cipher_for(cipher, v.length);
            if (key->cipher_id == 0u) {
                return MT_ERR_UNSUPPORTED;
            }
            key->key_len = (uint8_t)v.length;
            memcpy(key->key, v.value, v.length);
            return MT_OK;
        }
    }
    return MT_ERR_UNSUPPORTED;
}

mt_status_t mt_wdi_decode_cipher_keys(
    const uint8_t *tlvs,
    size_t len,
    bool is_install,
    mt7921u_cipher_key_params_t *out_keys,
    size_t max_keys,
    size_t *out_count
)
{
    if (out_keys == NULL || out_count == NULL) {
        return MT_ERR_INVALID_ARG;
    }
    *out_count = 0u;

    const uint16_t want = is_install
        ? (uint16_t)MT_WDI_TLV_SET_CIPHER_KEY_INFO
        : (uint16_t)MT_WDI_TLV_DELETE_CIPHER_KEY_INFO;
    mt_wdi_tlv_iter_t it;
    mt_wdi_tlv_iter_init(&it, tlvs, len);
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
        if (v.type != want) {
            continue;
        }
        if (*out_count >= max_keys) {
            return MT_ERR_BUFFER_TOO_SMALL;
        }
        st = decode_one_key(&v, is_install, &out_keys[*out_count]);
        if (st != MT_OK) {
            return st;
        }
        (*out_count)++;
    }
    return (*out_count > 0u) ? MT_OK : MT_ERR_BAD_FORMAT;
}

/* ------------------------------------------------------------------ */
/* Response and indication builders                                    */
/* ------------------------------------------------------------------ */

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

/* Write the header (answering `hdr`, or unsolicited on `port_id`) and start a TLV writer after it. */
static mt_status_t begin_message(
    const mt_wdi_msg_hdr_t *hdr,
    uint16_t port_id,
    uint8_t *out_buf,
    size_t out_cap,
    mt_wdi_tlv_writer_t *w
)
{
    mt_wdi_msg_hdr_t h;
    memset(&h, 0, sizeof(h));
    if (hdr != NULL) {
        h = *hdr;
        h.status = 0u;
    } else {
        h.port_id = port_id;
    }
    mt_status_t st = mt_wdi_write_msg_hdr(out_buf, out_cap, &h);
    if (st != MT_OK) {
        return st;
    }
    mt_wdi_tlv_writer_init(w, out_buf + MT_WDI_MSG_HDR_SIZE, out_cap - MT_WDI_MSG_HDR_SIZE);
    return MT_OK;
}

/* Put an optional byte blob; absent or oversized blobs are skipped. */
static mt_status_t put_blob(mt_wdi_tlv_writer_t *w, uint16_t type, const uint8_t *data, size_t len)
{
    if (data == NULL || len == 0u || len > 0xffffu) {
        return MT_OK;
    }
    return mt_wdi_tlv_put(w, type, data, (uint16_t)len);
}

static void put_le64(uint8_t *p, uint64_t v)
{
    mt_put_le32(p, (uint32_t)(v & 0xffffffffu));
    mt_put_le32(p + 4u, (uint32_t)(v >> 32));
}

mt_status_t mt_wdi_build_radio_status_indication(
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
    mt_wdi_tlv_writer_t w;
    mt_status_t st = begin_message(NULL, port_id, out_buf, out_cap, &w);
    if (st != MT_OK) {
        return st;
    }
    const uint8_t radio[2] = { hw_radio_on ? 1u : 0u, sw_radio_on ? 1u : 0u };
    st = mt_wdi_tlv_put(&w, MT_WDI_TLV_RADIO_STATE, radio, 2u);
    if (st == MT_OK) {
        *out_len = MT_WDI_MSG_HDR_SIZE + w.pos;
    }
    return st;
}

static mt_status_t put_bss_entry(mt_wdi_tlv_writer_t *w, const mt7921u_parsed_bss_t *bss)
{
    size_t off = 0u;
    mt_status_t st = mt_wdi_tlv_begin_container(w, MT_WDI_TLV_BSS_ENTRY, &off);
    if (st == MT_OK) {
        st = mt_wdi_tlv_put(w, MT_WDI_TLV_BSSID, bss->bssid, 6u);
    }
    if (st == MT_OK) {
        st = put_blob(w,
            bss->is_probe_response ? (uint16_t)MT_WDI_TLV_PROBE_RESPONSE_FRAME : (uint16_t)MT_WDI_TLV_BEACON_FRAME,
            bss->raw_body, bss->raw_body_len);
    }
    if (st == MT_OK) {
        uint8_t sig[8];
        mt_put_le32(sig + 0u, (uint32_t)(int32_t)bss->rssi_dbm);
        mt_put_le32(sig + 4u, (uint32_t)bss->link_quality);
        st = mt_wdi_tlv_put(w, MT_WDI_TLV_BSS_ENTRY_SIGNAL_INFO, sig, sizeof(sig));
    }
    if (st == MT_OK) {
        uint8_t ch[8];
        mt_put_le32(ch + 0u, (uint32_t)bss->channel_num);
        mt_put_le32(ch + 4u, mt_wdi_band_from_mt(bss->band));
        st = mt_wdi_tlv_put(w, MT_WDI_TLV_BSS_ENTRY_CHANNEL_INFO, ch, sizeof(ch));
    }
    if (st == MT_OK && bss->host_time_100ns != 0u) {
        uint8_t age[9];
        put_le64(age, bss->host_time_100ns);
        age[8] = 1u; /* cached entry */
        st = mt_wdi_tlv_put(w, MT_WDI_TLV_BSS_ENTRY_AGE_INFO, age, sizeof(age));
    }
    if (st == MT_OK) {
        st = mt_wdi_tlv_end_container(w, off);
    }
    return st;
}

mt_status_t mt_wdi_build_bss_entry_list_indication(
    const mt_wdi_msg_hdr_t *hdr,
    uint16_t port_id,
    const mt7921u_bss_cache_t *cache,
    uint32_t start_index,
    uint8_t *out_buf,
    size_t out_cap,
    size_t *out_len,
    uint32_t *out_next_index
)
{
    if (cache == NULL || out_buf == NULL || out_len == NULL || out_next_index == NULL) {
        return MT_ERR_INVALID_ARG;
    }
    mt_wdi_tlv_writer_t w;
    mt_status_t st = begin_message(hdr, port_id, out_buf, out_cap, &w);
    if (st != MT_OK) {
        return st;
    }

    uint32_t i = start_index;
    for (; i < cache->count; i++) {
        size_t save_pos = w.pos;
        if (put_bss_entry(&w, &cache->entries[i]) != MT_OK) {
            w.pos = save_pos; /* the entry belongs in the next indication */
            break;
        }
    }
    if (i == start_index && i < cache->count) {
        return MT_ERR_BUFFER_TOO_SMALL; /* not even one entry fits: the caller would never progress */
    }
    *out_len = MT_WDI_MSG_HDR_SIZE + w.pos;
    *out_next_index = i;
    return MT_OK;
}

mt_status_t mt_wdi_build_assoc_result_indication(
    uint16_t port_id,
    uint32_t peer_version,
    const mt_wdi_assoc_result_t *r,
    uint8_t *out_buf,
    size_t out_cap,
    size_t *out_len
)
{
    if (r == NULL || out_buf == NULL || out_len == NULL) {
        return MT_ERR_INVALID_ARG;
    }
    mt_wdi_tlv_writer_t w;
    mt_status_t st = begin_message(NULL, port_id, out_buf, out_cap, &w);
    if (st != MT_OK) {
        return st;
    }

    size_t off = 0u;
    st = mt_wdi_tlv_begin_container(&w, MT_WDI_TLV_ASSOCIATION_RESULT, &off);
    if (st == MT_OK) {
        st = mt_wdi_tlv_put(&w, MT_WDI_TLV_BSSID, r->bssid, 6u);
    }
    if (st == MT_OK) {
        uint8_t p[48];
        size_t n = 0u;
        memset(p, 0, sizeof(p));
        mt_put_le32(p + n, r->assoc_status); n += 4u;
        mt_put_le32(p + n, r->dot11_status_code); n += 4u;
        p[n++] = r->reassociation ? 1u : 0u;
        mt_put_le32(p + n, r->auth_algo); n += 4u;
        mt_put_le32(p + n, r->unicast_cipher); n += 4u;
        mt_put_le32(p + n, r->multicast_cipher); n += 4u;
        mt_put_le32(p + n, r->multicast_mgmt_cipher); n += 4u;
        p[n++] = 0u; /* four-address mode */
        p[n++] = r->port_authorized ? 1u : 0u;
        p[n++] = r->wmm_enabled ? 1u : 0u;
        mt_put_le32(p + n, MT_WDI_DS_UNKNOWN); n += 4u;
        mt_put_le32(p + n, 0u); n += 4u; /* association comeback time */
        mt_put_le32(p + n, mt_wdi_band_from_mt(r->band)); n += 4u;
        mt_put_le32(p + n, 0u); n += 4u; /* IHV association status */
        if (peer_version >= MT_WDI_VERSION(1, 1, 11)) {
            n += 4u; /* offloads to disable: none */
        }
        st = mt_wdi_tlv_put(&w, MT_WDI_TLV_ASSOCIATION_RESULT_PARAMETERS, p, (uint16_t)n);
    }
    if (st == MT_OK) {
        st = put_blob(&w, MT_WDI_TLV_ASSOCIATION_REQUEST_FRAME, r->assoc_req_body, r->assoc_req_body_len);
    }
    if (st == MT_OK) {
        st = put_blob(&w, MT_WDI_TLV_ASSOCIATION_RESPONSE_FRAME, r->assoc_resp_body, r->assoc_resp_body_len);
    }
    if (st == MT_OK) {
        st = put_blob(&w, MT_WDI_TLV_AUTHENTICATION_RESPONSE_FRAME, r->auth_resp_body, r->auth_resp_body_len);
    }
    if (st == MT_OK) {
        st = put_blob(&w, MT_WDI_TLV_BEACON_PROBE_RESPONSE, r->beacon_body, r->beacon_body_len);
    }
    if (st == MT_OK) {
        st = mt_wdi_tlv_put_u32(&w, MT_WDI_TLV_PHY_TYPE_LIST, r->phy_type);
    }
    if (st == MT_OK) {
        st = mt_wdi_tlv_end_container(&w, off);
    }
    if (st == MT_OK) {
        *out_len = MT_WDI_MSG_HDR_SIZE + w.pos;
    }
    return st;
}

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
)
{
    if (bssid == NULL || out_buf == NULL || out_len == NULL) {
        return MT_ERR_INVALID_ARG;
    }
    mt_wdi_tlv_writer_t w;
    mt_status_t st = begin_message(NULL, port_id, out_buf, out_cap, &w);
    if (st != MT_OK) {
        return st;
    }
    uint8_t p[10];
    memcpy(p, bssid, 6u);
    mt_put_le32(p + 6u, assoc_status);
    st = mt_wdi_tlv_put(&w, MT_WDI_TLV_DISASSOC_INDICATION_PARAMETERS, p, sizeof(p));
    if (st == MT_OK) {
        st = put_blob(&w,
            is_disassoc ? (uint16_t)MT_WDI_TLV_DISCONNECT_DISASSOC_FRAME : (uint16_t)MT_WDI_TLV_DISCONNECT_DEAUTH_FRAME,
            frame_body, frame_body_len);
    }
    if (st == MT_OK) {
        *out_len = MT_WDI_MSG_HDR_SIZE + w.pos;
    }
    return st;
}

mt_status_t mt_wdi_build_link_state_indication(
    uint16_t port_id,
    uint32_t peer_version,
    const mt_wdi_link_state_t *link,
    uint8_t *out_buf,
    size_t out_cap,
    size_t *out_len
)
{
    if (link == NULL || out_buf == NULL || out_len == NULL) {
        return MT_ERR_INVALID_ARG;
    }
    mt_wdi_tlv_writer_t w;
    mt_status_t st = begin_message(NULL, port_id, out_buf, out_cap, &w);
    if (st != MT_OK) {
        return st;
    }
    uint8_t p[15];
    memcpy(p, link->peer_mac, 6u);
    mt_put_le32(p + 6u, link->tx_speed_kbps);
    mt_put_le32(p + 10u, link->rx_speed_kbps);
    p[14] = link->link_quality;
    st = mt_wdi_tlv_put(&w, MT_WDI_TLV_LINK_STATE_CHANGE_PARAMETERS, p, sizeof(p));

    if (st == MT_OK && peer_version >= MT_WDI_VERSION(2, 0, 5)) {
        uint8_t q[40];
        memset(q, 0, sizeof(q)); /* link ID 0: not an MLO link */
        memcpy(q + 4u, link->local_mac, 6u);
        memcpy(q + 10u, link->peer_mac, 6u);
        mt_put_le32(q + 16u, link->channel_num);
        mt_put_le32(q + 20u, mt_wdi_band_from_mt(link->band));
        mt_put_le32(q + 24u, (uint32_t)link->rssi_dbm);
        mt_put_le32(q + 28u, link->bandwidth_mhz);
        mt_put_le32(q + 32u, link->tx_mcs);
        mt_put_le32(q + 36u, link->rx_mcs);
        st = mt_wdi_tlv_put(&w, MT_WDI_TLV_LINK_INFO, q, sizeof(q));
    }
    if (st == MT_OK) {
        *out_len = MT_WDI_MSG_HDR_SIZE + w.pos;
    }
    return st;
}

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
)
{
    if (bssid == NULL || out_buf == NULL || out_len == NULL) {
        return MT_ERR_INVALID_ARG;
    }
    mt_wdi_tlv_writer_t w;
    mt_status_t st = begin_message(NULL, port_id, out_buf, out_cap, &w);
    if (st == MT_OK) {
        st = mt_wdi_tlv_put(&w, MT_WDI_TLV_BSSID, bssid, 6u);
    }
    if (st == MT_OK) {
        st = mt_wdi_tlv_put_u32(&w, MT_WDI_TLV_SAE_INDICATION_TYPE, indication_type);
    }
    if (st == MT_OK && indication_type == MT_WDI_SAE_IND_COMMIT_FRAME) {
        st = put_blob(&w, MT_WDI_TLV_SAE_COMMIT_FRAME, frame_body, frame_body_len);
    }
    if (st == MT_OK && indication_type == MT_WDI_SAE_IND_CONFIRM_FRAME) {
        st = put_blob(&w, MT_WDI_TLV_SAE_CONFIRM_FRAME, frame_body, frame_body_len);
    }
    if (st == MT_OK && indication_type == MT_WDI_SAE_IND_ERROR) {
        st = mt_wdi_tlv_put_u32(&w, MT_WDI_TLV_SAE_STATUS, sae_status);
    }
    if (st == MT_OK) {
        *out_len = MT_WDI_MSG_HDR_SIZE + w.pos;
    }
    return st;
}

mt_status_t mt_wdi_build_statistics_response(
    const mt_wdi_msg_hdr_t *req_hdr,
    const mt_wdi_statistics_t *s,
    uint8_t *out_buf,
    size_t out_cap,
    size_t *out_len
)
{
    if (req_hdr == NULL || s == NULL || out_buf == NULL || out_len == NULL) {
        return MT_ERR_INVALID_ARG;
    }
    mt_wdi_tlv_writer_t w;
    mt_status_t st = begin_message(req_hdr, 0u, out_buf, out_cap, &w);
    if (st != MT_OK) {
        return st;
    }

    uint8_t mac[6u + (13u * 8u)];
    memset(mac, 0, sizeof(mac));
    memcpy(mac, s->peer_mac, 6u);
    put_le64(mac + 6u + (0u * 8u), s->tx_unicast);
    put_le64(mac + 6u + (1u * 8u), s->rx_unicast);
    put_le64(mac + 6u + (11u * 8u), s->rx_decrypt_ok);
    put_le64(mac + 6u + (12u * 8u), s->rx_decrypt_fail);
    st = mt_wdi_tlv_put(&w, MT_WDI_TLV_MAC_STATISTICS, mac, sizeof(mac));

    if (st == MT_OK) {
        uint8_t phy[4u + (18u * 8u)];
        memset(phy, 0, sizeof(phy));
        mt_put_le32(phy, s->phy_type);
        put_le64(phy + 4u + (0u * 8u), s->tx_frames);
        put_le64(phy + 4u + (1u * 8u), s->tx_multicast);
        put_le64(phy + 4u + (2u * 8u), s->tx_failed);
        put_le64(phy + 4u + (10u * 8u), s->rx_frames);
        put_le64(phy + 4u + (11u * 8u), s->rx_multicast);
        put_le64(phy + 4u + (17u * 8u), s->rx_fcs_errors);
        st = mt_wdi_tlv_put(&w, MT_WDI_TLV_PHY_STATISTICS, phy, sizeof(phy));
    }
    if (st == MT_OK) {
        *out_len = MT_WDI_MSG_HDR_SIZE + w.pos;
    }
    return st;
}

/* The station never enters 802.11 power save on its own, so everything but the beacon interval is zero. */
mt_status_t mt_wdi_build_auto_power_save_response(
    const mt_wdi_msg_hdr_t *req_hdr,
    uint16_t beacon_interval_tu,
    uint8_t *out_buf,
    size_t out_cap,
    size_t *out_len
)
{
    if (req_hdr == NULL || out_buf == NULL || out_len == NULL) {
        return MT_ERR_INVALID_ARG;
    }
    mt_wdi_tlv_writer_t w;
    mt_status_t st = begin_message(req_hdr, 0u, out_buf, out_cap, &w);
    if (st != MT_OK) {
        return st;
    }
    uint8_t p[8u + 12u + 48u];
    memset(p, 0, sizeof(p));
    mt_put_le16(p + 4u, beacon_interval_tu);
    st = mt_wdi_tlv_put(&w, MT_WDI_TLV_GET_AUTO_POWER_SAVE, p, sizeof(p));
    if (st == MT_OK) {
        *out_len = MT_WDI_MSG_HDR_SIZE + w.pos;
    }
    return st;
}
