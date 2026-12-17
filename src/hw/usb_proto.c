/*
 * SPDX-License-Identifier: BSD-3-Clause
 * Portable MT7921U USB VID/PID lookup, EP0 vendor request builders, and bulk framing.
 */

#include "mt7921u/usb_proto.h"
#include "mt7921u/mac_desc.h"

#include <string.h>

static const mt7921u_usb_device_info_t g_mt7921u_usb_devices[] = {
    {
        0x0e8du, 0x7961u, MT7921U_FW_PROFILE_MT7921,
        "MediaTek MT7921U Generic",
        "WIFI_MT7961_patch_mcu_1_2_hdr.bin",
        "WIFI_RAM_CODE_MT7961_1.bin"
    },
    {
        0x0e8du, 0x7902u, MT7921U_FW_PROFILE_MT7902,
        "MediaTek MT7902U Generic",
        "WIFI_MT7902_patch_mcu_1_1_hdr.bin",
        "WIFI_RAM_CODE_MT7902_1.bin"
    },
    {
        0x3574u, 0x6211u, MT7921U_FW_PROFILE_MT7921,
        "Comfast CF-952AX",
        "WIFI_MT7961_patch_mcu_1_2_hdr.bin",
        "WIFI_RAM_CODE_MT7961_1.bin"
    },
    {
        0x0846u, 0x9060u, MT7921U_FW_PROFILE_MT7921,
        "Netgear Nighthawk A8000 (AXE3000)",
        "WIFI_MT7961_patch_mcu_1_2_hdr.bin",
        "WIFI_RAM_CODE_MT7961_1.bin"
    },
    {
        0x0846u, 0x9065u, MT7921U_FW_PROFILE_MT7921,
        "Netgear A7500",
        "WIFI_MT7961_patch_mcu_1_2_hdr.bin",
        "WIFI_RAM_CODE_MT7961_1.bin"
    },
    {
        0x35bcu, 0x0107u, MT7921U_FW_PROFILE_MT7921,
        "TP-Link Archer TXE50UH",
        "WIFI_MT7961_patch_mcu_1_2_hdr.bin",
        "WIFI_RAM_CODE_MT7961_1.bin"
    }
};

const mt7921u_usb_device_info_t *mt7921u_lookup_usb_device(uint16_t vid, uint16_t pid)
{
    for (size_t i = 0; i < MT_ARRAY_SIZE(g_mt7921u_usb_devices); i++) {
        if (g_mt7921u_usb_devices[i].vid == vid && g_mt7921u_usb_devices[i].pid == pid) {
            return &g_mt7921u_usb_devices[i];
        }
    }
    return NULL;
}

const mt7921u_usb_device_info_t *mt7921u_get_usb_device_table(size_t *out_count)
{
    if (out_count != NULL) {
        *out_count = MT_ARRAY_SIZE(g_mt7921u_usb_devices);
    }
    return g_mt7921u_usb_devices;
}

void mt7921u_build_reg_read_req(uint32_t addr, mt7921u_usb_ctrl_req_t *out_req)
{
    if (out_req == NULL) {
        return;
    }
    memset(out_req, 0, sizeof(*out_req));
    out_req->bm_request_type = (uint8_t)(MT_USB_DIR_IN | MT_USB_TYPE_VENDOR);
    out_req->b_request = (uint8_t)MT_VEND_READ_EXT;
    out_req->w_value = (uint16_t)(addr >> 16u);
    out_req->w_index = (uint16_t)(addr & 0xffffu);
    out_req->w_length = 4u;
}

void mt7921u_build_reg_write_req(uint32_t addr, uint32_t value, mt7921u_usb_ctrl_req_t *out_req)
{
    if (out_req == NULL) {
        return;
    }
    memset(out_req, 0, sizeof(*out_req));
    out_req->bm_request_type = (uint8_t)(MT_USB_DIR_OUT | MT_USB_TYPE_VENDOR);
    out_req->b_request = (uint8_t)MT_VEND_WRITE_EXT;
    out_req->w_value = (uint16_t)(addr >> 16u);
    out_req->w_index = (uint16_t)(addr & 0xffffu);
    out_req->w_length = 4u;
    mt_put_le32(out_req->data, value);
}

void mt7921u_build_uhw_read_req(uint32_t addr, mt7921u_usb_ctrl_req_t *out_req)
{
    if (out_req == NULL) {
        return;
    }
    memset(out_req, 0, sizeof(*out_req));
    out_req->bm_request_type = (uint8_t)(MT_USB_DIR_IN | MT_USB_TYPE_UHW_VENDOR);
    out_req->b_request = (uint8_t)MT_VEND_DEV_MODE;
    out_req->w_value = (uint16_t)(addr >> 16u);
    out_req->w_index = (uint16_t)(addr & 0xffffu);
    out_req->w_length = 4u;
}

void mt7921u_build_uhw_write_req(uint32_t addr, uint32_t value, mt7921u_usb_ctrl_req_t *out_req)
{
    if (out_req == NULL) {
        return;
    }
    memset(out_req, 0, sizeof(*out_req));
    out_req->bm_request_type = (uint8_t)(MT_USB_DIR_OUT | MT_USB_TYPE_UHW_VENDOR);
    out_req->b_request = (uint8_t)MT_VEND_WRITE;
    out_req->w_value = (uint16_t)(addr >> 16u);
    out_req->w_index = (uint16_t)(addr & 0xffffu);
    out_req->w_length = 4u;
    mt_put_le32(out_req->data, value);
}

void mt7921u_build_power_on_req(mt7921u_usb_ctrl_req_t *out_req)
{
    if (out_req == NULL) {
        return;
    }
    memset(out_req, 0, sizeof(*out_req));
    out_req->bm_request_type = (uint8_t)(MT_USB_DIR_OUT | MT_USB_TYPE_VENDOR);
    out_req->b_request = (uint8_t)MT_VEND_POWER_ON;
    out_req->w_value = 0x0000u;
    out_req->w_index = 0x0001u;
    out_req->w_length = 0u;
}

size_t mt7921u_usb_calc_bulk_tx_size(size_t payload_len)
{
    size_t unpadded = MT_USB_HDR_SIZE + payload_len;
    /* Pad to 4-byte boundary + 4 zero terminator bytes */
    return mt_round_up4(unpadded) + MT_USB_TAIL_SIZE;
}

mt_status_t mt7921u_usb_wrap_bulk_tx(
    const uint8_t *payload,
    size_t payload_len,
    uint8_t *out_buf,
    size_t out_cap,
    size_t *out_len
)
{
    if (out_buf == NULL || out_len == NULL) {
        return MT_ERR_INVALID_ARG;
    }
    if (payload_len > 0u && payload == NULL) {
        return MT_ERR_INVALID_ARG;
    }
    if (payload_len > 0xffffu) {
        return MT_ERR_INVALID_ARG;
    }

    size_t total_len = mt7921u_usb_calc_bulk_tx_size(payload_len);
    if (out_cap < total_len) {
        return MT_ERR_BUFFER_TOO_SMALL;
    }

    /* USB header carries payload_len (excluding the 4-byte USB header) and pkt_type=0 */
    uint32_t usb_hdr = mt_field_prep(MT_USB_HDR_TX_BYTES_MASK, (uint32_t)payload_len) |
                       mt_field_prep(MT_USB_HDR_PKT_TYPE_MASK, 0u);
    mt_put_le32(out_buf, usb_hdr);

    if (payload_len > 0u) {
        memcpy(out_buf + MT_USB_HDR_SIZE, payload, payload_len);
    }

    size_t tail_start = MT_USB_HDR_SIZE + payload_len;
    memset(out_buf + tail_start, 0, total_len - tail_start);

    *out_len = total_len;
    return MT_OK;
}

mt_status_t mt7921u_usb_rx_entry_len(
    const uint8_t *buf,
    size_t buf_len,
    size_t *out_pkt_len
)
{
    if (buf == NULL || out_pkt_len == NULL) {
        return MT_ERR_INVALID_ARG;
    }
    if (buf_len < 4u) {
        return MT_ERR_BAD_FORMAT;
    }

    uint32_t rxd0 = mt_get_le32(buf);
    uint32_t pkt_len = mt_field_get(MT_RXD0_LENGTH, rxd0);
    if (pkt_len == 0u || pkt_len > buf_len) {
        return MT_ERR_BAD_FORMAT;
    }

    *out_pkt_len = (size_t)pkt_len;
    return MT_OK;
}
