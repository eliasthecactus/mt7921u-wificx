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

/* One line per bring-up step, so that a log shows how far a new adapter got. */
static NTSTATUS
Mt7921uStep(
    _In_z_ PCSTR Name,
    _In_ NTSTATUS Status
)
{
    if (NT_SUCCESS(Status)) {
        Mt7921uTrace(DPFLTR_INFO_LEVEL, "%s: ok\n", Name);
    } else {
        Mt7921uTrace(DPFLTR_ERROR_LEVEL, "%s: failed, 0x%08X\n", Name, Status);
    }
    return Status;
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
    _In_ PCWSTR Name,
    _Outptr_result_bytebuffer_(*OutSize) uint8_t **OutData,
    _Out_ size_t *OutSize
)
{
    UNICODE_STRING fileName;
    OBJECT_ATTRIBUTES objAttr;
    IO_STATUS_BLOCK ioStatus;
    FILE_STANDARD_INFORMATION fileInfo;
    HANDLE dirHandle = NULL;
    HANDLE fileHandle = NULL;
    uint8_t *buf = NULL;
    NTSTATUS status;

    *OutData = NULL;
    *OutSize = 0;

    /* The package stays in the driver store (DIRID 13), so the firmware is next to the .sys file. */
    status = IoGetDriverDirectory(WdfDriverWdmGetDriverObject(WdfGetDriver()), DriverDirectoryImage, 0, &dirHandle);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    RtlInitUnicodeString(&fileName, Name);
    InitializeObjectAttributes(&objAttr, &fileName, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, dirHandle, NULL);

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
    ZwClose(dirHandle);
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

/* Load one of the firmware files named in the device table. */
static NTSTATUS
Mt7921uLoadFirmwareFile(
    _In_ PCSTR FileName,
    _Outptr_result_bytebuffer_(*OutSize) uint8_t **OutData,
    _Out_ size_t *OutSize
)
{
    WCHAR name[64];
    NTSTATUS status;

    *OutData = NULL;
    *OutSize = 0;
    status = RtlStringCchPrintfW(name, MT_ARRAY_SIZE(name), L"%hs", FileName);
    if (NT_SUCCESS(status)) {
        status = Mt7921uLoadFileFromDisk(name, OutData, OutSize);
    }
    if (!NT_SUCCESS(status)) {
        Mt7921uTrace(DPFLTR_ERROR_LEVEL, "Cannot load firmware file %s: 0x%08X\n", FileName, status);
    }
    return status;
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

/* Announce one region and stream it. */
static NTSTATUS
Mt7921uDownloadRegion(
    _In_ PMT7921U_DEVICE_CONTEXT DevCtx,
    _In_ const uint8_t *Image,
    _In_ const mt7921u_fw_dl_region_t *Region
)
{
    uint8_t req[12];
    mt_put_le32(req + 0, Region->target_addr);
    mt_put_le32(req + 4, Region->data_len);
    mt_put_le32(req + 8, Region->dl_mode);

    Mt7921uTrace(DPFLTR_INFO_LEVEL, "Download %u bytes to 0x%08x, mode 0x%08x\n",
                 Region->data_len, Region->target_addr, Region->dl_mode);

    const uint32_t cmd = Region->use_patch_start_cmd
        ? MT_MCU_CMD(MT_MCU_CMD_PATCH_START_REQ)
        : MT_MCU_CMD(MT_MCU_CMD_TARGET_ADDRESS_LEN_REQ);
    NTSTATUS status = Mt7921uUsbSendMcuCmdSync(DevCtx, cmd, req, sizeof(req), TRUE, NULL, 0, NULL);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    return Mt7921uStreamFwRegion(DevCtx, Image + Region->data_offset, Region->data_len);
}

/* Take or release the semaphore that guards the ROM patch area. */
static NTSTATUS
Mt7921uPatchSemaphore(
    _In_ PMT7921U_DEVICE_CONTEXT DevCtx,
    _In_ uint32_t Operation,
    _Out_ uint8_t *Result
)
{
    uint8_t req[4];
    uint8_t resp[64];
    size_t respLen = 0;
    mt7921u_mcu_resp_view_t view;
    const uint32_t cmd = MT_MCU_CMD(MT_MCU_CMD_PATCH_SEM_CONTROL);

    *Result = MT_PATCH_NOT_DL_SEM_FAIL;
    mt_put_le32(req, Operation);
    NTSTATUS status = Mt7921uUsbSendMcuCmdSync(DevCtx, cmd, req, sizeof(req), TRUE, resp, sizeof(resp), &respLen);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    if (mt7921u_mcu_parse_rxd(cmd, resp, respLen, 0, &view) != MT_OK || view.payload_len < 1u) {
        return STATUS_DEVICE_PROTOCOL_ERROR;
    }
    *Result = view.payload[0];
    return STATUS_SUCCESS;
}

static NTSTATUS
Mt7921uDownloadPatch(
    _In_ PMT7921U_DEVICE_CONTEXT DevCtx,
    _In_ const uint8_t *Image,
    _In_ const mt7921u_patch_image_t *Patch
)
{
    uint8_t sem;
    NTSTATUS status = Mt7921uPatchSemaphore(DevCtx, MT_PATCH_SEM_GET, &sem);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    if (sem == MT_PATCH_IS_DL) {
        Mt7921uTrace(DPFLTR_INFO_LEVEL, "The ROM patch is already in place\n");
        return STATUS_SUCCESS; /* already in place */
    }
    if (sem != MT_PATCH_NOT_DL_SEM_SUCCESS) {
        Mt7921uTrace(DPFLTR_ERROR_LEVEL, "Patch semaphore not granted (%u)\n", sem);
        return STATUS_DEVICE_BUSY;
    }

    for (uint32_t i = 0; i < Patch->region_count && NT_SUCCESS(status); i++) {
        status = Mt7921uDownloadRegion(DevCtx, Image, &Patch->regions[i]);
    }
    if (NT_SUCCESS(status)) {
        const uint8_t finishReq[4] = { 0, 0, 0, 0 };
        status = Mt7921uUsbSendMcuCmdSync(
            DevCtx, MT_MCU_CMD(MT_MCU_CMD_PATCH_FINISH_REQ), finishReq, sizeof(finishReq), TRUE, NULL, 0, NULL);
    }

    NTSTATUS relStatus = Mt7921uPatchSemaphore(DevCtx, MT_PATCH_SEM_RELEASE, &sem);
    if (NT_SUCCESS(relStatus) && sem != MT_PATCH_REL_SEM_SUCCESS) {
        relStatus = STATUS_DEVICE_PROTOCOL_ERROR;
    }
    return NT_SUCCESS(status) ? relStatus : status;
}

static NTSTATUS
Mt7921uLoadFirmwareAndBoot(
    _In_ PMT7921U_DEVICE_CONTEXT DevCtx
)
{
    uint8_t *patchRaw = NULL;
    size_t patchLen = 0;
    uint8_t *ramRaw = NULL;
    size_t ramLen = 0;
    mt7921u_patch_image_t patchImg;
    mt7921u_ram_fw_image_t ramImg;
    NTSTATUS status;

    status = Mt7921uLoadFirmwareFile(DevCtx->DeviceInfo->patch_filename, &patchRaw, &patchLen);
    if (NT_SUCCESS(status)) {
        status = Mt7921uLoadFirmwareFile(DevCtx->DeviceInfo->ram_filename, &ramRaw, &ramLen);
    }
    if (!NT_SUCCESS(status)) {
        goto cleanup;
    }

    if (mt7921u_patch_parse(patchRaw, patchLen, &patchImg) != MT_OK ||
        mt7921u_ram_fw_parse(ramRaw, ramLen, &ramImg) != MT_OK) {
        status = STATUS_INVALID_IMAGE_FORMAT;
        goto cleanup;
    }

    status = Mt7921uUsbRmwReg32(DevCtx, MT_UDMA_TX_QSEL, 0, MT_FW_DL_EN);
    if (NT_SUCCESS(status)) {
        status = Mt7921uDownloadPatch(DevCtx, patchRaw, &patchImg);
    }
    for (uint32_t i = 0; i < ramImg.region_count && NT_SUCCESS(status); i++) {
        if (!ramImg.regions[i].skip_download) {
            status = Mt7921uDownloadRegion(DevCtx, ramRaw, &ramImg.regions[i]);
        }
    }
    if (NT_SUCCESS(status)) {
        uint8_t startReq[8];
        mt_put_le32(startReq + 0, ramImg.start_option);
        mt_put_le32(startReq + 4, ramImg.start_override_addr);
        status = Mt7921uUsbSendMcuCmdSync(
            DevCtx, MT_MCU_CMD(MT_MCU_CMD_FW_START_REQ), startReq, sizeof(startReq), TRUE, NULL, 0, NULL);
    }
    if (NT_SUCCESS(status)) {
        status = Mt7921uPollReg32(
            DevCtx, MT_CONN_ON_MISC, MT_TOP_MISC2_FW_N9_RDY, MT_TOP_MISC2_FW_N9_RDY, 1500, 10);
    }
    (void)Mt7921uUsbRmwReg32(DevCtx, MT_UDMA_TX_QSEL, MT_FW_DL_EN, 0);

    if (NT_SUCCESS(status)) {
        DevCtx->FwLoaded = TRUE;
        (void)RtlStringCchPrintfA(DevCtx->FirmwareVersion, MT_ARRAY_SIZE(DevCtx->FirmwareVersion), "%.10s-%.15s",
                                  (const char *)ramImg.fw_ver, (const char *)ramImg.build_date);
        Mt7921uTrace(DPFLTR_INFO_LEVEL, "Firmware %s runs\n", DevCtx->FirmwareVersion);
    }

cleanup:
    if (patchRaw != NULL) {
        ExFreePoolWithTag(patchRaw, MT7921U_POOL_TAG);
    }
    if (ramRaw != NULL) {
        ExFreePoolWithTag(ramRaw, MT7921U_POOL_TAG);
    }
    return status;
}

/* MAC address, bands, streams and PHY features of this module */
static NTSTATUS
Mt7921uQueryCapabilities(
    _In_ PMT7921U_DEVICE_CONTEXT DevCtx
)
{
    const uint32_t cmd = MT_MCU_CE_CMD(MT_MCU_CE_CMD_GET_NIC_CAPAB);
    const size_t respCap = 1024;
    size_t respLen = 0;
    mt7921u_mcu_resp_view_t view;

    uint8_t *resp = (uint8_t *)ExAllocatePool2(POOL_FLAG_NON_PAGED, respCap, MT7921U_POOL_TAG);
    if (resp == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    NTSTATUS status = Mt7921uUsbSendMcuCmdSync(DevCtx, cmd, NULL, 0, TRUE, resp, respCap, &respLen);
    if (NT_SUCCESS(status) &&
        (mt7921u_mcu_parse_rxd(cmd, resp, respLen, 0, &view) != MT_OK ||
         mt7921u_mcu_parse_nic_capab(view.payload, view.payload_len, &DevCtx->NicCap) != MT_OK ||
         !DevCtx->NicCap.has_mac_addr ||
         mt7921u_build_radio_profile(&DevCtx->NicCap, DevCtx->CountryCode, &DevCtx->RadioProfile) != MT_OK)) {
        status = STATUS_DEVICE_PROTOCOL_ERROR;
    }
    ExFreePoolWithTag(resp, MT7921U_POOL_TAG);
    return status;
}

/* Send the country's transmit power limits for every band. */
static NTSTATUS
Mt7921uSetTxPower(
    _In_ PMT7921U_DEVICE_CONTEXT DevCtx
)
{
    for (uint8_t band = 0; band < MT_MAX_BANDS; band++) {
        for (uint32_t batch = 0; ; batch++) {
            Mt7921uMcuLock(DevCtx);
            mt_status_t st = mt7921u_mcu_build_tx_power_cmd(
                &DevCtx->McuSeq, &DevCtx->NicCap, &DevCtx->RadioProfile, band, batch, MT7921U_MCU_OUT(DevCtx));
            if (st == MT_ERR_UNSUPPORTED) {
                WdfWaitLockRelease(DevCtx->McuLock); /* the band is complete */
                break;
            }
            NTSTATUS status = Mt7921uMcuSubmit(
                DevCtx, MT_MCU_CE_CMD(MT_MCU_CE_CMD_SET_RATE_TX_POWER), st, FALSE, NULL, 0, NULL);
            if (NT_SUCCESS(status)) {
                /* These commands are large and have no response. Waiting for this one keeps them from piling up. */
                Mt7921uMcuLock(DevCtx);
                st = mt7921u_mcu_build_reg_read_cmd(&DevCtx->McuSeq, MT_PSE_BASE, MT7921U_MCU_OUT(DevCtx));
                status = Mt7921uMcuSubmit(
                    DevCtx, MT_MCU_CE_QUERY(MT_MCU_CE_CMD_REG_READ), st, TRUE, NULL, 0, NULL);
            }
            if (!NT_SUCCESS(status)) {
                return status;
            }
        }
    }
    return STATUS_SUCCESS;
}

_Use_decl_annotations_
NTSTATUS
Mt7921uSetMacEnable(
    PMT7921U_DEVICE_CONTEXT DevCtx,
    BOOLEAN Enable
)
{
    Mt7921uMcuLock(DevCtx);
    mt_status_t st = mt7921u_mcu_build_mac_enable_cmd(&DevCtx->McuSeq, 0u, Enable != FALSE, MT7921U_MCU_OUT(DevCtx));
    NTSTATUS status = Mt7921uMcuSubmit(
        DevCtx, MT_MCU_EXT_CMD(MT_MCU_EXT_CMD_MAC_INIT_CTRL), st, TRUE, NULL, 0, NULL);
    if (!NT_SUCCESS(status) || !Enable) {
        return status;
    }

    Mt7921uMcuLock(DevCtx);
    st = mt7921u_mcu_build_channel_domain_cmd(&DevCtx->McuSeq, &DevCtx->RadioProfile, MT7921U_MCU_OUT(DevCtx));
    status = Mt7921uMcuSubmit(DevCtx, MT_MCU_CE_CMD(MT_MCU_CE_CMD_SET_CHAN_DOMAIN), st, FALSE, NULL, 0, NULL);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    /* Receive path on the first channel we have; connecting and scanning retune it. */
    const mt_band_profile_t *band = &DevCtx->RadioProfile.bands[0];
    mt7921u_chan_switch_params_t ch;
    RtlZeroMemory(&ch, sizeof(ch));
    ch.control_ch = band->channels[0].channel_num;
    ch.center_ch = ch.control_ch;
    ch.bw = MT_CMD_CBW_20MHZ;
    ch.tx_streams = (DevCtx->NicCap.nss == 1u) ? 1u : 2u;
    ch.rx_streams = ch.tx_streams;
    ch.switch_reason = MT_CH_SWITCH_NORMAL;
    ch.channel_band = (uint8_t)band->band_id;
    Mt7921uMcuLock(DevCtx);
    st = mt7921u_mcu_build_channel_switch_cmd(&DevCtx->McuSeq, &ch, true, MT7921U_MCU_OUT(DevCtx));
    status = Mt7921uMcuSubmit(DevCtx, MT_MCU_EXT_CMD(MT_MCU_EXT_CMD_SET_RX_PATH), st, TRUE, NULL, 0, NULL);
    return NT_SUCCESS(status) ? Mt7921uSetTxPower(DevCtx) : status;
}

/* Create or remove our interface (OMAC 0) with the current MAC address. */
_Use_decl_annotations_
NTSTATUS
Mt7921uSetDevInfo(
    PMT7921U_DEVICE_CONTEXT DevCtx,
    BOOLEAN Enable
)
{
    NTSTATUS status = STATUS_SUCCESS;

    /* The BSS belongs to the interface: created after it and removed before it */
    for (int step = 0; step < 2 && NT_SUCCESS(status); step++) {
        const BOOLEAN device = (step == 0) == (Enable != FALSE);
        mt_status_t st;

        Mt7921uMcuLock(DevCtx);
        if (device) {
            st = mt7921u_mcu_build_dev_info_cmd(
                &DevCtx->McuSeq, 0u, 0u, DevCtx->MacAddr, Enable != FALSE, MT7921U_MCU_OUT(DevCtx));
        } else {
            st = mt7921u_mcu_build_bss_init_cmd(
                &DevCtx->McuSeq, MT_MLME_BMC_WCID, Enable != FALSE, MT7921U_MCU_OUT(DevCtx));
        }
        status = Mt7921uMcuSubmit(
            DevCtx, MT_MCU_UNI_CMD(device ? MT_MCU_UNI_CMD_DEV_INFO_UPDATE : MT_MCU_UNI_CMD_BSS_INFO_UPDATE),
            st, TRUE, NULL, 0, NULL);
    }
    return status;
}

static NTSTATUS
Mt7921uChipConfig(
    _In_ PMT7921U_DEVICE_CONTEXT DevCtx,
    _In_z_ const char *Text
)
{
    Mt7921uMcuLock(DevCtx);
    mt_status_t st = mt7921u_mcu_build_chip_config_cmd(&DevCtx->McuSeq, Text, MT7921U_MCU_OUT(DevCtx));
    return Mt7921uMcuSubmit(DevCtx, MT_MCU_CE_CMD(MT_MCU_CE_CMD_CHIP_CONFIG), st, FALSE, NULL, 0, NULL);
}

/* Defaults of the MAC that the firmware leaves to the driver. Failures show up in the next command. */
static VOID
Mt7921uInitBand(
    _In_ PMT7921U_DEVICE_CONTEXT DevCtx,
    _In_ uint32_t Band
)
{
    (void)Mt7921uUsbRmwReg32(DevCtx, MT_TMAC_CTCR0(Band), MT_TMAC_CTCR0_INS_DDLMT_REFTIME,
        mt_field_prep(MT_TMAC_CTCR0_INS_DDLMT_REFTIME, 0x3fu) |
        MT_TMAC_CTCR0_INS_DDLMT_VHT_SMPDU_EN | MT_TMAC_CTCR0_INS_DDLMT_EN);
    (void)Mt7921uUsbRmwReg32(DevCtx, MT_WF_RMAC_MIB_TIME0(Band), 0u, MT_WF_RMAC_MIB_RXTIME_EN);
    (void)Mt7921uUsbRmwReg32(DevCtx, MT_WF_RMAC_MIB_AIRTIME0(Band), 0u, MT_WF_RMAC_MIB_RXTIME_EN);
    (void)Mt7921uUsbRmwReg32(DevCtx, MT_MIB_SCR1(Band), 0u, MT_MIB_TXDUR_EN | MT_MIB_RXDUR_EN);
    (void)Mt7921uUsbRmwReg32(DevCtx, MT_DMA_DCR0(Band), MT_DMA_DCR0_MAX_RX_LEN | MT_DMA_DCR0_RXD_G5_EN,
        mt_field_prep(MT_DMA_DCR0_MAX_RX_LEN, 1536u));
    /* Signal strength from our own access point only, and at once */
    (void)Mt7921uUsbRmwReg32(DevCtx, MT_WTBLOFF_TOP_RSCR(Band),
        MT_WTBLOFF_TOP_RSCR_RCPI_MODE | MT_WTBLOFF_TOP_RSCR_RCPI_PARAM,
        mt_field_prep(MT_WTBLOFF_TOP_RSCR_RCPI_PARAM, 3u));
}

/* Interframe spaces and timeouts for the current channel */
_Use_decl_annotations_
VOID
Mt7921uSetTiming(
    PMT7921U_DEVICE_CONTEXT DevCtx,
    BOOLEAN Is2Ghz,
    BOOLEAN ShortSlot
)
{
    const uint32_t disable = MT_ARB_SCR_TX_DISABLE | MT_ARB_SCR_RX_DISABLE;

    (void)Mt7921uUsbRmwReg32(DevCtx, MT_ARB_SCR(0), 0u, disable);
    (void)Mt7921uUsbWriteReg32(DevCtx, MT_TMAC_CDTR(0),
        mt_field_prep(MT_TIMEOUT_VAL_PLCP, 231u) | mt_field_prep(MT_TIMEOUT_VAL_CCA, 48u));
    (void)Mt7921uUsbWriteReg32(DevCtx, MT_TMAC_ODTR(0),
        mt_field_prep(MT_TIMEOUT_VAL_PLCP, 60u) | mt_field_prep(MT_TIMEOUT_VAL_CCA, 28u));
    (void)Mt7921uUsbWriteReg32(DevCtx, MT_TMAC_ICR0(0),
        mt_field_prep(MT_IFS_EIFS, 360u) | mt_field_prep(MT_IFS_RIFS, 2u) |
        mt_field_prep(MT_IFS_SIFS, Is2Ghz ? 10u : 16u) | mt_field_prep(MT_IFS_SLOT, ShortSlot ? 9u : 20u));
    (void)Mt7921uUsbRmwReg32(DevCtx, MT_AGG_ACR0(0), MT_AGG_ACR_CFEND_RATE,
        (ShortSlot || !Is2Ghz) ? MT_CFEND_RATE_OFDM_24M : MT_CFEND_RATE_CCK_11M);
    (void)Mt7921uUsbRmwReg32(DevCtx, MT_ARB_SCR(0), disable, 0u);
}

static NTSTATUS
Mt7921uMacInit(
    _In_ PMT7921U_DEVICE_CONTEXT DevCtx
)
{
    mt_status_t st;

    /* 1. Transmit with one antenna above 115 degrees until it is below 105. Calibration data comes from the EFUSE */
    NTSTATUS status = Mt7921uChipConfig(DevCtx, "DowngradeTxStreamTemp 105 115");
    if (NT_SUCCESS(status)) {
        Mt7921uMcuLock(DevCtx);
        st = mt7921u_mcu_build_set_eeprom_cmd(&DevCtx->McuSeq, MT7921U_MCU_OUT(DevCtx));
        status = Mt7921uMcuSubmit(
            DevCtx, MT_MCU_EXT_CMD(MT_MCU_EXT_CMD_EFUSE_BUFFER_MODE), st, TRUE, NULL, 0, NULL);
    }

    /* 2. Maximum receive length, A-MSDU splitting and 802.11 to 802.3 translation in hardware */
    if (NT_SUCCESS(status)) {
        status = Mt7921uUsbRmwReg32(DevCtx, MT_MDP_DCR1, MT_MDP_DCR1_MAX_RX_LEN,
                                    mt_field_prep(MT_MDP_DCR1_MAX_RX_LEN, 1536u));
    }
    if (NT_SUCCESS(status)) {
        status = Mt7921uUsbRmwReg32(DevCtx, MT_MDP_DCR0, 0u,
                                    MT_MDP_DCR0_DAMSDU_EN | MT_MDP_DCR0_RX_HDR_TRANS_EN);
    }
    for (uint32_t band = 0; band < 2 && NT_SUCCESS(status); band++) {
        Mt7921uInitBand(DevCtx, band);
    }

    /* 3. RTS threshold 2347: RTS/CTS only where the rate control asks for it */
    if (NT_SUCCESS(status)) {
        Mt7921uMcuLock(DevCtx);
        st = mt7921u_mcu_build_rts_threshold_cmd(&DevCtx->McuSeq, 0x92bu, MT7921U_MCU_OUT(DevCtx));
        status = Mt7921uMcuSubmit(DevCtx, MT_MCU_EXT_CMD(MT_MCU_EXT_CMD_PROTECT_CTRL), st, TRUE, NULL, 0, NULL);
    }

    /* 4. MAC, regulatory channel list, receive path, interface */
    if (NT_SUCCESS(status)) {
        status = Mt7921uSetMacEnable(DevCtx, TRUE);
    }
    if (NT_SUCCESS(status)) {
        status = Mt7921uSetDevInfo(DevCtx, TRUE);
    }
    if (NT_SUCCESS(status) && !DevCtx->SoftwareRadioOn) {
        status = Mt7921uSetMacEnable(DevCtx, FALSE); /* the user had switched the radio off */
    }

    /* 5. No deep sleep: the driver does not wake the chip before it uses it */
    if (NT_SUCCESS(status)) {
        status = Mt7921uChipConfig(DevCtx, "KeepFullPwr 1");
    }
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

    status = Mt7921uStep("Read the chip ID", Mt7921uUsbReadReg32(DevCtx, MT_HW_CHIPID, &chipId));
    if (!NT_SUCCESS(status)) {
        return status;
    }

    status = Mt7921uStep("Read the chip revision", Mt7921uUsbReadReg32(DevCtx, MT_HW_REV, &chipRev));
    if (!NT_SUCCESS(status)) {
        return status;
    }

    DevCtx->ChipId = chipId;
    DevCtx->ChipRev = chipRev & 0xffu;
    Mt7921uTrace(DPFLTR_INFO_LEVEL, "Adapter %04x:%04x, chip 0x%08x, revision 0x%08x\n",
                 DevCtx->UsbVid, DevCtx->UsbPid, chipId, chipRev);

    /* Reset WFSYS if firmware was left running from a warm reboot */
    status = Mt7921uUsbReadReg32(DevCtx, MT_CONN_ON_MISC, &misc);
    Mt7921uTrace(DPFLTR_INFO_LEVEL, "Firmware state 0x%08x (0x%08X)\n", misc, status);
    if (NT_SUCCESS(status) && (misc & MT_TOP_MISC2_FW_N9_RDY)) {
        status = Mt7921uStep("Reset the Wi-Fi subsystem", Mt7921uWfsysReset(DevCtx));
        if (!NT_SUCCESS(status)) {
            return status;
        }
    }

    status = Mt7921uStep("Send the power-on request", Mt7921uUsbPowerOn(DevCtx));
    if (!NT_SUCCESS(status)) {
        return status;
    }

    status = Mt7921uStep("Wait for power", Mt7921uPollReg32(
        DevCtx, MT_CONN_ON_MISC, MT_TOP_MISC2_FW_PWR_ON, MT_TOP_MISC2_FW_PWR_ON, 500, 10));
    if (!NT_SUCCESS(status)) {
        return status;
    }

    status = Mt7921uStep("Start the USB pipes", Mt7921uUsbStartPipes(DevCtx));
    if (!NT_SUCCESS(status)) {
        return status;
    }

    status = Mt7921uStep("Set up DMA", Mt7921uDmaInit(DevCtx, FALSE));
    if (!NT_SUCCESS(status)) {
        return status;
    }

    /* The operation mode has to be set before the firmware download */
    (void)Mt7921uUsbWriteReg32(DevCtx, MT_SWDEF_MODE, MT_SWDEF_NORMAL_MODE);

    status = Mt7921uStep("Load and start the firmware", Mt7921uLoadFirmwareAndBoot(DevCtx));
    if (NT_SUCCESS(status)) {
        status = Mt7921uStep("Query the capabilities", Mt7921uQueryCapabilities(DevCtx));
    }
    if (NT_SUCCESS(status)) {
        if (mt_mac_is_zero(DevCtx->MacAddr)) {
            RtlCopyMemory(DevCtx->MacAddr, DevCtx->NicCap.mac_addr, 6u);
        }
        status = Mt7921uStep("Set up the MAC", Mt7921uMacInit(DevCtx));
    }
    return status;
}

/* Reset the chip and load the firmware again. The caller has already given up the connection. */
_Use_decl_annotations_
NTSTATUS
Mt7921uHardwareRestart(
    PMT7921U_DEVICE_CONTEXT DevCtx
)
{
    /* Failures in here are reported to the caller instead of starting another recovery. */
    InterlockedExchange(&DevCtx->BusHung, MT7921U_BUS_RESTARTING);
    Mt7921uUsbStopPipes(DevCtx);
    DevCtx->FwLoaded = FALSE;

    NTSTATUS status = Mt7921uWfsysReset(DevCtx);
    if (NT_SUCCESS(status)) {
        status = Mt7921uHardwareBringUp(DevCtx);
    }
    InterlockedExchange(&DevCtx->BusHung, MT7921U_BUS_OK);
    return status;
}

_Use_decl_annotations_
VOID
Mt7921uEvtRecoveryWorkItem(
    WDFWORKITEM WorkItem
)
{
    PMT7921U_DEVICE_CONTEXT devCtx = Mt7921uGetDeviceContext(WdfWorkItemGetParentObject(WorkItem));
    BOOLEAN giveUp = FALSE;

    WdfWaitLockAcquire(devCtx->StateLock, NULL);

    /*
     * Outside D0 there is nothing to repair, because the next D0 entry restarts a dead firmware.
     * A restart may also have happened between the request and this call.
     */
    if (devCtx->InD0 && devCtx->BusHung == MT7921U_BUS_HUNG) {
        /* The OS must learn that the connection and pending tasks are gone before the chip forgets them. */
        Mt7921uStationReset(devCtx);

        NTSTATUS status = Mt7921uHardwareRestart(devCtx);
        if (NT_SUCCESS(status)) {
            devCtx->RecoveryFailures = 0;
            InterlockedExchange(&devCtx->RxFilterPending, 1); /* the new firmware does not know it */
            WdfWorkItemEnqueue(devCtx->WorkerItem);
            Mt7921uTrace(DPFLTR_WARNING_LEVEL, "Adapter recovered\n");
        } else {
            devCtx->RecoveryFailures++;
            devCtx->InD0 = FALSE;
            giveUp = TRUE;
            Mt7921uTrace(DPFLTR_ERROR_LEVEL, "Recovery failed: 0x%08X\n", status);
        }
    }

    InterlockedExchange(&devCtx->BusHung, MT7921U_BUS_OK);
    const ULONG failures = devCtx->RecoveryFailures;
    WdfWaitLockRelease(devCtx->StateLock);

    if (giveUp) {
        /* Let PnP restart the device, but not for ever. */
        WdfDeviceSetFailed(devCtx->WdfDevice,
            (failures < MT7921U_MAX_RECOVERY_FAILURES) ? WdfDeviceFailedAttemptRestart : WdfDeviceFailedNoRestart);
    }
}
