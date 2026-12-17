/*
 * SPDX-License-Identifier: BSD-3-Clause
 * MT7921U hardware bring-up, WFSYS reset, UDMA/WFDMA0/DMASHDL init, and firmware loading.
 */

#include "driver.h"

static VOID
Mt7921uSleepMs(
    _In_ ULONG Milliseconds
)
{
    LARGE_INTEGER interval;
    interval.QuadPart = -((LONGLONG)Milliseconds * 10000LL);
    KeDelayExecutionThread(KernelMode, FALSE, &interval);
}

static NTSTATUS
Mt7921uPollReg32(
    _In_ PMT7921U_DEVICE_CONTEXT DevCtx,
    _In_ uint32_t Addr,
    _In_ uint32_t Mask,
    _In_ uint32_t Expected,
    _In_ ULONG TimeoutMs,
    _In_ ULONG StepMs
)
{
    ULONG elapsed = 0;

    while (elapsed <= TimeoutMs) {
        uint32_t val = 0;
        NTSTATUS status = Mt7921uUsbReadReg32(DevCtx, Addr, &val);
        if (!NT_SUCCESS(status)) {
            return status;
        }
        if ((val & Mask) == Expected) {
            return STATUS_SUCCESS;
        }
        Mt7921uSleepMs(StepMs);
        elapsed += StepMs;
    }

    return STATUS_IO_TIMEOUT;
}

static NTSTATUS
Mt7921uLoadFileFromDisk(
    _In_ PCWSTR FullPath,
    _Outptr_result_bytebuffer_(*OutSize) uint8_t **OutData,
    _Out_ size_t *OutSize
)
{
    UNICODE_STRING fileName;
    OBJECT_ATTRIBUTES objAttr;
    IO_STATUS_BLOCK ioStatus;
    FILE_STANDARD_INFORMATION fileInfo;
    HANDLE fileHandle = NULL;
    uint8_t *buf = NULL;
    NTSTATUS status;

    *OutData = NULL;
    *OutSize = 0;

    RtlInitUnicodeString(&fileName, FullPath);
    InitializeObjectAttributes(&objAttr, &fileName, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);

    status = ZwCreateFile(
        &fileHandle,
        GENERIC_READ | SYNCHRONIZE,
        &objAttr,
        &ioStatus,
        NULL,
        FILE_ATTRIBUTE_NORMAL,
        FILE_SHARE_READ,
        FILE_OPEN,
        FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE,
        NULL,
        0
    );
    if (!NT_SUCCESS(status)) {
        return status;
    }

    status = ZwQueryInformationFile(
        fileHandle,
        &ioStatus,
        &fileInfo,
        sizeof(fileInfo),
        FileStandardInformation
    );
    if (!NT_SUCCESS(status) || fileInfo.EndOfFile.QuadPart <= 0 || fileInfo.EndOfFile.QuadPart > (8LL * 1024 * 1024)) {
        ZwClose(fileHandle);
        return NT_SUCCESS(status) ? STATUS_INVALID_IMAGE_FORMAT : status;
    }

    size_t fileSize = (size_t)fileInfo.EndOfFile.QuadPart;
    buf = (uint8_t *)ExAllocatePool2(POOL_FLAG_NON_PAGED, fileSize, MT7921U_POOL_TAG);
    if (buf == NULL) {
        ZwClose(fileHandle);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    LARGE_INTEGER offset;
    offset.QuadPart = 0;
    status = ZwReadFile(
        fileHandle,
        NULL,
        NULL,
        NULL,
        &ioStatus,
        buf,
        (ULONG)fileSize,
        &offset,
        NULL
    );

    ZwClose(fileHandle);

    if (!NT_SUCCESS(status) || ioStatus.Information != fileSize) {
        ExFreePoolWithTag(buf, MT7921U_POOL_TAG);
        return NT_SUCCESS(status) ? STATUS_END_OF_FILE : status;
    }

    *OutData = buf;
    *OutSize = fileSize;
    return STATUS_SUCCESS;
}

_Use_decl_annotations_
NTSTATUS
Mt7921uWfsysReset(
    PMT7921U_DEVICE_CONTEXT DevCtx
)
{
    uint32_t val = 0;
    NTSTATUS status;

    /* Flush UDMA RX and wait for UDMA TX/RX idle */
    (void)Mt7921uUsbRmwReg32(DevCtx, MT_UDMA_WLCFG_0, 0, MT_WL_RX_FLUSH);
    (void)Mt7921uPollReg32(DevCtx, MT_UDMA_WLCFG_0, MT_WL_RX_BUSY | MT_WL_TX_BUSY, 0, 1000, 10);

    /* Clear SSUSB endpoint reset opt */
    status = Mt7921uUsbUhwReadReg32(DevCtx, MT_SSUSB_EPCTL_CSR_EP_RST_OPT, &val);
    if (NT_SUCCESS(status)) {
        val &= ~MT_SSUSB_EP_RST_ALL_MASK;
        (void)Mt7921uUsbUhwWriteReg32(DevCtx, MT_SSUSB_EPCTL_CSR_EP_RST_OPT, val);
    }

    /* Pulse CBTOP WFSYS reset */
    status = Mt7921uUsbUhwReadReg32(DevCtx, MT_CBTOP_RGU_WF_SUBSYS_RST, &val);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    val |= MT_CBTOP_RGU_WF_SUBSYS_RST_WF_WHOLE_PATH;
    status = Mt7921uUsbUhwWriteReg32(DevCtx, MT_CBTOP_RGU_WF_SUBSYS_RST, val);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    Mt7921uSleepMs(1);

    status = Mt7921uUsbUhwReadReg32(DevCtx, MT_CBTOP_RGU_WF_SUBSYS_RST, &val);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    val &= ~MT_CBTOP_RGU_WF_SUBSYS_RST_WF_WHOLE_PATH;
    status = Mt7921uUsbUhwWriteReg32(DevCtx, MT_CBTOP_RGU_WF_SUBSYS_RST, val);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    (void)Mt7921uUsbUhwWriteReg32(DevCtx, MT_UDMA_CONN_INFRA_STATUS_SEL, 0);

    for (int i = 0; i < 10; i++) {
        status = Mt7921uUsbUhwReadReg32(DevCtx, MT_UDMA_CONN_INFRA_STATUS, &val);
        if (NT_SUCCESS(status) && (val & MT_UDMA_CONN_WFSYS_INIT_DONE)) {
            return STATUS_SUCCESS;
        }
        Mt7921uSleepMs(100);
    }

    return STATUS_IO_TIMEOUT;
}

_Use_decl_annotations_
NTSTATUS
Mt7921uDmaInit(
    PMT7921U_DEVICE_CONTEXT DevCtx,
    BOOLEAN Resume
)
{
    NTSTATUS status;

    /* Configure WFDMA0 TX ring prefetch windows */
    for (size_t i = 0; i < MT_ARRAY_SIZE(MT7921U_TX_RING_PREFETCH_TABLE); i++) {
        const mt7921u_dma_prefetch_entry_t *e = &MT7921U_TX_RING_PREFETCH_TABLE[i];
        uint32_t setVal = mt_field_prep(MT_WPDMA0_MAX_CNT_MASK, e->max_cnt) |
                          mt_field_prep(MT_WPDMA0_BASE_PTR_MASK, e->base_ptr);
        status = Mt7921uUsbRmwReg32(
            DevCtx,
            MT_UWFDMA0_TX_RING_EXT_CTRL(e->ring_idx),
            MT_WPDMA0_MAX_CNT_MASK | MT_WPDMA0_BASE_PTR_MASK,
            setVal
        );
        if (!NT_SUCCESS(status)) {
            return status;
        }
    }

    /* Enable WFDMA0 TX/RX DMA and FW download DMASHDL bypass */
    status = Mt7921uUsbRmwReg32(
        DevCtx,
        MT_UWFDMA0_GLO_CFG,
        MT_WFDMA0_GLO_CFG_OMIT_RX_INFO,
        MT_WFDMA0_GLO_CFG_OMIT_TX_INFO |
        MT_WFDMA0_GLO_CFG_OMIT_RX_INFO_PFET2 |
        MT_WFDMA0_GLO_CFG_FW_DWLD_BYPASS_DMASHDL |
        MT_WFDMA0_GLO_CFG_TX_DMA_EN |
        MT_WFDMA0_GLO_CFG_RX_DMA_EN
    );
    if (!NT_SUCCESS(status)) {
        return status;
    }

    /* Configure DMASHDL quotas and queue mappings */
    (void)Mt7921uUsbRmwReg32(DevCtx, MT_DMASHDL_REFILL, MT_DMASHDL_REFILL_MASK, MT_DMASHDL_REFILL_DEFAULT);
    (void)Mt7921uUsbRmwReg32(DevCtx, MT_DMASHDL_PAGE, MT_DMASHDL_GROUP_SEQ_ORDER, 0);
    (void)Mt7921uUsbRmwReg32(
        DevCtx,
        MT_DMASHDL_PKT_MAX_SIZE,
        MT_DMASHDL_PKT_MAX_SIZE_PLE | MT_DMASHDL_PKT_MAX_SIZE_PSE,
        mt_field_prep(MT_DMASHDL_PKT_MAX_SIZE_PLE, 1u) |
        mt_field_prep(MT_DMASHDL_PKT_MAX_SIZE_PSE, 0u)
    );

    for (uint32_t g = 0; g < 5u; g++) {
        uint32_t quota = mt_field_prep(MT_DMASHDL_GROUP_QUOTA_MIN, 0x3u) |
                         mt_field_prep(MT_DMASHDL_GROUP_QUOTA_MAX, 0xfffu);
        (void)Mt7921uUsbWriteReg32(DevCtx, MT_DMASHDL_GROUP_QUOTA(g), quota);
    }
    for (uint32_t g = 5u; g < 16u; g++) {
        (void)Mt7921uUsbWriteReg32(DevCtx, MT_DMASHDL_GROUP_QUOTA(g), 0u);
    }

    (void)Mt7921uUsbWriteReg32(DevCtx, MT_DMASHDL_Q_MAP(0), 0x32013201u);
    (void)Mt7921uUsbWriteReg32(DevCtx, MT_DMASHDL_Q_MAP(1), 0x32013201u);
    (void)Mt7921uUsbWriteReg32(DevCtx, MT_DMASHDL_Q_MAP(2), 0x55555444u);
    (void)Mt7921uUsbWriteReg32(DevCtx, MT_DMASHDL_Q_MAP(3), 0x55555444u);
    (void)Mt7921uUsbWriteReg32(DevCtx, MT_DMASHDL_SCHED_SET(0), 0x76540132u);
    (void)Mt7921uUsbWriteReg32(DevCtx, MT_DMASHDL_SCHED_SET(1), 0xfedcba98u);
    (void)Mt7921uUsbRmwReg32(DevCtx, MT_WFDMA_DUMMY_CR, 0, MT_WFDMA_NEED_REINIT);

    /* Configure UDMA WL TX/RX */
    (void)Mt7921uUsbRmwReg32(DevCtx, MT_UDMA_WLCFG_0, MT_WL_RX_FLUSH, 0);
    (void)Mt7921uUsbRmwReg32(
        DevCtx,
        MT_UDMA_WLCFG_0,
        MT_WL_RX_AGG_TO | MT_WL_RX_AGG_LMT,
        MT_WL_RX_EN | MT_WL_TX_EN | MT_WL_RX_MPSZ_PAD0 | MT_TICK_1US_EN | MT_WL_TX_TMOUT_FUNC_EN
    );
    (void)Mt7921uUsbRmwReg32(
        DevCtx,
        MT_UDMA_WLCFG_1,
        MT_WL_TX_TMOUT_LMT | MT_WL_RX_AGG_PKT_LMT,
        mt_field_prep(MT_WL_TX_TMOUT_LMT, MT792X_USB_TX_TIMEOUT_LIMIT)
    );

    if (Resume) {
        return STATUS_SUCCESS;
    }

    /* Route MCU RX events to EP4 */
    status = Mt7921uPollReg32(DevCtx, MT_UWFDMA0_GLO_CFG, MT_WFDMA0_GLO_CFG_RX_DMA_BUSY, 0, 1000, 1);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    (void)Mt7921uUsbRmwReg32(DevCtx, MT_UWFDMA0_GLO_CFG, MT_WFDMA0_GLO_CFG_RX_DMA_EN, 0);
    (void)Mt7921uUsbRmwReg32(DevCtx, MT_WFDMA_HOST_CONFIG, 0, MT_WFDMA_HOST_CONFIG_USB_RXEVT_EP4_EN);
    (void)Mt7921uUsbRmwReg32(DevCtx, MT_UWFDMA0_GLO_CFG, 0, MT_WFDMA0_GLO_CFG_RX_DMA_EN);

    uint32_t epRst = 0;
    if (NT_SUCCESS(Mt7921uUsbUhwReadReg32(DevCtx, MT_SSUSB_EPCTL_CSR_EP_RST_OPT, &epRst))) {
        epRst &= ~MT_SSUSB_EP_RST_ALL_MASK;
        (void)Mt7921uUsbUhwWriteReg32(DevCtx, MT_SSUSB_EPCTL_CSR_EP_RST_OPT, epRst);
    }

    return STATUS_SUCCESS;
}

static NTSTATUS
Mt7921uStreamFwRegion(
    _In_ PMT7921U_DEVICE_CONTEXT DevCtx,
    _In_ const uint8_t *Data,
    _In_ size_t TotalLen
)
{
    size_t sent = 0;
    size_t txCap = mt7921u_usb_calc_bulk_tx_size(MT_USB_FWDL_CHUNK_MAX);
    uint8_t *txBuf = (uint8_t *)ExAllocatePool2(POOL_FLAG_NON_PAGED, txCap, MT7921U_POOL_TAG);
    if (txBuf == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    NTSTATUS status = STATUS_SUCCESS;
    while (sent < TotalLen) {
        size_t chunk = TotalLen - sent;
        size_t wrappedLen = 0;
        if (chunk > MT_USB_FWDL_CHUNK_MAX) {
            chunk = MT_USB_FWDL_CHUNK_MAX;
        }

        if (mt7921u_usb_wrap_bulk_tx(Data + sent, chunk, txBuf, txCap, &wrappedLen) != MT_OK) {
            status = STATUS_INVALID_PARAMETER;
            break;
        }

        /* FW_SCATTER streams over MT_EP_OUT_AC_BE on MT7921U */
        status = Mt7921uUsbSendBulkSync(DevCtx, MT_EP_OUT_AC_BE, txBuf, wrappedLen);
        if (!NT_SUCCESS(status)) {
            break;
        }
        sent += chunk;
    }

    ExFreePoolWithTag(txBuf, MT7921U_POOL_TAG);
    return status;
}

_Use_decl_annotations_
NTSTATUS
Mt7921uLoadFirmwareAndBoot(
    PMT7921U_DEVICE_CONTEXT DevCtx
)
{
    uint8_t *patchRaw = NULL;
    size_t patchLen = 0;
    uint8_t *ramRaw = NULL;
    size_t ramLen = 0;
    mt7921u_patch_image_t patchImg;
    mt7921u_ram_fw_image_t ramImg;
    uint8_t respBuf[256];
    size_t respLen = 0;
    NTSTATUS status;

    /* Load ROM patch & RAM firmware images from disk */
    status = Mt7921uLoadFileFromDisk(
        MT7921U_FW_DIR_PREFIX L"WIFI_MT7961_patch_mcu_1_2_hdr.bin",
        &patchRaw,
        &patchLen
    );
    if (!NT_SUCCESS(status)) {
        KdPrintEx((DPFLTR_IHVNETWORK_ID, DPFLTR_ERROR_LEVEL,
            "mt7921u: Missing ROM patch binary (0x%08X)\n", status));
        return status;
    }

    status = Mt7921uLoadFileFromDisk(
        MT7921U_FW_DIR_PREFIX L"WIFI_RAM_CODE_MT7961_1.bin",
        &ramRaw,
        &ramLen
    );
    if (!NT_SUCCESS(status)) {
        ExFreePoolWithTag(patchRaw, MT7921U_POOL_TAG);
        KdPrintEx((DPFLTR_IHVNETWORK_ID, DPFLTR_ERROR_LEVEL,
            "mt7921u: Missing RAM firmware binary (0x%08X)\n", status));
        return status;
    }

    if (mt7921u_patch_parse(patchRaw, patchLen, &patchImg) != MT_OK ||
        mt7921u_ram_fw_parse(ramRaw, ramLen, &ramImg) != MT_OK) {
        status = STATUS_INVALID_IMAGE_FORMAT;
        goto cleanup;
    }

    (void)Mt7921uUsbRmwReg32(DevCtx, MT_UDMA_TX_QSEL, 0, MT_FW_DL_EN);

    /* 1. Acquire patch semaphore */
    uint8_t semReq[4];
    mt_put_le32(semReq, MT_PATCH_SEM_GET);
    status = Mt7921uUsbSendMcuCmdSync(
        DevCtx,
        MT_MCU_CMD(MT_MCU_CMD_PATCH_SEM_CONTROL),
        semReq,
        sizeof(semReq),
        TRUE,
        respBuf,
        sizeof(respBuf),
        &respLen
    );
    if (!NT_SUCCESS(status)) {
        goto cleanup_dl;
    }

    mt7921u_mcu_resp_view_t semView;
    if (mt7921u_mcu_parse_rxd(MT_MCU_CMD(MT_MCU_CMD_PATCH_SEM_CONTROL), respBuf, respLen, 0, &semView) == MT_OK &&
        semView.payload_len >= 1u &&
        semView.payload[0] == MT_PATCH_NOT_DL_SEM_SUCCESS) {
        /* 2. Upload ROM patch regions */
        for (uint32_t i = 0; i < patchImg.region_count; i++) {
            const mt7921u_fw_dl_region_t *r = &patchImg.regions[i];
            uint8_t dlReq[12];
            mt_put_le32(dlReq + 0, r->target_addr);
            mt_put_le32(dlReq + 4, r->data_len);
            mt_put_le32(dlReq + 8, r->dl_mode);

            uint32_t initCmd = r->use_patch_start_cmd
                ? MT_MCU_CMD(MT_MCU_CMD_PATCH_START_REQ)
                : MT_MCU_CMD(MT_MCU_CMD_TARGET_ADDRESS_LEN_REQ);

            status = Mt7921uUsbSendMcuCmdSync(DevCtx, initCmd, dlReq, sizeof(dlReq), TRUE, NULL, 0, NULL);
            if (!NT_SUCCESS(status)) {
                goto release_sem;
            }

            status = Mt7921uStreamFwRegion(DevCtx, patchRaw + r->data_offset, r->data_len);
            if (!NT_SUCCESS(status)) {
                goto release_sem;
            }
        }

        uint8_t finishReq[4] = { 0, 0, 0, 0 };
        status = Mt7921uUsbSendMcuCmdSync(
            DevCtx,
            MT_MCU_CMD(MT_MCU_CMD_PATCH_FINISH_REQ),
            finishReq,
            sizeof(finishReq),
            TRUE,
            NULL,
            0,
            NULL
        );

release_sem:
        mt_put_le32(semReq, MT_PATCH_SEM_RELEASE);
        (void)Mt7921uUsbSendMcuCmdSync(
            DevCtx,
            MT_MCU_CMD(MT_MCU_CMD_PATCH_SEM_CONTROL),
            semReq,
            sizeof(semReq),
            TRUE,
            NULL,
            0,
            NULL
        );
        if (!NT_SUCCESS(status)) {
            goto cleanup_dl;
        }
    }

    /* 3. Upload RAM firmware regions */
    for (uint32_t i = 0; i < ramImg.region_count; i++) {
        const mt7921u_fw_dl_region_t *r = &ramImg.regions[i];
        if (r->skip_download) {
            continue;
        }

        uint8_t dlReq[12];
        mt_put_le32(dlReq + 0, r->target_addr);
        mt_put_le32(dlReq + 4, r->data_len);
        mt_put_le32(dlReq + 8, r->dl_mode);

        uint32_t initCmd = r->use_patch_start_cmd
            ? MT_MCU_CMD(MT_MCU_CMD_PATCH_START_REQ)
            : MT_MCU_CMD(MT_MCU_CMD_TARGET_ADDRESS_LEN_REQ);

        status = Mt7921uUsbSendMcuCmdSync(DevCtx, initCmd, dlReq, sizeof(dlReq), TRUE, NULL, 0, NULL);
        if (!NT_SUCCESS(status)) {
            goto cleanup_dl;
        }

        status = Mt7921uStreamFwRegion(DevCtx, ramRaw + r->data_offset, r->data_len);
        if (!NT_SUCCESS(status)) {
            goto cleanup_dl;
        }
    }

    /* 4. Start WM RAM firmware */
    uint8_t startReq[8];
    mt_put_le32(startReq + 0, ramImg.start_option);
    mt_put_le32(startReq + 4, ramImg.start_override_addr);
    status = Mt7921uUsbSendMcuCmdSync(
        DevCtx,
        MT_MCU_CMD(MT_MCU_CMD_FW_START_REQ),
        startReq,
        sizeof(startReq),
        TRUE,
        NULL,
        0,
        NULL
    );
    if (!NT_SUCCESS(status)) {
        goto cleanup_dl;
    }

    /* 5. Wait for N9 firmware ready */
    status = Mt7921uPollReg32(
        DevCtx,
        MT_CONN_ON_MISC,
        MT_TOP_MISC2_FW_N9_RDY,
        MT_TOP_MISC2_FW_N9_RDY,
        1500,
        10
    );

cleanup_dl:
    (void)Mt7921uUsbRmwReg32(DevCtx, MT_UDMA_TX_QSEL, MT_FW_DL_EN, 0);

    if (NT_SUCCESS(status)) {
        DevCtx->FwLoaded = TRUE;

        /* 6. Query NIC capabilities (MAC address, 2.4/5/6 GHz, NSS, HT/VHT/HE) */
        uint8_t capResp[1024];
        size_t capRespLen = 0;
        if (NT_SUCCESS(Mt7921uUsbSendMcuCmdSync(
                DevCtx,
                MT_MCU_CE_CMD(MT_MCU_CE_CMD_GET_NIC_CAPAB),
                NULL,
                0,
                TRUE,
                capResp,
                sizeof(capResp),
                &capRespLen))) {
            mt7921u_mcu_resp_view_t capView;
            if (mt7921u_mcu_parse_rxd(
                    MT_MCU_CE_CMD(MT_MCU_CE_CMD_GET_NIC_CAPAB),
                    capResp,
                    capRespLen,
                    0,
                    &capView) == MT_OK) {
                (void)mt7921u_mcu_parse_nic_capab(capView.payload, capView.payload_len, &DevCtx->NicCap);
            }
        }

        (void)mt7921u_build_radio_profile(&DevCtx->NicCap, &DevCtx->RadioProfile);
        status = Mt7921uMacInit(DevCtx);
    }

cleanup:
    ExFreePoolWithTag(patchRaw, MT7921U_POOL_TAG);
    ExFreePoolWithTag(ramRaw, MT7921U_POOL_TAG);
    return status;
}

_Use_decl_annotations_
NTSTATUS
Mt7921uMacInit(
    PMT7921U_DEVICE_CONTEXT DevCtx
)
{
    uint8_t *cmdBuf;
    size_t cmdLen = 0;
    uint8_t seq = 0;
    NTSTATUS status;

    cmdBuf = (uint8_t *)ExAllocatePool2(POOL_FLAG_NON_PAGED, 2048, MT7921U_POOL_TAG);
    if (cmdBuf == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    /* 1. Initialize EFUSE buffer mode */
    if (mt7921u_mcu_build_set_eeprom_cmd(&DevCtx->McuSeq, cmdBuf, 2048, &cmdLen, &seq) == MT_OK) {
        status = Mt7921uUsbSendPrebuiltMcuCmdSync(DevCtx, cmdBuf, cmdLen, seq, TRUE);
        if (!NT_SUCCESS(status)) {
            goto out;
        }
    }

    /* 2. Configure MDP max RX length (1536), A-MSDU de-agg, and 802.3 RX header translation */
    (void)Mt7921uUsbRmwReg32(
        DevCtx,
        MT_MDP_DCR1,
        MT_MDP_DCR1_MAX_RX_LEN,
        mt_field_prep(MT_MDP_DCR1_MAX_RX_LEN, 1536u)
    );
    (void)Mt7921uUsbRmwReg32(
        DevCtx,
        MT_MDP_DCR0,
        0u,
        MT_MDP_DCR0_DAMSDU_EN | MT_MDP_DCR0_RX_HDR_TRANS_EN
    );

    /* 3. Enable band 0 MAC */
    if (mt7921u_mcu_build_mac_enable_cmd(&DevCtx->McuSeq, 0u, true, cmdBuf, 2048, &cmdLen, &seq) == MT_OK) {
        status = Mt7921uUsbSendPrebuiltMcuCmdSync(DevCtx, cmdBuf, cmdLen, seq, TRUE);
        if (!NT_SUCCESS(status)) {
            goto out;
        }
    }

    /* 4. Push channel domain list (2.4 / 5 / 6 GHz) to firmware */
    if (mt7921u_mcu_build_channel_domain_cmd(
            &DevCtx->McuSeq,
            &DevCtx->RadioProfile,
            cmdBuf,
            2048,
            &cmdLen,
            &seq) == MT_OK) {
        (void)Mt7921uUsbSendPrebuiltMcuCmdSync(DevCtx, cmdBuf, cmdLen, seq, FALSE);
    }

    /* 5. Enable radio LED control and turn radio LED ON */
    if (mt7921u_mcu_build_radio_led_cmd(
            &DevCtx->McuSeq,
            MT_EXT_CMD_RADIO_LED_CTRL_ENABLE,
            cmdBuf,
            2048,
            &cmdLen,
            &seq) == MT_OK) {
        (void)Mt7921uUsbSendPrebuiltMcuCmdSync(DevCtx, cmdBuf, cmdLen, seq, FALSE);
    }
    if (mt7921u_mcu_build_radio_led_cmd(
            &DevCtx->McuSeq,
            MT_EXT_CMD_RADIO_ON_LED,
            cmdBuf,
            2048,
            &cmdLen,
            &seq) == MT_OK) {
        (void)Mt7921uUsbSendPrebuiltMcuCmdSync(DevCtx, cmdBuf, cmdLen, seq, FALSE);
    }

    /* 6. Activate primary station OMAC (index 0) with permanent MAC address */
    if (DevCtx->NicCap.has_mac_addr) {
        mt7921u_mlme_init(&DevCtx->Mlme, DevCtx->NicCap.mac_addr);
        if (mt7921u_mcu_build_dev_info_cmd(
                &DevCtx->McuSeq,
                0u,
                0u,
                DevCtx->NicCap.mac_addr,
                true,
                cmdBuf,
                2048,
                &cmdLen,
                &seq) == MT_OK) {
            (void)Mt7921uUsbSendPrebuiltMcuCmdSync(DevCtx, cmdBuf, cmdLen, seq, TRUE);
        }
    }

    DevCtx->SoftwareRadioOn = TRUE;
    status = STATUS_SUCCESS;

out:
    ExFreePoolWithTag(cmdBuf, MT7921U_POOL_TAG);
    return status;
}

_Use_decl_annotations_
NTSTATUS
Mt7921uHardwareBringUp(
    PMT7921U_DEVICE_CONTEXT DevCtx
)
{
    uint32_t chipId = 0;
    uint32_t chipRev = 0;
    uint32_t misc = 0;
    NTSTATUS status;

    status = Mt7921uUsbReadReg32(DevCtx, MT_HW_CHIPID, &chipId);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    status = Mt7921uUsbReadReg32(DevCtx, MT_HW_REV, &chipRev);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    DevCtx->ChipId = chipId;
    DevCtx->ChipRev = chipRev & 0xffu;

    /* Reset WFSYS if firmware was left running from a warm reboot */
    status = Mt7921uUsbReadReg32(DevCtx, MT_CONN_ON_MISC, &misc);
    if (NT_SUCCESS(status) && (misc & MT_TOP_MISC2_FW_N9_RDY)) {
        status = Mt7921uWfsysReset(DevCtx);
        if (!NT_SUCCESS(status)) {
            return status;
        }
    }

    status = Mt7921uUsbPowerOn(DevCtx);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    status = Mt7921uPollReg32(
        DevCtx,
        MT_CONN_ON_MISC,
        MT_TOP_MISC2_FW_PWR_ON,
        MT_TOP_MISC2_FW_PWR_ON,
        500,
        10
    );
    if (!NT_SUCCESS(status)) {
        return status;
    }

    status = Mt7921uUsbStartReaders(DevCtx);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    status = Mt7921uDmaInit(DevCtx, FALSE);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    /* Force firmware operation mode into normal state before firmware download */
    (void)Mt7921uUsbWriteReg32(DevCtx, MT_SWDEF_MODE, MT_SWDEF_NORMAL_MODE);

    return Mt7921uLoadFirmwareAndBoot(DevCtx);
}

_Use_decl_annotations_
VOID
Mt7921uEvtRecoveryWorkItem(
    WDFWORKITEM WorkItem
)
{
    WDFDEVICE device = (WDFDEVICE)WdfWorkItemGetParentObject(WorkItem);
    PMT7921U_DEVICE_CONTEXT devCtx = Mt7921uGetDeviceContext(device);

    KdPrintEx((DPFLTR_IHVNETWORK_ID, DPFLTR_WARNING_LEVEL,
        "mt7921u: Running WFSYS + firmware recovery sequence\n"));

    Mt7921uUsbStopReaders(devCtx);
    devCtx->FwLoaded = FALSE;

    if (NT_SUCCESS(Mt7921uWfsysReset(devCtx)) &&
        NT_SUCCESS(Mt7921uUsbPowerOn(devCtx)) &&
        NT_SUCCESS(Mt7921uPollReg32(devCtx, MT_CONN_ON_MISC, MT_TOP_MISC2_FW_PWR_ON, MT_TOP_MISC2_FW_PWR_ON, 500, 10)) &&
        NT_SUCCESS(Mt7921uUsbStartReaders(devCtx)) &&
        NT_SUCCESS(Mt7921uDmaInit(devCtx, FALSE))) {
        (void)Mt7921uUsbWriteReg32(devCtx, MT_SWDEF_MODE, MT_SWDEF_NORMAL_MODE);
        (void)Mt7921uLoadFirmwareAndBoot(devCtx);
    }

    InterlockedExchange(&devCtx->BusHung, 0);
}
