/*
 * SPDX-License-Identifier: BSD-3-Clause
 * Connac2 (MT7921U) ROM patch and RAM firmware binary format parsers.
 */

#ifndef MT7921U_FW_FORMAT_H
#define MT7921U_FW_FORMAT_H

#include "types.h"

/* RAM firmware feature flags */
#define MT_FW_FEATURE_SET_ENCRYPT         MT_BIT(0)
#define MT_FW_FEATURE_SET_KEY_IDX         MT_GENMASK(2, 1)
#define MT_FW_FEATURE_ENCRY_MODE          MT_BIT(4)
#define MT_FW_FEATURE_OVERRIDE_ADDR       MT_BIT(5)
#define MT_FW_FEATURE_NON_DL              MT_BIT(6)

/* MCU download mode bits */
#define MT_DL_MODE_ENCRYPT                MT_BIT(0)
#define MT_DL_MODE_KEY_IDX                MT_GENMASK(2, 1)
#define MT_DL_MODE_RESET_SEC_IV           MT_BIT(3)
#define MT_DL_MODE_WORKING_PDA_CR4        MT_BIT(4)
#define MT_DL_MODE_VALID_RAM_ENTRY        MT_BIT(5)
#define MT_DL_CONFIG_ENCRY_MODE_SEL       MT_BIT(6)
#define MT_DL_MODE_NEED_RSP               MT_BIT(31)

/* Firmware start option flags */
#define MT_FW_START_OVERRIDE              MT_BIT(0)
#define MT_FW_START_WORKING_PDA_CR4       MT_BIT(2)

/* ROM patch section constants */
#define MT_PATCH_SEC_NOT_SUPPORT          0xffffffffu
#define MT_PATCH_SEC_TYPE_MASK            MT_GENMASK(15, 0)
#define MT_PATCH_SEC_TYPE_INFO            0x0002u

#define MT_PATCH_SEC_ENC_TYPE_MASK        MT_GENMASK(31, 24)
#define MT_PATCH_SEC_ENC_TYPE_PLAIN       0x00u
#define MT_PATCH_SEC_ENC_TYPE_AES         0x01u
#define MT_PATCH_SEC_ENC_TYPE_SCRAMBLE    0x02u
#define MT_PATCH_SEC_ENC_AES_KEY_MASK     MT_GENMASK(7, 0)

/* Special download addresses that use MCU_CMD_PATCH_START_REQ on Connac2 */
#define MT_CONNAC2_PATCH_ADDR_1           0x00200000u
#define MT_CONNAC2_PATCH_ADDR_2           0x00900000u

#define MT7921U_MAX_FW_REGIONS            16u

MT7921U_PACKED_BEGIN

/* Big-endian ROM patch file header (96 bytes) */
typedef struct mt7921u_patch_hdr_raw {
    char build_date[16];
    char platform[4];
    uint8_t hw_sw_ver_be[4];
    uint8_t patch_ver_be[4];
    uint8_t checksum_be[2];
    uint8_t rsv[2];
    struct {
        uint8_t patch_ver_be[4];
        uint8_t subsys_be[4];
        uint8_t feature_be[4];
        uint8_t n_region_be[4];
        uint8_t crc_be[4];
        uint8_t rsv[44];
    } desc;
} mt7921u_patch_hdr_raw_t;

/* Big-endian ROM patch section entry (64 bytes) */
typedef struct mt7921u_patch_sec_raw {
    uint8_t type_be[4];
    uint8_t offs_be[4];
    uint8_t size_be[4];
    uint8_t addr_be[4];
    uint8_t len_be[4];
    uint8_t sec_key_idx_be[4];
    uint8_t align_len_be[4];
    uint8_t rsv[36];
} mt7921u_patch_sec_raw_t;

/* Little-endian RAM firmware trailer at end of file (36 bytes) */
typedef struct mt7921u_fw_trailer_raw {
    uint8_t chip_id;
    uint8_t eco_code;
    uint8_t n_region;
    uint8_t format_ver;
    uint8_t format_flag;
    uint8_t rsv[2];
    char fw_ver[10];
    char build_date[15];
    uint8_t crc_le[4];
} mt7921u_fw_trailer_raw_t;

/* Little-endian RAM firmware region descriptor preceding trailer (40 bytes) */
typedef struct mt7921u_fw_region_raw {
    uint8_t decomp_crc_le[4];
    uint8_t decomp_len_le[4];
    uint8_t decomp_blk_sz_le[4];
    uint8_t rsv[4];
    uint8_t addr_le[4];
    uint8_t len_le[4];
    uint8_t feature_set;
    uint8_t type;
    uint8_t rsv1[14];
} mt7921u_fw_region_raw_t;

MT7921U_PACKED_END

MT7921U_STATIC_ASSERT(sizeof(mt7921u_patch_hdr_raw_t) == 96, "patch header must be 96 bytes");
MT7921U_STATIC_ASSERT(sizeof(mt7921u_patch_sec_raw_t) == 64, "patch section must be 64 bytes");
MT7921U_STATIC_ASSERT(sizeof(mt7921u_fw_trailer_raw_t) == 36, "fw trailer must be 36 bytes");
MT7921U_STATIC_ASSERT(sizeof(mt7921u_fw_region_raw_t) == 40, "fw region must be 40 bytes");

typedef struct mt7921u_fw_dl_region {
    uint32_t target_addr;
    uint32_t data_offset;
    uint32_t data_len;
    uint32_t dl_mode;
    bool use_patch_start_cmd;
    bool skip_download;
    bool is_override_addr;
} mt7921u_fw_dl_region_t;

typedef struct mt7921u_patch_image {
    char build_date[17];
    char platform[5];
    uint32_t hw_sw_ver;
    uint32_t patch_ver;
    uint32_t region_count;
    mt7921u_fw_dl_region_t regions[MT7921U_MAX_FW_REGIONS];
} mt7921u_patch_image_t;

typedef struct mt7921u_ram_fw_image {
    uint8_t chip_id;
    uint8_t eco_code;
    char fw_ver[11];
    char build_date[16];
    uint32_t crc;
    uint32_t region_count;
    uint32_t start_override_addr;
    uint32_t start_option;
    mt7921u_fw_dl_region_t regions[MT7921U_MAX_FW_REGIONS];
} mt7921u_ram_fw_image_t;

/* Compute Connac2 download mode flags for patch section security info. */
uint32_t mt7921u_patch_calc_dl_mode(uint32_t sec_info);

/* Compute Connac2 download mode flags for RAM firmware region feature_set. */
uint32_t mt7921u_ram_calc_dl_mode(uint8_t feature_set, bool is_wa);

/* Determine whether `target_addr` requires MCU_CMD_PATCH_START_REQ vs TARGET_ADDRESS_LEN_REQ. */
bool mt7921u_addr_uses_patch_start(uint32_t target_addr);

/* Validate and parse a Connac2 ROM patch image buffer. */
mt_status_t mt7921u_patch_parse(
    const uint8_t *image,
    size_t image_len,
    mt7921u_patch_image_t *out_patch
);

/* Validate and parse a Connac2 RAM firmware image buffer. */
mt_status_t mt7921u_ram_fw_parse(
    const uint8_t *image,
    size_t image_len,
    mt7921u_ram_fw_image_t *out_fw
);

#endif /* MT7921U_FW_FORMAT_H */
