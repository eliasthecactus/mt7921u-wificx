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

static DOT11_PHY_TYPE
Mt7921uToDot11PhyType(
    _In_ mt_phy_type_t Phy
)
{
    switch (Phy) {
    case MT_PHY_HRDSSS_B:
        return dot11_phy_type_hrdsss;
    case MT_PHY_ERP_G:
        return dot11_phy_type_erp;
    case MT_PHY_OFDM_A:
        return dot11_phy_type_ofdm;
    case MT_PHY_HT_N:
        return dot11_phy_type_ht;
    case MT_PHY_VHT_AC:
        return dot11_phy_type_vht;
    case MT_PHY_HE_AX:
        return dot11_phy_type_he;
    default:
        return dot11_phy_type_erp;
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

    status = Mt7921uUsbInit(devCtx);
    if (!NT_SUCCESS(status)) {
        KdPrintEx((DPFLTR_IHVNETWORK_ID, DPFLTR_ERROR_LEVEL,
            "mt7921u: USB initialization failed: 0x%08X\n", status));
        return status;
    }

    status = Mt7921uHardwareBringUp(devCtx);
    if (!NT_SUCCESS(status)) {
        KdPrintEx((DPFLTR_IHVNETWORK_ID, DPFLTR_ERROR_LEVEL,
            "mt7921u: Hardware bring-up failed: 0x%08X\n", status));
        return status;
    }

    status = Mt7921uReportWifiCapabilities(devCtx);
    if (!NT_SUCCESS(status)) {
        KdPrintEx((DPFLTR_IHVNETWORK_ID, DPFLTR_ERROR_LEVEL,
            "mt7921u: Capability reporting failed: 0x%08X\n", status));
        return status;
    }

    return STATUS_SUCCESS;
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

    Mt7921uUsbStopReaders(devCtx);

    if (devCtx->FwLoaded) {
        (void)Mt7921uWfsysReset(devCtx);
        devCtx->FwLoaded = FALSE;
    }

    return STATUS_SUCCESS;
}

_Use_decl_annotations_
NTSTATUS
Mt7921uEvtDeviceD0Entry(
    WDFDEVICE Device,
    WDF_POWER_DEVICE_STATE PreviousState
)
{
    PMT7921U_DEVICE_CONTEXT devCtx = Mt7921uGetDeviceContext(Device);
    NTSTATUS status;

    if (PreviousState == WdfPowerDeviceD3Final) {
        return STATUS_SUCCESS;
    }

    /* Modern Standby resume handshake (matches mt7921u_resume) */
    BOOLEAN reinitDma = TRUE;
    for (int i = 0; i < 10; i++) {
        uint32_t evtVal = 0;
        if (NT_SUCCESS(Mt7921uUsbReadReg32(devCtx, MT_WF_SW_DEF_CR_USB_MCU_EVENT, &evtVal))) {
            if ((evtVal & MT_WF_SW_SER_TRIGGER_SUSPEND) == 0u) {
                reinitDma = FALSE;
                break;
            }
            if ((evtVal & MT_WF_SW_SER_DONE_SUSPEND) != 0u) {
                (void)Mt7921uUsbWriteReg32(devCtx, MT_WF_SW_DEF_CR_USB_MCU_EVENT, 0u);
                break;
            }
        }
        LARGE_INTEGER delay;
        delay.QuadPart = -(20LL * 10000LL);
        KeDelayExecutionThread(KernelMode, FALSE, &delay);
    }

    if (reinitDma) {
        status = Mt7921uDmaInit(devCtx, TRUE);
        if (!NT_SUCCESS(status)) {
            return status;
        }
    }

    status = Mt7921uUsbStartReaders(devCtx);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    uint8_t cmdBuf[128];
    size_t cmdLen = 0;
    uint8_t seq = 0;
    if (mt7921u_mcu_build_hif_suspend_cmd(&devCtx->McuSeq, false, cmdBuf, sizeof(cmdBuf), &cmdLen, &seq) == MT_OK) {
        (void)Mt7921uUsbSendPrebuiltMcuCmdSync(devCtx, cmdBuf, cmdLen, seq, TRUE);
    }

    return STATUS_SUCCESS;
}

_Use_decl_annotations_
NTSTATUS
Mt7921uEvtDeviceD0Exit(
    WDFDEVICE Device,
    WDF_POWER_DEVICE_STATE TargetState
)
{
    PMT7921U_DEVICE_CONTEXT devCtx = Mt7921uGetDeviceContext(Device);

    if (devCtx->FwLoaded && TargetState != WdfPowerDeviceD3Final) {
        uint8_t cmdBuf[128];
        size_t cmdLen = 0;
        uint8_t seq = 0;
        if (mt7921u_mcu_build_hif_suspend_cmd(&devCtx->McuSeq, true, cmdBuf, sizeof(cmdBuf), &cmdLen, &seq) == MT_OK) {
            (void)Mt7921uUsbSendPrebuiltMcuCmdSync(devCtx, cmdBuf, cmdLen, seq, TRUE);
        }
    }

    Mt7921uUsbStopReaders(devCtx);
    return STATUS_SUCCESS;
}

static NTSTATUS
Mt7921uReportBandAndPhyCapabilities(
    _In_ PMT7921U_DEVICE_CONTEXT DevCtx
)
{
    const mt7921u_radio_profile_t *prof = &DevCtx->RadioProfile;
    WIFI_BAND_INFO bandInfoList[MT_MAX_BANDS];
    DOT11_PHY_TYPE bandPhyLists[MT_MAX_BANDS][MT_MAX_PHYS];
    WDI_CHANNEL_MAPPING_ENTRY bandChannels[MT_MAX_BANDS][MT_MAX_CHANNELS_PER_BAND];
    WIFI_PHY_INFO phyInfoList[MT_MAX_PHYS];
    WIFI_BAND_CAPABILITIES bandCaps;
    WIFI_PHY_CAPABILITIES phyCaps;
    NTSTATUS status;

    RtlZeroMemory(bandInfoList, sizeof(bandInfoList));
    RtlZeroMemory(bandPhyLists, sizeof(bandPhyLists));
    RtlZeroMemory(bandChannels, sizeof(bandChannels));
    RtlZeroMemory(phyInfoList, sizeof(phyInfoList));

    /* 1. Populate WIFI_BAND_CAPABILITIES from RadioProfile */
    for (uint32_t b = 0; b < prof->num_bands && b < MT_MAX_BANDS; b++) {
        const mt_band_profile_t *bp = &prof->bands[b];
        WIFI_BAND_INFO *wi = &bandInfoList[b];

        wi->BandID = Mt7921uToWdiBandId(bp->band_id);
        wi->BandState = bp->enabled ? TRUE : FALSE;

        wi->NumValidPhyTypes = bp->num_phy_types;
        for (uint32_t p = 0; p < bp->num_phy_types && p < MT_MAX_PHYS; p++) {
            bandPhyLists[b][p] = Mt7921uToDot11PhyType(bp->phy_types[p]);
        }
        wi->ValidPhyTypeList = bandPhyLists[b];

        wi->NumValidChannelTypes = bp->num_channels;
        for (uint32_t c = 0; c < bp->num_channels && c < MT_MAX_CHANNELS_PER_BAND; c++) {
            bandChannels[b][c].ChannelNumber = bp->channels[c].channel_num;
            bandChannels[b][c].ChannelCenterFrequency = bp->channels[c].center_freq_mhz;
        }
        wi->ValidChannelTypes = bandChannels[b];
        wi->NumChannelWidths = bp->num_channel_widths_mhz;
        wi->ChannelWidthList = (UINT32 *)bp->channel_widths_mhz;
    }

    WIFI_BAND_CAPABILITIES_INIT(&bandCaps);
    bandCaps.NumBands = prof->num_bands;
    bandCaps.BandInfoList = bandInfoList;

    status = WifiDeviceSetBandCapabilities(DevCtx->WdfDevice, &bandCaps);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    /* 2. Populate WIFI_PHY_CAPABILITIES from RadioProfile */
    for (uint32_t p = 0; p < prof->num_phys && p < MT_MAX_PHYS; p++) {
        const mt_phy_profile_t *pp = &prof->phys[p];
        WIFI_PHY_INFO *wpi = &phyInfoList[p];

        wpi->PhyType = Mt7921uToDot11PhyType(pp->phy_type);
        wpi->RSSI = -50;
        wpi->MaxNumberOfTxSpatialStreams = pp->max_tx_streams;
        wpi->MaxNumberOfRxSpatialStreams = pp->max_rx_streams;
        wpi->CFPollable = FALSE;
        wpi->MPDUMaxLength = pp->max_mpdu_bytes;
        wpi->TempType = dot11_temp_type_1;
        wpi->DiversitySupport = dot11_diversity_support_dynamic;
    }

    WIFI_PHY_CAPABILITIES_INIT(&phyCaps);
    phyCaps.NumPhyTypes = prof->num_phys;
    phyCaps.PhyInfoList = phyInfoList;

    return WifiDeviceSetPhyCapabilities(DevCtx->WdfDevice, &phyCaps);
}

_Use_decl_annotations_
NTSTATUS
Mt7921uReportWifiCapabilities(
    PMT7921U_DEVICE_CONTEXT DevCtx
)
{
    static const DOT11_AUTH_CIPHER_PAIR unicastAlgos[] = {
        { DOT11_AUTH_ALGO_80211_OPEN, DOT11_CIPHER_ALGO_NONE },
        { DOT11_AUTH_ALGO_RSNA_PSK,   DOT11_CIPHER_ALGO_CCMP },
        { DOT11_AUTH_ALGO_RSNA,       DOT11_CIPHER_ALGO_CCMP },
        { DOT11_AUTH_ALGO_WPA3_SAE,   DOT11_CIPHER_ALGO_CCMP },
        { DOT11_AUTH_ALGO_WPA3_SAE,   DOT11_CIPHER_ALGO_GCMP_256 }
    };
    static const DOT11_AUTH_CIPHER_PAIR multicastDataAlgos[] = {
        { DOT11_AUTH_ALGO_80211_OPEN, DOT11_CIPHER_ALGO_NONE },
        { DOT11_AUTH_ALGO_RSNA_PSK,   DOT11_CIPHER_ALGO_CCMP },
        { DOT11_AUTH_ALGO_RSNA,       DOT11_CIPHER_ALGO_CCMP },
        { DOT11_AUTH_ALGO_WPA3_SAE,   DOT11_CIPHER_ALGO_CCMP },
        { DOT11_AUTH_ALGO_WPA3_SAE,   DOT11_CIPHER_ALGO_GCMP_256 }
    };
    static const DOT11_AUTH_CIPHER_PAIR multicastMgmtAlgos[] = {
        { DOT11_AUTH_ALGO_RSNA_PSK,   DOT11_CIPHER_ALGO_BIP },
        { DOT11_AUTH_ALGO_RSNA,       DOT11_CIPHER_ALGO_BIP },
        { DOT11_AUTH_ALGO_WPA3_SAE,   DOT11_CIPHER_ALGO_BIP }
    };

    WIFI_DEVICE_CAPABILITIES devCaps;
    WIFI_STATION_CAPABILITIES staCaps;
    NTSTATUS status;

    PAGED_CODE();

    WIFI_DEVICE_CAPABILITIES_INIT(&devCaps);
    devCaps.HardwareRadioStateSupported = FALSE;
    devCaps.FirmwareVersion = 1;
    devCaps.NumInterfaceCombinations = 1;

    status = WifiDeviceSetDeviceCapabilities(DevCtx->WdfDevice, &devCaps);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    status = Mt7921uReportBandAndPhyCapabilities(DevCtx);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    WIFI_STATION_CAPABILITIES_INIT(&staCaps);
    staCaps.ScanSSIDListSize = 4;
    staCaps.DesiredSSIDListSize = 1;
    staCaps.PrivacyExemptionListSize = MT_WDI_MAX_PRIVACY_EXEMPTIONS;
    staCaps.KeyMappingTableSize = 16;
    staCaps.DefaultKeyTableSize = 4;
    staCaps.WEPKeyValueMaxLength = 13;
    staCaps.MaxNumPerSTA = 16;
    staCaps.SupportedQOSFlags = 1;
    staCaps.HostFIPSModeImplemented = FALSE;
    staCaps.MFPCapable = DevCtx->RadioProfile.supports_mfp ? TRUE : FALSE;
    staCaps.AutoPowerSaveMode = FALSE;
    staCaps.BSSListCacheManagement = FALSE;
    staCaps.ConnectBSSSelectionOverride = FALSE;
    staCaps.MaxNetworkOffloadListSize = 0;
    staCaps.HESSIDConnectionSupported = FALSE;
    staCaps.FTMAsResponder = FALSE;
    staCaps.FTMAsInitiator = FALSE;
    staCaps.NumSupportedUnicastAlgorithms = (UINT32)MT_ARRAY_SIZE(unicastAlgos);
    staCaps.UnicastAlgorithmsList = (PDOT11_AUTH_CIPHER_PAIR)unicastAlgos;
    staCaps.NumSupportedMulticastDataAlgorithms = (UINT32)MT_ARRAY_SIZE(multicastDataAlgos);
    staCaps.MulticastDataAlgorithmsList = (PDOT11_AUTH_CIPHER_PAIR)multicastDataAlgos;
    staCaps.NumSupportedMulticastMgmtAlgorithms = (UINT32)MT_ARRAY_SIZE(multicastMgmtAlgos);
    staCaps.MulticastMgmtAlgorithmsList = (PDOT11_AUTH_CIPHER_PAIR)multicastMgmtAlgos;

    return WifiDeviceSetStationCapabilities(DevCtx->WdfDevice, &staCaps);
}
