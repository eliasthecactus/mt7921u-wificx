/*
 * SPDX-License-Identifier: BSD-3-Clause
 * MT7921U USB VID/PID table, endpoint roles, EP0 vendor requests, and bulk framing.
 */

#ifndef MT7921U_USB_PROTO_H
#define MT7921U_USB_PROTO_H

#include "types.h"

/* USB control request type bits (standard USB 2.0/3.0 + MediaTek recipient) */
#define MT_USB_DIR_OUT            0x00u
#define MT_USB_DIR_IN             0x80u
#define MT_USB_TYPE_VENDOR_BASE   0x40u
#define MT_USB_TYPE_VENDOR        (MT_USB_TYPE_VENDOR_BASE | 0x1fu) /* 0x5F */
#define MT_USB_TYPE_UHW_VENDOR    (MT_USB_TYPE_VENDOR_BASE | 0x1eu) /* 0x5E */

/* MediaTek USB vendor control request opcodes */
typedef enum mt_vendor_req {
    MT_VEND_DEV_MODE    = 0x01,
    MT_VEND_WRITE       = 0x02,
    MT_VEND_POWER_ON    = 0x04,
    MT_VEND_MULTI_WRITE = 0x06,
    MT_VEND_MULTI_READ  = 0x07,
    MT_VEND_READ_EEPROM = 0x09,
    MT_VEND_READ_EXT    = 0x63,
    MT_VEND_WRITE_EXT   = 0x66,
    MT_VEND_FEATURE_SET = 0x91
} mt_vendor_req_t;

/* Logical Bulk-IN endpoint roles (assigned in USB interface descriptor order) */
typedef enum mt_usb_in_ep {
    MT_EP_IN_PKT_RX = 0,
    MT_EP_IN_CMD_RESP = 1,
    MT_EP_IN_MAX = 2
} mt_usb_in_ep_t;

/* Logical Bulk-OUT endpoint roles (assigned in USB interface descriptor order) */
typedef enum mt_usb_out_ep {
    MT_EP_OUT_INBAND_CMD = 0,
    MT_EP_OUT_AC_BE = 1,
    MT_EP_OUT_AC_BK = 2,
    MT_EP_OUT_AC_VI = 3,
    MT_EP_OUT_AC_VO = 4,
    MT_EP_OUT_HCCA = 5,
    MT_EP_OUT_MAX = 6
} mt_usb_out_ep_t;

/* USB bulk framing constants (MT792x UDMA) */
#define MT_USB_HDR_SIZE           4u
#define MT_USB_TAIL_SIZE          4u
#define MT_USB_HDR_TX_BYTES_MASK  MT_GENMASK(15, 0)
#define MT_USB_HDR_PKT_TYPE_MASK  MT_GENMASK(17, 16)
#define MT_USB_FWDL_CHUNK_MAX     4096u

typedef enum mt7921u_fw_profile {
    MT7921U_FW_PROFILE_MT7921 = 0,
    MT7921U_FW_PROFILE_MT7902 = 1
} mt7921u_fw_profile_t;

typedef struct mt7921u_usb_device_info {
    uint16_t vid;
    uint16_t pid;
    mt7921u_fw_profile_t fw_profile;
    const char *name;
    const char *patch_filename;
    const char *ram_filename;
} mt7921u_usb_device_info_t;

/* Portable representation of a USB EP0 vendor control transfer setup packet */
typedef struct mt7921u_usb_ctrl_req {
    uint8_t bm_request_type;
    uint8_t b_request;
    uint16_t w_value;
    uint16_t w_index;
    uint16_t w_length;
    uint8_t data[4];
} mt7921u_usb_ctrl_req_t;

/* Look up a supported MT7921U/MT7902U device by USB VID/PID. Returns NULL if unsupported. */
const mt7921u_usb_device_info_t *mt7921u_lookup_usb_device(uint16_t vid, uint16_t pid);

/* Return the total count of known USB VID/PID entries and table pointer. */
const mt7921u_usb_device_info_t *mt7921u_get_usb_device_table(size_t *out_count);

/* The Wi-Fi function has the vendor-specific class code; the Bluetooth interfaces have a different one. */
static inline bool mt7921u_is_wifi_interface(uint8_t if_class, uint8_t if_subclass, uint8_t if_protocol)
{
    return if_class == 0xffu && if_subclass == 0xffu && if_protocol == 0xffu;
}

/* Build EP0 vendor control requests for MT7921U register & power-on operations. */
void mt7921u_build_reg_read_req(uint32_t addr, mt7921u_usb_ctrl_req_t *out_req);
void mt7921u_build_reg_write_req(uint32_t addr, uint32_t value, mt7921u_usb_ctrl_req_t *out_req);
void mt7921u_build_uhw_read_req(uint32_t addr, mt7921u_usb_ctrl_req_t *out_req);
void mt7921u_build_uhw_write_req(uint32_t addr, uint32_t value, mt7921u_usb_ctrl_req_t *out_req);
void mt7921u_build_power_on_req(mt7921u_usb_ctrl_req_t *out_req);

/*
 * Calculate total USB bulk-OUT transfer length for a payload of `payload_len` bytes:
 *   4-byte LE USB header + payload + 4-byte alignment padding + 4-byte zero terminator.
 */
size_t mt7921u_usb_calc_bulk_tx_size(size_t payload_len);

/*
 * Wrap `payload[0..payload_len-1]` into a ready-to-send USB bulk-OUT buffer.
 * Writes the 4-byte LE header, payload bytes, and trailing zero-padding + 4-byte zero tail.
 */
mt_status_t mt7921u_usb_wrap_bulk_tx(
    const uint8_t *payload,
    size_t payload_len,
    uint8_t *out_buf,
    size_t out_cap,
    size_t *out_len
);

/*
 * Inspect a received USB bulk-IN buffer (which begins directly with Connac2 RXD DW0
 * when MT_DRV_RX_DMA_HDR is active on MT7921U) and extract the packet length from RXD0[15:0].
 */
mt_status_t mt7921u_usb_rx_entry_len(
    const uint8_t *buf,
    size_t buf_len,
    size_t *out_pkt_len
);

#endif /* MT7921U_USB_PROTO_H */
