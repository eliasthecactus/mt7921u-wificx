/*
 * SPDX-License-Identifier: BSD-3-Clause
 * Host unit test suite for the portable MT7921U hardware protocol core.
 */

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mt7921u/types.h"
#include "mt7921u/regs.h"
#include "mt7921u/usb_proto.h"
#include "mt7921u/fw_format.h"
#include "mt7921u/mcu.h"
#include "mt7921u/mac_desc.h"

static void put_be32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)((v >> 24u) & 0xffu);
    p[1] = (uint8_t)((v >> 16u) & 0xffu);
    p[2] = (uint8_t)((v >> 8u) & 0xffu);
    p[3] = (uint8_t)(v & 0xffu);
}

static void test_usb_device_lookup_and_ctrl_reqs(void)
{
    size_t count = 0;
    const mt7921u_usb_device_info_t *tbl = mt7921u_get_usb_device_table(&count);
    assert(tbl != NULL);
    assert(count == 6u);

    /* Known MT7921U devices */
    const mt7921u_usb_device_info_t *dev = mt7921u_lookup_usb_device(0x0e8du, 0x7961u);
    assert(dev != NULL);
    assert(dev->fw_profile == MT7921U_FW_PROFILE_MT7921);
    assert(strcmp(dev->ram_filename, "WIFI_RAM_CODE_MT7961_1.bin") == 0);

    dev = mt7921u_lookup_usb_device(0x0846u, 0x9060u); /* Netgear A8000 */
    assert(dev != NULL);
    assert(dev->fw_profile == MT7921U_FW_PROFILE_MT7921);

    dev = mt7921u_lookup_usb_device(0x0e8du, 0x7902u); /* MT7902U */
    assert(dev != NULL);
    assert(dev->fw_profile == MT7921U_FW_PROFILE_MT7902);

    assert(mt7921u_lookup_usb_device(0x1234u, 0x5678u) == NULL);

    /* EP0 vendor control request encoding */
    mt7921u_usb_ctrl_req_t req;
    mt7921u_build_reg_read_req(MT_HW_CHIPID, &req);
    assert(req.bm_request_type == 0xdfu); /* USB_DIR_IN | USB_TYPE_VENDOR | 0x1F */
    assert(req.b_request == MT_VEND_READ_EXT);
    assert(req.w_value == 0x7001u);
    assert(req.w_index == 0x0200u);
    assert(req.w_length == 4u);

    mt7921u_build_reg_write_req(MT_UDMA_TX_QSEL, MT_FW_DL_EN, &req);
    assert(req.bm_request_type == 0x5fu); /* USB_DIR_OUT | USB_TYPE_VENDOR | 0x1F */
    assert(req.b_request == MT_VEND_WRITE_EXT);
    assert(req.w_value == 0x7400u);
    assert(req.w_index == 0x0008u);
    assert(mt_get_le32(req.data) == MT_FW_DL_EN);

    mt7921u_build_uhw_read_req(MT_CBTOP_RGU_WF_SUBSYS_RST, &req);
    assert(req.bm_request_type == 0xdeu); /* USB_DIR_IN | USB_TYPE_VENDOR | 0x1E */
    assert(req.b_request == MT_VEND_DEV_MODE);
    assert(req.w_value == 0x7000u);
    assert(req.w_index == 0x2600u);

    mt7921u_build_uhw_write_req(MT_SSUSB_EPCTL_CSR_EP_RST_OPT, 0u, &req);
    assert(req.bm_request_type == 0x5eu);
    assert(req.b_request == MT_VEND_WRITE);
    assert(req.w_value == 0x7401u);
    assert(req.w_index == 0x1890u);

    mt7921u_build_power_on_req(&req);
    assert(req.bm_request_type == 0x5fu);
    assert(req.b_request == MT_VEND_POWER_ON);
    assert(req.w_value == 0x0000u);
    assert(req.w_index == 0x0001u);
    assert(req.w_length == 0u);
}

static void test_usb_bulk_framing(void)
{
    const uint8_t payload[5] = { 0xde, 0xad, 0xbe, 0xef, 0x42 };
    uint8_t buf[32];
    size_t out_len = 0;

    /* 4 (hdr) + 5 (payload) = 9 -> round_up4(9) = 12 -> + 4 zero tail = 16 bytes */
    assert(mt7921u_usb_calc_bulk_tx_size(5u) == 16u);
    assert(mt7921u_usb_calc_bulk_tx_size(8u) == 16u); /* 4 + 8 = 12 -> + 4 = 16 */

    memset(buf, 0xaa, sizeof(buf));
    assert(mt7921u_usb_wrap_bulk_tx(payload, sizeof(payload), buf, sizeof(buf), &out_len) == MT_OK);
    assert(out_len == 16u);
    assert(mt_get_le32(buf) == 5u);
    assert(memcmp(buf + 4, payload, 5u) == 0);
    for (size_t i = 9u; i < 16u; i++) {
        assert(buf[i] == 0u);
    }

    /* Buffer too small fails cleanly */
    assert(mt7921u_usb_wrap_bulk_tx(payload, sizeof(payload), buf, 15u, &out_len) == MT_ERR_BUFFER_TOO_SMALL);
}

static void test_patch_and_ram_firmware_parsers(void)
{
    /* 1. Synthetic Connac2 ROM patch image (96-byte hdr + 64-byte sec + 32-byte payload) */
    uint8_t patch_buf[96 + 64 + 32];
    memset(patch_buf, 0, sizeof(patch_buf));
    mt7921u_patch_hdr_raw_t *phdr = (mt7921u_patch_hdr_raw_t *)patch_buf;
    memcpy(phdr->build_date, "20261216120000a ", 16);
    memcpy(phdr->platform, "ALPS", 4);
    put_be32(phdr->hw_sw_ver_be, 0x00008a10u);
    put_be32(phdr->patch_ver_be, 0x00000002u);
    put_be32(phdr->desc.n_region_be, 1u);

    mt7921u_patch_sec_raw_t *psec = (mt7921u_patch_sec_raw_t *)(patch_buf + 96);
    put_be32(psec->type_be, MT_PATCH_SEC_TYPE_INFO);
    put_be32(psec->offs_be, 160u);
    put_be32(psec->size_be, 32u);
    put_be32(psec->addr_be, MT_CONNAC2_PATCH_ADDR_2); /* 0x900000 -> PATCH_START_REQ */
    put_be32(psec->len_be, 32u);
    put_be32(psec->sec_key_idx_be, (MT_PATCH_SEC_ENC_TYPE_AES << 24u) | 0x02u);

    mt7921u_patch_image_t patch_img;
    assert(mt7921u_patch_parse(patch_buf, sizeof(patch_buf), &patch_img) == MT_OK);
    assert(strcmp(patch_img.platform, "ALPS") == 0);
    assert(patch_img.hw_sw_ver == 0x00008a10u);
    assert(patch_img.region_count == 1u);
    assert(patch_img.regions[0].target_addr == 0x00900000u);
    assert(patch_img.regions[0].data_offset == 160u);
    assert(patch_img.regions[0].data_len == 32u);
    assert(patch_img.regions[0].use_patch_start_cmd == true);
    assert((patch_img.regions[0].dl_mode & MT_DL_MODE_NEED_RSP) != 0u);
    assert((patch_img.regions[0].dl_mode & MT_DL_MODE_ENCRYPT) != 0u);
    assert((patch_img.regions[0].dl_mode & MT_DL_MODE_RESET_SEC_IV) != 0u);
    assert(mt_field_get(MT_DL_MODE_KEY_IDX, patch_img.regions[0].dl_mode) == 2u);

    /* Truncated patch must fail bounds check */
    assert(mt7921u_patch_parse(patch_buf, sizeof(patch_buf) - 1u, &patch_img) == MT_ERR_BAD_FORMAT);

    /* 2. Synthetic Connac2 RAM firmware image (2 regions: 64B + 48B + 2*40B descriptors + 36B trailer) */
    uint8_t ram_buf[64 + 48 + 80 + 36];
    memset(ram_buf, 0, sizeof(ram_buf));

    mt7921u_fw_region_raw_t *r0 = (mt7921u_fw_region_raw_t *)(ram_buf + 64 + 48);
    mt7921u_fw_region_raw_t *r1 = (mt7921u_fw_region_raw_t *)(ram_buf + 64 + 48 + 40);
    mt7921u_fw_trailer_raw_t *tr = (mt7921u_fw_trailer_raw_t *)(ram_buf + 64 + 48 + 80);

    mt_put_le32(r0->addr_le, 0x00080000u);
    mt_put_le32(r0->len_le, 64u);
    r0->feature_set = MT_FW_FEATURE_OVERRIDE_ADDR | MT_FW_FEATURE_SET_ENCRYPT | MT_FW_FEATURE_ENCRY_MODE;

    mt_put_le32(r1->addr_le, 0x00100000u);
    mt_put_le32(r1->len_le, 48u);
    r1->feature_set = MT_FW_FEATURE_NON_DL;

    tr->chip_id = 0x61u;
    tr->eco_code = 0x01u;
    tr->n_region = 2u;
    memcpy(tr->fw_ver, "0001020304", 10);
    memcpy(tr->build_date, "20261216213000a", 15);
    mt_put_le32(tr->crc_le, 0x11223344u);

    mt7921u_ram_fw_image_t ram_img;
    assert(mt7921u_ram_fw_parse(ram_buf, sizeof(ram_buf), &ram_img) == MT_OK);
    assert(ram_img.chip_id == 0x61u);
    assert(ram_img.region_count == 2u);
    assert(ram_img.regions[0].target_addr == 0x00080000u);
    assert(ram_img.regions[0].data_offset == 0u);
    assert(ram_img.regions[0].data_len == 64u);
    assert(ram_img.regions[0].skip_download == false);
    assert(ram_img.regions[0].use_patch_start_cmd == false);
    assert((ram_img.regions[0].dl_mode & MT_DL_CONFIG_ENCRY_MODE_SEL) != 0u);
    assert(ram_img.regions[1].data_offset == 64u);
    assert(ram_img.regions[1].skip_download == true);
    assert(ram_img.start_override_addr == 0x00080000u);
    assert(ram_img.start_option == MT_FW_START_OVERRIDE);
}

static void test_mcu_framing_and_nic_capab(void)
{
    mt7921u_mcu_seq_t seq = { 0 };
    for (int i = 1; i <= 15; i++) {
        assert(mt7921u_mcu_next_seq(&seq) == (uint8_t)i);
    }
    /* Wraps from 15 directly back to 1 (never 0) */
    assert(mt7921u_mcu_next_seq(&seq) == 1u);

    /* Legacy PATCH_SEM_CONTROL command */
    uint8_t cmd_buf[256];
    size_t cmd_len = 0;
    uint8_t cmd_seq = 0;
    uint8_t ep = 0xffu;

    assert(mt7921u_mcu_build_patch_sem_cmd(&seq, true, cmd_buf, sizeof(cmd_buf), &cmd_len, &cmd_seq) == MT_OK);
    assert(cmd_seq == 2u);
    /* 4 USB hdr + 64 mcu_txd + 4 body = 72 -> +4 zero tail = 76 */
    assert(cmd_len == 76u);
    assert(mt_get_le32(cmd_buf) == 68u);

    const mt7921u_mcu_txd_t *txd = (const mt7921u_mcu_txd_t *)(cmd_buf + 4);
    assert(txd->cid == MT_MCU_CMD_PATCH_SEM_CONTROL);
    assert(txd->pkt_type == MT_MCU_PKT_ID);
    assert(txd->seq == 2u);
    assert(txd->set_query == MT_MCU_Q_NA);
    assert(mt_get_le16(txd->len_le) == (68u - 32u));
    assert(mt_get_le32(cmd_buf + 4 + sizeof(*txd)) == MT_PATCH_SEM_GET);

    /* FW_SCATTER goes to MT_EP_OUT_AC_BE without MCU TXD */
    const uint8_t fw_chunk[8] = { 1, 2, 3, 4, 5, 6, 7, 8 };
    assert(mt7921u_mcu_build_usb_cmd(
        &seq, MT_MCU_CMD(MT_MCU_CMD_FW_SCATTER), fw_chunk, sizeof(fw_chunk),
        cmd_buf, sizeof(cmd_buf), &cmd_len, &cmd_seq, &ep) == MT_OK);
    assert(ep == MT_EP_OUT_AC_BE);
    assert(cmd_len == 16u);
    assert(memcmp(cmd_buf + 4, fw_chunk, sizeof(fw_chunk)) == 0);

    /* Unified MCU command */
    const uint8_t uni_body[4] = { 0x10, 0x20, 0x30, 0x40 };
    assert(mt7921u_mcu_build_usb_cmd(
        &seq, MT_MCU_UNI_CMD(MT_MCU_UNI_CMD_BSS_INFO_UPDATE), uni_body, sizeof(uni_body),
        cmd_buf, sizeof(cmd_buf), &cmd_len, &cmd_seq, &ep) == MT_OK);
    assert(ep == MT_EP_OUT_INBAND_CMD);
    assert(cmd_len == (4u + 48u + 4u + 4u));
    const mt7921u_mcu_uni_txd_t *uni = (const mt7921u_mcu_uni_txd_t *)(cmd_buf + 4);
    assert(mt_get_le16(uni->cid_le) == MT_MCU_UNI_CMD_BSS_INFO_UPDATE);
    assert(uni->pkt_type == MT_MCU_PKT_ID);
    assert(uni->option == MT_MCU_UNI_OPT_EXT_ACK);

    /* Short patch semaphore response RXD (32-byte header + 1-byte status) */
    uint8_t sem_resp[33];
    memset(sem_resp, 0, sizeof(sem_resp));
    sem_resp[28] = MT_MCU_EVENT_MT_PATCH_SEM;
    sem_resp[29] = 2u; /* seq */
    sem_resp[32] = MT_PATCH_NOT_DL_SEM_SUCCESS;

    mt7921u_mcu_resp_view_t view;
    assert(mt7921u_mcu_parse_rxd(MT_MCU_CMD(MT_MCU_CMD_PATCH_SEM_CONTROL), sem_resp, sizeof(sem_resp), 2u, &view) == MT_OK);
    assert(view.payload_len == 1u);
    assert(view.payload[0] == MT_PATCH_NOT_DL_SEM_SUCCESS);
    assert(mt7921u_mcu_parse_rxd(MT_MCU_CMD(MT_MCU_CMD_PATCH_SEM_CONTROL), sem_resp, sizeof(sem_resp), 9u, &view) == MT_ERR_SEQ_MISMATCH);

    /* GET_NIC_CAPAB TLV decoding */
    uint8_t cap_tlv[4 + (8 + 6) + (8 + 1) + (8 + 12) + (8 + 8)];
    memset(cap_tlv, 0, sizeof(cap_tlv));
    size_t p = 0;
    mt_put_le16(cap_tlv + p, 4u); p += 4u;

    /* TLV 1: MAC address */
    mt_put_le32(cap_tlv + p, MT_NIC_CAP_MAC_ADDR); p += 4u;
    mt_put_le32(cap_tlv + p, 6u); p += 4u;
    const uint8_t mac[6] = { 0x00, 0x0c, 0x43, 0x79, 0x21, 0xaa };
    memcpy(cap_tlv + p, mac, 6u); p += 6u;

    /* TLV 2: 6 GHz enabled */
    mt_put_le32(cap_tlv + p, MT_NIC_CAP_6G); p += 4u;
    mt_put_le32(cap_tlv + p, 1u); p += 4u;
    cap_tlv[p++] = 1u;

    /* TLV 3: PHY capabilities (HT, VHT, 5G, BW=80MHz, 2x2 NSS, LDPC, STBC, 2.4+5G, HE) */
    mt_put_le32(cap_tlv + p, MT_NIC_CAP_PHY); p += 4u;
    mt_put_le32(cap_tlv + p, 12u); p += 4u;
    cap_tlv[p + 0] = 1u;  /* ht */
    cap_tlv[p + 1] = 1u;  /* vht */
    cap_tlv[p + 2] = 1u;  /* _5g */
    cap_tlv[p + 3] = 2u;  /* max_bw */
    cap_tlv[p + 4] = 2u;  /* nss = 2 -> antenna_mask = 0x3 */
    cap_tlv[p + 6] = 1u;  /* tx_ldpc */
    cap_tlv[p + 7] = 1u;  /* rx_ldpc */
    cap_tlv[p + 8] = 1u;  /* tx_stbc */
    cap_tlv[p + 9] = 1u;  /* rx_stbc */
    cap_tlv[p + 10] = 0x03u; /* 2.4G + 5G hw_path */
    cap_tlv[p + 11] = 1u; /* he (Wi-Fi 6) */
    p += 12u;

    /* TLV 4: Chip cap bitmask */
    mt_put_le32(cap_tlv + p, MT_NIC_CAP_CHIP_CAP); p += 4u;
    mt_put_le32(cap_tlv + p, 8u); p += 4u;
    mt_put_le32(cap_tlv + p, 0x00000033u); p += 8u;

    mt7921u_nic_capab_t cap;
    assert(mt7921u_mcu_parse_nic_capab(cap_tlv, p, &cap) == MT_OK);
    assert(cap.has_mac_addr && memcmp(cap.mac_addr, mac, 6u) == 0);
    assert(cap.has_2ghz && cap.has_5ghz && cap.has_6ghz);
    assert(cap.nss == 2u && cap.antenna_mask == 0x03u);
    assert(cap.has_ht && cap.has_vht && cap.has_he);
    assert(cap.tx_ldpc && cap.rx_ldpc && cap.tx_stbc && cap.rx_stbc);
    assert(cap.chip_cap == 0x33ull);

    /* A record that ends early costs only itself. */
    assert(mt7921u_mcu_parse_nic_capab(cap_tlv, p - 3u, &cap) == MT_OK);
    assert(cap.has_mac_addr && cap.has_he && cap.chip_cap == 0u);
}

static void test_txd_and_rxd_descriptors(void)
{
    /* TXD encoding for an 802.3 HW-encap data frame */
    mt7921u_txd_params_t txp;
    memset(&txp, 0, sizeof(txp));
    txp.frame_len = 1500u;
    txp.wlan_idx = 3u;
    txp.q_idx = 0u;
    txp.own_mac_idx = 0u;
    txp.tid = 5u;
    txp.pid = 7u;
    txp.hdr_format = MT_HDR_FORMAT_802_3;
    txp.protect_frame = true;
    txp.request_tx_status = true;
    txp.is_ethertype = true;

    uint8_t txd[MT_USB_TXD_SIZE];
    assert(mt7921u_encode_txd(&txp, txd) == MT_OK);

    uint32_t dw0 = mt_get_le32(txd + 0u);
    uint32_t dw1 = mt_get_le32(txd + 4u);
    uint32_t dw3 = mt_get_le32(txd + 12u);
    uint32_t dw5 = mt_get_le32(txd + 20u);

    assert(mt_field_get(MT_TXD0_TX_BYTES, dw0) == (1500u + MT_USB_TXD_SIZE));
    assert(mt_field_get(MT_TXD0_PKT_FMT, dw0) == 1u); /* store and forward */
    assert((dw1 & MT_TXD1_LONG_FORMAT) != 0u);
    assert((dw1 & MT_TXD1_ETH_802_3) != 0u);
    assert(mt_field_get(MT_TXD1_WLAN_IDX, dw1) == 3u);
    assert(mt_field_get(MT_TXD1_TID, dw1) == 5u);
    assert((dw3 & MT_TXD3_PROTECT_FRAME) != 0u);
    assert(mt_field_get(MT_TXD5_PID, dw5) == 7u);

    /* RXD parsing with Groups 2 + 3 + 2-byte header pad + 20-byte 802.3 payload */
    /* Base (24) + Group 2 (8) + Group 3 (8) + pad (2) + payload (20) = 62 bytes */
    uint8_t rxd_buf[62];
    memset(rxd_buf, 0, sizeof(rxd_buf));

    uint32_t rdw0 = mt_field_prep(MT_RXD0_LENGTH, 62u) |
                    mt_field_prep(MT_RXD0_PKT_TYPE, MT_RX_PKT_NORMAL);
    uint32_t rdw1 = mt_field_prep(MT_RXD1_NORMAL_WLAN_IDX, 3u) |
                    MT_RXD1_NORMAL_GROUP_2 |
                    MT_RXD1_NORMAL_GROUP_3 |
                    mt_field_prep(MT_RXD1_NORMAL_SEC_MODE, 4u); /* AES-CCMP */
    uint32_t rdw2 = mt_field_prep(MT_RXD2_NORMAL_BSSID, 1u) |
                    MT_RXD2_NORMAL_HDR_TRANS |
                    mt_field_prep(MT_RXD2_NORMAL_HDR_OFFSET, 1u) | /* 2 bytes pad */
                    mt_field_prep(MT_RXD2_NORMAL_TID, 2u);
    uint32_t rdw3 = mt_field_prep(MT_RXD3_NORMAL_CH_FREQ, 36u);

    mt_put_le32(rxd_buf + 0u, rdw0);
    mt_put_le32(rxd_buf + 4u, rdw1);
    mt_put_le32(rxd_buf + 8u, rdw2);
    mt_put_le32(rxd_buf + 12u, rdw3);

    /* Group 2 timestamp at offset 24 */
    mt_put_le32(rxd_buf + 24u, 0x12345678u);
    /* Group 3 P-RXV DW1 at offset 36: RCPI0=120 (-50 dBm), RCPI1=110 (-55 dBm) */
    uint32_t rxv1 = mt_field_prep(MT_PRXV_RCPI0, 120u) | mt_field_prep(MT_PRXV_RCPI1, 110u);
    mt_put_le32(rxd_buf + 36u, rxv1);

    mt7921u_rxd_info_t rinfo;
    assert(mt7921u_parse_rxd(rxd_buf, sizeof(rxd_buf), &rinfo) == MT_OK);
    assert(rinfo.pkt_type == MT_RX_PKT_NORMAL);
    assert(rinfo.wlan_idx == 3u);
    assert(rinfo.bssid_idx == 1u);
    assert(rinfo.tid == 2u);
    assert(rinfo.channel_num == 36u);
    assert(rinfo.hdr_translated_8023 == true);
    assert(rinfo.decrypted == true);
    assert(rinfo.timestamp_us == 0x12345678u);
    assert(rinfo.has_rssi == true);
    assert(rinfo.chain_rssi_dbm[0] == -50);
    assert(rinfo.chain_rssi_dbm[1] == -55);
    assert(rinfo.payload_offset == 42u);
    assert(rinfo.payload_len == 20u);

    /* Every truncation of the descriptor is rejected or stays inside the buffer (ASan checks). */
    for (size_t n = 0u; n < sizeof(rxd_buf); n++) {
        uint8_t *cut = (uint8_t *)malloc(n + 1u);
        assert(cut != NULL);
        memcpy(cut, rxd_buf, n);
        assert(mt7921u_parse_rxd(cut, n, &rinfo) != MT_OK);
        free(cut);
    }
}

static uint8_t *load_file_bytes(const char *path, size_t *out_len)
{
    FILE *fp = fopen(path, "rb");
    if (fp == NULL) {
        return NULL;
    }
    if (fseek(fp, 0, SEEK_END) != 0) {
        fclose(fp);
        return NULL;
    }
    long sz = ftell(fp);
    if (sz <= 0) {
        fclose(fp);
        return NULL;
    }
    rewind(fp);

    uint8_t *buf = (uint8_t *)malloc((size_t)sz);
    if (buf == NULL) {
        fclose(fp);
        return NULL;
    }
    size_t n = fread(buf, 1u, (size_t)sz, fp);
    fclose(fp);
    if (n != (size_t)sz) {
        free(buf);
        return NULL;
    }
    *out_len = n;
    return buf;
}

static void verify_real_firmware_images(const char *patch_path, const char *ram_path)
{
    size_t patch_len = 0;
    uint8_t *patch_buf = load_file_bytes(patch_path, &patch_len);
    assert(patch_buf != NULL);

    mt7921u_patch_image_t patch;
    assert(mt7921u_patch_parse(patch_buf, patch_len, &patch) == MT_OK);
    assert(patch.region_count > 0u);
    printf("Verified real ROM patch: platform=%.4s build=%.16s hw_sw=0x%08x regions=%u\n",
           patch.platform, patch.build_date, patch.hw_sw_ver, patch.region_count);
    for (uint32_t i = 0; i < patch.region_count; i++) {
        printf("  patch region[%u]: addr=0x%08x offs=0x%x len=%u dl_mode=0x%08x patch_start=%d\n",
               i, patch.regions[i].target_addr, patch.regions[i].data_offset,
               patch.regions[i].data_len, patch.regions[i].dl_mode,
               patch.regions[i].use_patch_start_cmd ? 1 : 0);
    }
    free(patch_buf);

    size_t ram_len = 0;
    uint8_t *ram_buf = load_file_bytes(ram_path, &ram_len);
    assert(ram_buf != NULL);

    mt7921u_ram_fw_image_t ram;
    assert(mt7921u_ram_fw_parse(ram_buf, ram_len, &ram) == MT_OK);
    assert(ram.region_count > 0u);
    printf("Verified real RAM fw: chip=0x%02x eco=0x%02x ver=%.10s build=%.15s regions=%u start_opt=0x%x override=0x%08x\n",
           ram.chip_id, ram.eco_code, ram.fw_ver, ram.build_date,
           ram.region_count, ram.start_option, ram.start_override_addr);
    for (uint32_t i = 0; i < ram.region_count; i++) {
        printf("  ram region[%u]: addr=0x%08x offs=0x%x len=%u dl_mode=0x%08x skip=%d patch_start=%d\n",
               i, ram.regions[i].target_addr, ram.regions[i].data_offset,
               ram.regions[i].data_len, ram.regions[i].dl_mode,
               ram.regions[i].skip_download ? 1 : 0,
               ram.regions[i].use_patch_start_cmd ? 1 : 0);
    }
    free(ram_buf);
}

int main(int argc, char **argv)
{
    test_usb_device_lookup_and_ctrl_reqs();
    test_usb_bulk_framing();
    test_patch_and_ram_firmware_parsers();
    test_mcu_framing_and_nic_capab();
    test_txd_and_rxd_descriptors();

    if (argc == 3) {
        verify_real_firmware_images(argv[1], argv[2]);
    }

    printf("All MT7921U Phase 1 hardware protocol core tests PASSED.\n");
    return 0;
}
