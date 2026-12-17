/*
 * SPDX-License-Identifier: BSD-3-Clause
 * Strict bounds-checked Connac2 ROM patch and RAM firmware parsers for MT7921U.
 */

#include "mt7921u/fw_format.h"

#include <string.h>

uint32_t mt7921u_patch_calc_dl_mode(uint32_t sec_info)
{
    uint32_t mode = MT_DL_MODE_NEED_RSP;

    if (sec_info == MT_PATCH_SEC_NOT_SUPPORT) {
        return mode;
    }

    uint32_t enc_type = mt_field_get(MT_PATCH_SEC_ENC_TYPE_MASK, sec_info);
    switch (enc_type) {
    case MT_PATCH_SEC_ENC_TYPE_PLAIN:
        break;
    case MT_PATCH_SEC_ENC_TYPE_AES:
        mode |= MT_DL_MODE_ENCRYPT;
        mode |= mt_field_prep(MT_DL_MODE_KEY_IDX, sec_info & MT_PATCH_SEC_ENC_AES_KEY_MASK);
        mode |= MT_DL_MODE_RESET_SEC_IV;
        break;
    case MT_PATCH_SEC_ENC_TYPE_SCRAMBLE:
        mode |= MT_DL_MODE_ENCRYPT;
        mode |= MT_DL_CONFIG_ENCRY_MODE_SEL;
        mode |= MT_DL_MODE_RESET_SEC_IV;
        break;
    default:
        break;
    }

    return mode;
}

uint32_t mt7921u_ram_calc_dl_mode(uint8_t feature_set, bool is_wa)
{
    uint32_t mode = MT_DL_MODE_NEED_RSP;

    if ((feature_set & MT_FW_FEATURE_SET_ENCRYPT) != 0u) {
        mode |= MT_DL_MODE_ENCRYPT | MT_DL_MODE_RESET_SEC_IV;
    }
    if ((feature_set & MT_FW_FEATURE_ENCRY_MODE) != 0u) {
        mode |= MT_DL_CONFIG_ENCRY_MODE_SEL;
    }
    mode |= mt_field_prep(MT_DL_MODE_KEY_IDX, mt_field_get(MT_FW_FEATURE_SET_KEY_IDX, feature_set));
    if (is_wa) {
        mode |= MT_DL_MODE_WORKING_PDA_CR4;
    }

    return mode;
}

bool mt7921u_addr_uses_patch_start(uint32_t target_addr)
{
    return (target_addr == MT_CONNAC2_PATCH_ADDR_1) || (target_addr == MT_CONNAC2_PATCH_ADDR_2);
}

mt_status_t mt7921u_patch_parse(
    const uint8_t *image,
    size_t image_len,
    mt7921u_patch_image_t *out_patch
)
{
    if (image == NULL || out_patch == NULL) {
        return MT_ERR_INVALID_ARG;
    }
    if (image_len < sizeof(mt7921u_patch_hdr_raw_t)) {
        return MT_ERR_BAD_FORMAT;
    }

    memset(out_patch, 0, sizeof(*out_patch));

    const mt7921u_patch_hdr_raw_t *hdr = (const mt7921u_patch_hdr_raw_t *)image;
    uint32_t n_region = mt_get_be32(hdr->desc.n_region_be);
    if (n_region == 0u || n_region > MT7921U_MAX_FW_REGIONS) {
        return MT_ERR_BAD_FORMAT;
    }

    size_t avail_after_hdr = image_len - sizeof(mt7921u_patch_hdr_raw_t);
    if ((size_t)n_region > avail_after_hdr / sizeof(mt7921u_patch_sec_raw_t)) {
        return MT_ERR_BAD_FORMAT;
    }

    memcpy(out_patch->build_date, hdr->build_date, 16u);
    out_patch->build_date[16] = '\0';
    memcpy(out_patch->platform, hdr->platform, 4u);
    out_patch->platform[4] = '\0';
    out_patch->hw_sw_ver = mt_get_be32(hdr->hw_sw_ver_be);
    out_patch->patch_ver = mt_get_be32(hdr->patch_ver_be);
    out_patch->region_count = n_region;

    const mt7921u_patch_sec_raw_t *secs =
        (const mt7921u_patch_sec_raw_t *)(image + sizeof(mt7921u_patch_hdr_raw_t));

    for (uint32_t i = 0; i < n_region; i++) {
        uint32_t sec_type = mt_get_be32(secs[i].type_be) & MT_PATCH_SEC_TYPE_MASK;
        if (sec_type != MT_PATCH_SEC_TYPE_INFO) {
            return MT_ERR_BAD_FORMAT;
        }

        uint32_t offs = mt_get_be32(secs[i].offs_be);
        uint32_t addr = mt_get_be32(secs[i].addr_be);
        uint32_t len = mt_get_be32(secs[i].len_be);
        uint32_t sec_key_idx = mt_get_be32(secs[i].sec_key_idx_be);

        if ((size_t)offs > image_len || (size_t)len > image_len - (size_t)offs) {
            return MT_ERR_BAD_FORMAT;
        }

        mt7921u_fw_dl_region_t *r = &out_patch->regions[i];
        r->target_addr = addr;
        r->data_offset = offs;
        r->data_len = len;
        r->dl_mode = mt7921u_patch_calc_dl_mode(sec_key_idx);
        r->use_patch_start_cmd = mt7921u_addr_uses_patch_start(addr);
        r->skip_download = false;
        r->is_override_addr = false;
    }

    return MT_OK;
}

mt_status_t mt7921u_ram_fw_parse(
    const uint8_t *image,
    size_t image_len,
    mt7921u_ram_fw_image_t *out_fw
)
{
    if (image == NULL || out_fw == NULL) {
        return MT_ERR_INVALID_ARG;
    }
    if (image_len < sizeof(mt7921u_fw_trailer_raw_t)) {
        return MT_ERR_BAD_FORMAT;
    }

    memset(out_fw, 0, sizeof(*out_fw));

    size_t avail = image_len - sizeof(mt7921u_fw_trailer_raw_t);
    const mt7921u_fw_trailer_raw_t *hdr = (const mt7921u_fw_trailer_raw_t *)(image + avail);

    uint32_t n_region = hdr->n_region;
    if (n_region == 0u || n_region > MT7921U_MAX_FW_REGIONS) {
        return MT_ERR_BAD_FORMAT;
    }
    if ((size_t)n_region > avail / sizeof(mt7921u_fw_region_raw_t)) {
        return MT_ERR_BAD_FORMAT;
    }

    avail -= (size_t)n_region * sizeof(mt7921u_fw_region_raw_t);
    const mt7921u_fw_region_raw_t *regs = (const mt7921u_fw_region_raw_t *)(image + avail);

    out_fw->chip_id = hdr->chip_id;
    out_fw->eco_code = hdr->eco_code;
    memcpy(out_fw->fw_ver, hdr->fw_ver, 10u);
    out_fw->fw_ver[10] = '\0';
    memcpy(out_fw->build_date, hdr->build_date, 15u);
    out_fw->build_date[15] = '\0';
    out_fw->crc = mt_get_le32(hdr->crc_le);
    out_fw->region_count = n_region;

    size_t data_offset = 0u;
    uint32_t override_addr = 0u;

    for (uint32_t i = 0; i < n_region; i++) {
        uint32_t r_len = mt_get_le32(regs[i].len_le);
        uint32_t r_addr = mt_get_le32(regs[i].addr_le);
        uint8_t fset = regs[i].feature_set;

        if ((size_t)r_len > avail - data_offset) {
            return MT_ERR_BAD_FORMAT;
        }

        mt7921u_fw_dl_region_t *r = &out_fw->regions[i];
        r->target_addr = r_addr;
        r->data_offset = (uint32_t)data_offset;
        r->data_len = r_len;
        r->dl_mode = mt7921u_ram_calc_dl_mode(fset, false);
        r->use_patch_start_cmd = mt7921u_addr_uses_patch_start(r_addr);
        r->skip_download = ((fset & MT_FW_FEATURE_NON_DL) != 0u);
        r->is_override_addr = ((fset & MT_FW_FEATURE_OVERRIDE_ADDR) != 0u);

        if (!r->skip_download && r->is_override_addr) {
            override_addr = r_addr;
        }

        data_offset += r_len;
    }

    out_fw->start_override_addr = override_addr;
    out_fw->start_option = (override_addr != 0u) ? MT_FW_START_OVERRIDE : 0u;
    return MT_OK;
}
