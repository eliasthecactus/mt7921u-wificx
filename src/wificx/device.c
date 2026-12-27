/*
 * SPDX-License-Identifier: BSD-3-Clause
 * PnP/Power lifecycle and full WiFiCx Device / Band / PHY / Station capability reporting.
 */

#include "driver.h"

#ifdef ALLOC_PRAGMA
#pragma alloc_text(PAGE, Mt7921uEvtDevicePrepareHardware)
#pragma alloc_text(PAGE, Mt7921uEvtDeviceReleaseHardware)
#pragma alloc_text(PAGE, Mt7921uReportWifiCapabilities)
#endif

static WDI_BAND_ID
Mt7921uToWdiBandId(
    _In_ mt_band_id_t Band
)
{
    switch (Band) {
    case MT_BAND_2GHZ:
        return WDI_BAND_ID_2400;
    case MT_BAND_5GHZ:
        return WDI_BAND_ID_5000;
    case MT_BAND_6GHZ:
        return WDI_BAND_ID_6000;
    default:
        return WDI_BAND_ID_2400;
    }
}

static WDI_PHY_TYPE
Mt7921uToWdiPhyType(
    _In_ mt_phy_type_t Phy
)
{
    switch (Phy) {
    case MT_PHY_HRDSSS_B:
        return WDI_PHY_TYPE_HRDSSS;
    case MT_PHY_OFDM_A:
        return WDI_PHY_TYPE_OFDM;
    case MT_PHY_HT_N:
        return WDI_PHY_TYPE_HT;
    case MT_PHY_VHT_AC:
        return WDI_PHY_TYPE_VHT;
    case MT_PHY_HE_AX:
        return WDI_PHY_TYPE_HE;
    case MT_PHY_ERP_G:
    default:
        return WDI_PHY_TYPE_ERP;
    }
}

_Use_decl_annotations_
NTSTATUS
Mt7921uEvtDevicePrepareHardware(
    WDFDEVICE Device,
    WDFCMRESLIST ResourcesRaw,
    WDFCMRESLIST ResourcesTranslated
)
{
    PMT7921U_DEVICE_CONTEXT devCtx = Mt7921uGetDeviceContext(Device);
    NTSTATUS status;

    UNREFERENCED_PARAMETER(ResourcesRaw);
    UNREFERENCED_PARAMETER(ResourcesTranslated);
    PAGED_CODE();

    WdfWaitLockAcquire(devCtx->StateLock, NULL);
    status = Mt7921uUsbInit(devCtx);
    if (NT_SUCCESS(status)) {
        status = Mt7921uTxEntriesCreate(devCtx);
    }
    if (NT_SUCCESS(status)) {
        status = Mt7921uHardwareBringUp(devCtx);
        for (int retry = 0; retry < 2 && !NT_SUCCESS(status) && status != STATUS_OBJECT_NAME_NOT_FOUND &&
                            status != STATUS_OBJECT_PATH_NOT_FOUND; retry++) {
            Mt7921uTrace(DPFLTR_WARNING_LEVEL, "Bring-up failed (0x%08X), retrying\n", status);
            status = Mt7921uHardwareRestart(devCtx);
        }
    }
    if (NT_SUCCESS(status)) {
        mt7921u_mlme_init(&devCtx->Sta->Mlme, devCtx->MacAddr, &devCtx->NicCap, &devCtx->RadioProfile);
    } else {
        Mt7921uUsbStopPipes(devCtx); /* no ReleaseHardware call follows a failure before D0 */
        Mt7921uTrace(DPFLTR_ERROR_LEVEL, "Cannot start the adapter: 0x%08X\n", status);
    }
    WdfWaitLockRelease(devCtx->StateLock);

    if (NT_SUCCESS(status)) {
        status = Mt7921uReportWifiCapabilities(devCtx);
    }
    if (NT_SUCCESS(status)) {
        /* The adapter runs. Commands may arrive before the first D0 entry, which has nothing to add. */
        WdfWaitLockAcquire(devCtx->StateLock, NULL);
        devCtx->InD0 = TRUE;
        WdfWaitLockRelease(devCtx->StateLock);
    }
    return status;
}

_Use_decl_annotations_
NTSTATUS
Mt7921uEvtDeviceReleaseHardware(
    WDFDEVICE Device,
    WDFCMRESLIST ResourcesTranslated
)
{
    PMT7921U_DEVICE_CONTEXT devCtx = Mt7921uGetDeviceContext(Device);

    UNREFERENCED_PARAMETER(ResourcesTranslated);
    PAGED_CODE();

    WdfWaitLockAcquire(devCtx->StateLock, NULL);
    devCtx->InD0 = FALSE;
    Mt7921uUsbStopPipes(devCtx);
    if (devCtx->FwLoaded) {
        (void)Mt7921uWfsysReset(devCtx);
        devCtx->FwLoaded = FALSE;
    }
    WdfWaitLockRelease(devCtx->StateLock);

    /* Nothing may touch the hardware after this callback. */
    WdfTimerStop(devCtx->TickTimer, TRUE);
    WdfWorkItemFlush(devCtx->RecoveryWorkItem);
    WdfWorkItemFlush(devCtx->WorkerItem);
    Mt7921uWorkerFailCommands(devCtx);
    return STATUS_SUCCESS;
}

/* Continue with the firmware that stayed loaded through the suspend. StateLock held. */
static NTSTATUS
Mt7921uResume(
    _In_ PMT7921U_DEVICE_CONTEXT DevCtx
)
{
    uint32_t val = 0;
    NTSTATUS status = Mt7921uUsbReadReg32(DevCtx, MT_CONN_ON_MISC, &val);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    if ((val & MT_TOP_MISC2_FW_N9_RDY) != MT_TOP_MISC2_FW_N9_RDY) {
        return STATUS_DEVICE_POWER_FAILURE; /* the port lost power, and with it the firmware */
    }

    BOOLEAN reinitDma = TRUE;
    for (int i = 0; i < 10; i++) {
        if (NT_SUCCESS(Mt7921uUsbReadReg32(DevCtx, MT_WF_SW_DEF_CR_USB_MCU_EVENT, &val))) {
            if ((val & MT_WF_SW_SER_TRIGGER_SUSPEND) == 0u) {
                reinitDma = FALSE;
                break;
            }
            if ((val & MT_WF_SW_SER_DONE_SUSPEND) != 0u) {
                (void)Mt7921uUsbWriteReg32(DevCtx, MT_WF_SW_DEF_CR_USB_MCU_EVENT, 0u);
                break;
            }
        }
        LARGE_INTEGER delay;
        delay.QuadPart = -(20LL * 10000LL);
        KeDelayExecutionThread(KernelMode, FALSE, &delay);
    }

    /* DmaInit sets this marker. If it is gone, the DMA engine was reset while suspended. */
    if (!reinitDma) {
        status = Mt7921uUsbReadReg32(DevCtx, MT_WFDMA_DUMMY_CR, &val);
        if (!NT_SUCCESS(status)) {
            return status;
        }
        reinitDma = (val & MT_WFDMA_NEED_REINIT) == 0u;
    }
    if (reinitDma) {
        status = Mt7921uDmaInit(DevCtx, TRUE);
        if (!NT_SUCCESS(status)) {
            return status;
        }
    }

    status = Mt7921uUsbStartPipes(DevCtx);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    Mt7921uMcuLock(DevCtx);
    mt_status_t st = mt7921u_mcu_build_hif_suspend_cmd(&DevCtx->McuSeq, false, MT7921U_MCU_OUT(DevCtx));
    return Mt7921uMcuSubmit(DevCtx, MT_MCU_UNI_CMD(MT_MCU_UNI_CMD_HIF_CTRL), st, TRUE, NULL, 0, NULL);
}

_Use_decl_annotations_
NTSTATUS
Mt7921uEvtDeviceD0Entry(
    WDFDEVICE Device,
    WDF_POWER_DEVICE_STATE PreviousState
)
{
    PMT7921U_DEVICE_CONTEXT devCtx = Mt7921uGetDeviceContext(Device);
    NTSTATUS status = STATUS_SUCCESS;

    WdfWaitLockAcquire(devCtx->StateLock, NULL);
    /* After PrepareHardware (D3Final) the adapter already runs. */
    if (PreviousState != WdfPowerDeviceD3Final || !devCtx->FwLoaded) {
        status = devCtx->FwLoaded ? Mt7921uResume(devCtx) : STATUS_DEVICE_NOT_READY;
        if (!NT_SUCCESS(status)) {
            Mt7921uTrace(DPFLTR_WARNING_LEVEL, "Resume failed (0x%08X), restarting the firmware\n", status);
            status = Mt7921uHardwareRestart(devCtx);
            InterlockedExchange(&devCtx->RxFilterPending, 1); /* the new firmware does not know it */
        }
    }
    devCtx->InD0 = NT_SUCCESS(status);
    WdfWaitLockRelease(devCtx->StateLock);

    if (NT_SUCCESS(status)) {
        WdfWorkItemEnqueue(devCtx->WorkerItem);
    }
    return status;
}

_Use_decl_annotations_
NTSTATUS
Mt7921uEvtDeviceD0Exit(
    WDFDEVICE Device,
    WDF_POWER_DEVICE_STATE TargetState
)
{
    PMT7921U_DEVICE_CONTEXT devCtx = Mt7921uGetDeviceContext(Device);

    WdfWaitLockAcquire(devCtx->StateLock, NULL); /* waits for a running command or recovery */

    if (devCtx->InD0 && devCtx->FwLoaded) {
        /*
         * There is no wake or rekey offload, so no connection survives the low-power state. End it
         * properly instead of letting both sides find out later.
         */
        Mt7921uScanFinish(devCtx, STATUS_CANCELLED, TRUE);
        Mt7921uConnectAbort(devCtx, STATUS_CANCELLED, MT_WDI_ASSOC_STATUS_ABORTED);
        Mt7921uStationDisconnect(devCtx, 3u /* leaving */, MT_WDI_ASSOC_STATUS_UNABLE_TO_MAINTAIN);

        if (TargetState != WdfPowerDeviceD3Final) {
            Mt7921uMcuLock(devCtx);
            mt_status_t st = mt7921u_mcu_build_hif_suspend_cmd(&devCtx->McuSeq, true, MT7921U_MCU_OUT(devCtx));
            (void)Mt7921uMcuSubmit(devCtx, MT_MCU_UNI_CMD(MT_MCU_UNI_CMD_HIF_CTRL), st, TRUE, NULL, 0, NULL);
        }
    }
    devCtx->InD0 = FALSE;
    Mt7921uUsbStopPipes(devCtx);
    WdfWaitLockRelease(devCtx->StateLock);

    return STATUS_SUCCESS;
}

typedef struct _MT7921U_CAPABILITY_LISTS {
    WIFI_BAND_INFO Bands[MT_MAX_BANDS];
    WDI_PHY_TYPE BandPhys[MT_MAX_BANDS][MT_MAX_PHYS];
    WDI_CHANNEL_MAPPING_ENTRY Channels[MT_MAX_BANDS][MT_MAX_CHANNELS_PER_BAND];
    UINT32 Widths[MT_MAX_BANDS][8];
    WIFI_PHY_INFO Phys[MT_MAX_PHYS];
} MT7921U_CAPABILITY_LISTS;

static NTSTATUS
Mt7921uReportBandAndPhyCapabilities(
    _In_ PMT7921U_DEVICE_CONTEXT DevCtx
)
{
    /* Legacy rates in units of 0.5 Mbit/s */
    static const uint8_t cckRates[] = { 2, 4, 11, 22 };
    static const uint8_t ofdmRates[] = { 12, 18, 24, 36, 48, 72, 96, 108 };
    const mt7921u_radio_profile_t *prof = &DevCtx->RadioProfile;
    WIFI_BAND_CAPABILITIES bandCaps;
    WIFI_PHY_CAPABILITIES phyCaps;
    NTSTATUS status;

    /* About 25 KB: far too much for the kernel stack */
    MT7921U_CAPABILITY_LISTS *l = (MT7921U_CAPABILITY_LISTS *)ExAllocatePool2(
        POOL_FLAG_PAGED, sizeof(*l), MT7921U_POOL_TAG);
    if (l == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    for (uint32_t b = 0; b < prof->num_bands; b++) {
        const mt_band_profile_t *bp = &prof->bands[b];
        WIFI_BAND_INFO *wi = &l->Bands[b];

        wi->BandID = Mt7921uToWdiBandId(bp->band_id);
        wi->BandState = bp->enabled ? TRUE : FALSE;
        wi->NumValidPhyTypes = bp->num_phy_types;
        for (uint32_t p = 0; p < bp->num_phy_types; p++) {
            l->BandPhys[b][p] = Mt7921uToWdiPhyType(bp->phy_types[p]);
        }
        wi->ValidPhyTypeList = l->BandPhys[b];
        wi->NumValidChannelTypes = bp->num_channels;
        for (uint32_t c = 0; c < bp->num_channels; c++) {
            l->Channels[b][c].ChannelNumber = bp->channels[c].channel_num;
            l->Channels[b][c].ChannelCenterFrequency = bp->channels[c].center_freq_mhz;
        }
        wi->ValidChannelTypes = l->Channels[b];
        for (uint32_t w = 0; w < bp->num_channel_widths_mhz && w < MT_ARRAY_SIZE(l->Widths[b]); w++) {
            l->Widths[b][w] = bp->channel_widths_mhz[w];
            wi->NumChannelWidths++;
        }
        wi->ChannelWidthList = l->Widths[b];
    }

    RtlZeroMemory(&bandCaps, sizeof(bandCaps));
    bandCaps.Size = sizeof(bandCaps);
    bandCaps.NumBands = prof->num_bands;
    bandCaps.BandInfoList = l->Bands;
    status = WifiDeviceSetBandCapabilities(DevCtx->WdfDevice, &bandCaps);

    if (NT_SUCCESS(status)) {
        for (uint32_t p = 0; p < prof->num_phys; p++) {
            WIFI_PHY_INFO *info = &l->Phys[p];
            const BOOLEAN isCck = prof->phys[p].phy_type == MT_PHY_HRDSSS_B;
            const uint8_t *rates = isCck ? cckRates : ofdmRates;
            const size_t count = isCck ? MT_ARRAY_SIZE(cckRates) : MT_ARRAY_SIZE(ofdmRates);

            info->PhyType = Mt7921uToWdiPhyType(prof->phys[p].phy_type);
            info->NumberDataRateEntries = count;
            for (size_t i = 0; i < count; i++) {
                info->DataRateList[i].DataRateFlag = (UINT8)(WDI_DATA_RATE_RX_RATE | WDI_DATA_RATE_TX_RATE);
                info->DataRateList[i].DataRateValue = rates[i];
            }
        }
        RtlZeroMemory(&phyCaps, sizeof(phyCaps));
        phyCaps.Size = sizeof(phyCaps);
        phyCaps.NumPhyTypes = prof->num_phys;
        phyCaps.PhyInfoList = l->Phys;
        status = WifiDeviceSetPhyCapabilities(DevCtx->WdfDevice, &phyCaps);
    }

    ExFreePoolWithTag(l, MT7921U_POOL_TAG);
    return status;
}

_Use_decl_annotations_
NTSTATUS
Mt7921uReportWifiCapabilities(
    PMT7921U_DEVICE_CONTEXT DevCtx
)
{
    /* Only what the station code can really negotiate and the key code can program */
    static const DOT11_AUTH_CIPHER_PAIR dataAlgos[] = {
        { DOT11_AUTH_ALGO_80211_OPEN, DOT11_CIPHER_ALGO_NONE },
        { DOT11_AUTH_ALGO_RSNA_PSK,   DOT11_CIPHER_ALGO_CCMP },
        { DOT11_AUTH_ALGO_RSNA,       DOT11_CIPHER_ALGO_CCMP },
        { DOT11_AUTH_ALGO_WPA3_SAE,   DOT11_CIPHER_ALGO_CCMP },
        { DOT11_AUTH_ALGO_WPA3_ENT,   DOT11_CIPHER_ALGO_CCMP }
    };
    static const DOT11_AUTH_CIPHER_PAIR mgmtAlgos[] = {
        { DOT11_AUTH_ALGO_RSNA_PSK,   DOT11_CIPHER_ALGO_BIP },
        { DOT11_AUTH_ALGO_RSNA,       DOT11_CIPHER_ALGO_BIP },
        { DOT11_AUTH_ALGO_WPA3_SAE,   DOT11_CIPHER_ALGO_BIP },
        { DOT11_AUTH_ALGO_WPA3_ENT,   DOT11_CIPHER_ALGO_BIP }
    };

    WIFI_DEVICE_CAPABILITIES devCaps;
    WIFI_STATION_CAPABILITIES staCaps;
    NTSTATUS status;
    const UINT8 streams = (DevCtx->NicCap.nss == 1u) ? 1 : 2;

    PAGED_CODE();

    WIFI_DEVICE_CAPABILITIES_INIT(&devCaps);
    devCaps.HardwareRadioState = TRUE; /* there is no radio switch on a USB adapter */
    devCaps.SoftwareRadioState = DevCtx->SoftwareRadioOn;
    (void)RtlStringCbCopyA((char *)devCaps.FirmwareVersion, sizeof(devCaps.FirmwareVersion), DevCtx->FirmwareVersion);
    devCaps.ActionFramesSupported = FALSE;
    devCaps.NumRxStreams = streams;
    devCaps.NumTxStreams = streams;
    devCaps.SAEAuthenticationSupported = DevCtx->RadioProfile.supports_wpa3_sae ? TRUE : FALSE;
    status = WifiDeviceSetDeviceCapabilities(DevCtx->WdfDevice, &devCaps);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    status = Mt7921uReportBandAndPhyCapabilities(DevCtx);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    WIFI_STATION_CAPABILITIES_INIT(&staCaps);
    staCaps.ScanSSIDListSize = MT_SCAN_MAX_SSIDS;
    staCaps.DesiredSSIDListSize = 1;
    staCaps.PrivacyExemptionListSize = MT_WDI_MAX_PRIVACY_EXEMPTIONS;
    staCaps.KeyMappingTableSize = 1;
    staCaps.DefaultKeyTableSize = 4;
    staCaps.WEPKeyValueMaxLength = 0;
    staCaps.MaxNumPerSTA = 4;
    staCaps.SupportedQOSFlags = 1;
    staCaps.MFPCapable = DevCtx->RadioProfile.supports_mfp ? TRUE : FALSE;
    staCaps.NumSupportedUnicastAlgorithms = (ULONG)MT_ARRAY_SIZE(dataAlgos);
    staCaps.UnicastAlgorithmsList = (PDOT11_AUTH_CIPHER_PAIR)dataAlgos;
    staCaps.NumSupportedMulticastDataAlgorithms = (ULONG)MT_ARRAY_SIZE(dataAlgos);
    staCaps.MulticastDataAlgorithmsList = (PDOT11_AUTH_CIPHER_PAIR)dataAlgos;
    staCaps.NumSupportedMulticastMgmtAlgorithms = (ULONG)MT_ARRAY_SIZE(mgmtAlgos);
    staCaps.MulticastMgmtAlgorithmsList = (PDOT11_AUTH_CIPHER_PAIR)mgmtAlgos;

    return WifiDeviceSetStationCapabilities(DevCtx->WdfDevice, &staCaps);
}
