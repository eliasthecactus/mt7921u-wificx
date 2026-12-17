/*
 * SPDX-License-Identifier: BSD-3-Clause
 * WiFiCx adapter creation and WDI command dispatcher (Phases 2-5).
 */

#include "driver.h"

static VOID
Mt7921uCompleteWdiRequest(
    _In_ WIFIREQUEST SendRequest,
    _In_ const mt_wdi_msg_hdr_t *ReqHdr,
    _In_ uint32_t WdiStatus,
    _In_ NTSTATUS NtStatus
)
{
    UINT outCap = 0;
    uint8_t *buf = (uint8_t *)WifiRequestGetInOutBuffer(SendRequest, NULL, &outCap);
    size_t outLen = 0;

    if (buf != NULL && outCap >= MT_WDI_MSG_HDR_SIZE && ReqHdr != NULL) {
        (void)mt_wdi_build_simple_response(ReqHdr, WdiStatus, buf, outCap, &outLen);
    }

    WifiRequestComplete(SendRequest, NtStatus, (UINT)outLen);
}

static NTSTATUS
Mt7921uHandleSetRadioState(
    _In_ PMT7921U_DEVICE_CONTEXT DevCtx,
    _In_ uint16_t PortId,
    _In_reads_bytes_(TlvLen) const uint8_t *Tlvs,
    _In_ size_t TlvLen
)
{
    mt_wdi_radio_state_req_t req;
    uint8_t cmdBuf[256];
    size_t cmdLen = 0;
    uint8_t seq = 0;
    NTSTATUS status;

    if (mt_wdi_decode_set_radio_state(Tlvs, TlvLen, &req) != MT_OK) {
        return STATUS_INVALID_PARAMETER;
    }

    if (mt7921u_mcu_build_mac_enable_cmd(&DevCtx->McuSeq, 0u, req.software_radio_on, cmdBuf, sizeof(cmdBuf), &cmdLen, &seq) != MT_OK) {
        return STATUS_INVALID_PARAMETER;
    }
    status = Mt7921uUsbSendPrebuiltMcuCmdSync(DevCtx, cmdBuf, cmdLen, seq, TRUE);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    uint8_t ledOp = req.software_radio_on ? MT_EXT_CMD_RADIO_ON_LED : MT_EXT_CMD_RADIO_OFF_LED;
    if (mt7921u_mcu_build_radio_led_cmd(&DevCtx->McuSeq, ledOp, cmdBuf, sizeof(cmdBuf), &cmdLen, &seq) == MT_OK) {
        (void)Mt7921uUsbSendPrebuiltMcuCmdSync(DevCtx, cmdBuf, cmdLen, seq, FALSE);
    }

    DevCtx->SoftwareRadioOn = req.software_radio_on ? TRUE : FALSE;

    /* Emit unsolicited radio state indication to WiFiCx */
    uint8_t indBuf[32];
    size_t indLen = 0;
    if (mt_wdi_build_radio_state_indication(PortId, true, req.software_radio_on, indBuf, sizeof(indBuf), &indLen) == MT_OK) {
        WifiDeviceReceiveIndication(
            DevCtx->WdfDevice,
            NDIS_STATUS_WDI_INDICATION_RADIO_STATUS,
            indBuf,
            (UINT)indLen
        );
    }

    return STATUS_SUCCESS;
}

static NTSTATUS
Mt7921uHandleSetPowerState(
    _In_ PMT7921U_DEVICE_CONTEXT DevCtx,
    _In_reads_bytes_(TlvLen) const uint8_t *Tlvs,
    _In_ size_t TlvLen
)
{
    mt_wdi_power_state_req_t req;
    uint8_t cmdBuf[256];
    size_t cmdLen = 0;
    uint8_t seq = 0;

    if (mt_wdi_decode_set_power_state(Tlvs, TlvLen, &req) != MT_OK) {
        return STATUS_INVALID_PARAMETER;
    }

    DevCtx->CurrentPowerState = req.power_state;
    uint8_t psState = (req.power_state == 0u) ? (uint8_t)MT_PS_STATE_AWAKE : (uint8_t)MT_PS_STATE_DYNAMIC;

    if (mt7921u_mcu_build_ps_profile_cmd(&DevCtx->McuSeq, 0u, psState, cmdBuf, sizeof(cmdBuf), &cmdLen, &seq) != MT_OK) {
        return STATUS_INVALID_PARAMETER;
    }
    return Mt7921uUsbSendPrebuiltMcuCmdSync(DevCtx, cmdBuf, cmdLen, seq, FALSE);
}

static NTSTATUS
Mt7921uHandleSetPacketFilter(
    _In_ PMT7921U_DEVICE_CONTEXT DevCtx,
    _In_reads_bytes_(TlvLen) const uint8_t *Tlvs,
    _In_ size_t TlvLen
)
{
    mt_wdi_packet_filter_req_t req;
    uint8_t cmdBuf[256];
    size_t cmdLen = 0;
    uint8_t seq = 0;

    if (mt_wdi_decode_packet_filter(Tlvs, TlvLen, &req) != MT_OK) {
        return STATUS_INVALID_PARAMETER;
    }

    DevCtx->PacketFilterMask = req.filter_mask;
    uint32_t fif = mt7921u_wdi_filter_to_fif(req.filter_mask);

    if (mt7921u_mcu_build_rx_filter_cmd(&DevCtx->McuSeq, fif, MT_RX_FILTER_BIT_SET, 0u, cmdBuf, sizeof(cmdBuf), &cmdLen, &seq) != MT_OK) {
        return STATUS_INVALID_PARAMETER;
    }
    return Mt7921uUsbSendPrebuiltMcuCmdSync(DevCtx, cmdBuf, cmdLen, seq, FALSE);
}

static NTSTATUS
Mt7921uHandleTaskScan(
    _In_ PMT7921U_DEVICE_CONTEXT DevCtx,
    _In_ uint16_t PortId,
    _In_reads_bytes_(TlvLen) const uint8_t *Tlvs,
    _In_ size_t TlvLen
)
{
    mt7921u_scan_req_params_t scanParams;
    uint8_t *cmdBuf;
    size_t cmdLen = 0;
    uint8_t mcuSeq = 0;
    KIRQL oldIrql;
    NTSTATUS status;

    if (mt_wdi_decode_scan_request(Tlvs, TlvLen, &scanParams) != MT_OK) {
        return STATUS_INVALID_PARAMETER;
    }

    KeAcquireSpinLock(&DevCtx->ScanLock, &oldIrql);
    if (DevCtx->ScanInProgress) {
        KeReleaseSpinLock(&DevCtx->ScanLock, oldIrql);
        return STATUS_DEVICE_BUSY;
    }
    DevCtx->ScanSeqNum = (uint8_t)((DevCtx->ScanSeqNum + 1u) & 0x7fu);
    if (DevCtx->ScanSeqNum == 0u) {
        DevCtx->ScanSeqNum = 1u;
    }
    DevCtx->ScanInProgress = TRUE;
    DevCtx->ScanPortId = PortId;
    mt7921u_bss_cache_clear(&DevCtx->BssCache);
    scanParams.seq_num = DevCtx->ScanSeqNum;
    KeReleaseSpinLock(&DevCtx->ScanLock, oldIrql);

    cmdBuf = (uint8_t *)ExAllocatePool2(POOL_FLAG_NON_PAGED, 1536, MT7921U_POOL_TAG);
    if (cmdBuf == NULL) {
        KeAcquireSpinLock(&DevCtx->ScanLock, &oldIrql);
        DevCtx->ScanInProgress = FALSE;
        KeReleaseSpinLock(&DevCtx->ScanLock, oldIrql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    if (mt7921u_mcu_build_hw_scan_cmd(&DevCtx->McuSeq, &scanParams, cmdBuf, 1536, &cmdLen, &mcuSeq) != MT_OK) {
        ExFreePoolWithTag(cmdBuf, MT7921U_POOL_TAG);
        KeAcquireSpinLock(&DevCtx->ScanLock, &oldIrql);
        DevCtx->ScanInProgress = FALSE;
        KeReleaseSpinLock(&DevCtx->ScanLock, oldIrql);
        return STATUS_INVALID_PARAMETER;
    }

    status = Mt7921uUsbSendPrebuiltMcuCmdSync(DevCtx, cmdBuf, cmdLen, mcuSeq, FALSE);
    ExFreePoolWithTag(cmdBuf, MT7921U_POOL_TAG);

    if (!NT_SUCCESS(status)) {
        KeAcquireSpinLock(&DevCtx->ScanLock, &oldIrql);
        DevCtx->ScanInProgress = FALSE;
        KeReleaseSpinLock(&DevCtx->ScanLock, oldIrql);
    }

    return status;
}

_Use_decl_annotations_
NTSTATUS
Mt7921uSendRawMgmtFrame(
    PMT7921U_DEVICE_CONTEXT DevCtx,
    const uint8_t *Frame,
    size_t FrameLen
)
{
    uint8_t *payloadBuf;
    uint8_t *usbBuf;
    size_t payloadLen = MT_USB_TXD_SIZE + FrameLen;
    size_t usbCap = mt7921u_usb_calc_bulk_tx_size(payloadLen);
    size_t usbLen = 0;
    mt7921u_txd_params_t txp;
    NTSTATUS status;

    if (Frame == NULL || FrameLen < MT_IEEE80211_MGMT_HDR_LEN) {
        return STATUS_INVALID_PARAMETER;
    }

    payloadBuf = (uint8_t *)ExAllocatePool2(POOL_FLAG_NON_PAGED, payloadLen, MT7921U_POOL_TAG);
    usbBuf = (uint8_t *)ExAllocatePool2(POOL_FLAG_NON_PAGED, usbCap, MT7921U_POOL_TAG);
    if (payloadBuf == NULL || usbBuf == NULL) {
        if (payloadBuf != NULL) ExFreePoolWithTag(payloadBuf, MT7921U_POOL_TAG);
        if (usbBuf != NULL) ExFreePoolWithTag(usbBuf, MT7921U_POOL_TAG);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    uint16_t fc = mt_get_le16(Frame);
    RtlZeroMemory(&txp, sizeof(txp));
    txp.frame_len = (uint16_t)FrameLen;
    txp.wlan_idx = MT_MLME_BMC_WCID;
    txp.q_idx = 0x10u; /* MT_LMAC_ALTX0 management queue */
    txp.own_mac_idx = 0u;
    txp.frame_type = (uint8_t)((fc >> 2u) & 0x03u);
    txp.sub_type = (uint8_t)((fc >> 4u) & 0x0fu);
    txp.hdr_format = MT_HDR_FORMAT_802_11;

    if (mt7921u_encode_txd(&txp, payloadBuf) != MT_OK) {
        status = STATUS_INVALID_PARAMETER;
        goto cleanup;
    }
    RtlCopyMemory(payloadBuf + MT_USB_TXD_SIZE, Frame, FrameLen);

    if (mt7921u_usb_wrap_bulk_tx(payloadBuf, payloadLen, usbBuf, usbCap, &usbLen) != MT_OK) {
        status = STATUS_INVALID_PARAMETER;
        goto cleanup;
    }

    status = Mt7921uUsbSendBulkSync(DevCtx, MT_EP_OUT_HCCA, usbBuf, usbLen);

cleanup:
    ExFreePoolWithTag(payloadBuf, MT7921U_POOL_TAG);
    ExFreePoolWithTag(usbBuf, MT7921U_POOL_TAG);
    return status;
}

static VOID
Mt7921uProgramBssAndSta(
    _In_ PMT7921U_DEVICE_CONTEXT DevCtx,
    _In_ BOOLEAN Enable,
    _In_ uint8_t ConnState
)
{
    uint8_t cmdBuf[256];
    size_t cmdLen = 0;
    uint8_t seq = 0;
    mt7921u_uni_bss_params_t bss;
    mt7921u_uni_sta_params_t sta;
    KIRQL oldIrql;

    RtlZeroMemory(&bss, sizeof(bss));
    RtlZeroMemory(&sta, sizeof(sta));

    KeAcquireSpinLock(&DevCtx->MlmeLock, &oldIrql);
    bss.bss_idx = 0u;
    bss.omac_idx = 0u;
    bss.band_idx = 0u;
    bss.wmm_idx = 0u;
    RtlCopyMemory(bss.bssid, DevCtx->Mlme.bssid, 6u);
    bss.bmc_wlan_idx = MT_MLME_BMC_WCID;
    bss.sta_wlan_idx = MT_MLME_PEER_WCID;
    bss.beacon_interval_tu = DevCtx->Mlme.beacon_interval_tu;
    bss.dtim_period = 1u;
    bss.conn_state = ConnState;
    bss.phymode = (DevCtx->Mlme.band == MT_BAND_2GHZ)
        ? (uint8_t)(MT_PHY_MODE_B | MT_PHY_MODE_G | MT_PHY_MODE_GN | MT_PHY_MODE_AX_24G)
        : (uint8_t)(MT_PHY_MODE_A | MT_PHY_MODE_AN | MT_PHY_MODE_AC | MT_PHY_MODE_AX_5G);
    bss.phymode_ext = (DevCtx->Mlme.band == MT_BAND_6GHZ) ? (uint8_t)MT_PHY_MODE_EXT_AX_6G : 0u;
    bss.active = Enable ? true : false;
    bss.qos_enabled = DevCtx->Mlme.qos_enabled;

    sta.bss_idx = 0u;
    sta.wlan_idx = MT_MLME_PEER_WCID;
    RtlCopyMemory(sta.peer_addr, DevCtx->Mlme.bssid, 6u);
    sta.aid = DevCtx->Mlme.aid;
    sta.conn_state = ConnState;
    sta.qos_enabled = DevCtx->Mlme.qos_enabled;
    sta.is_new = (ConnState == MT_CONN_STATE_CONNECT);
    sta.enable = Enable ? true : false;
    KeReleaseSpinLock(&DevCtx->MlmeLock, oldIrql);

    if (mt7921u_mcu_build_uni_bss_info_cmd(&DevCtx->McuSeq, &bss, cmdBuf, sizeof(cmdBuf), &cmdLen, &seq) == MT_OK) {
        (void)Mt7921uUsbSendPrebuiltMcuCmdSync(DevCtx, cmdBuf, cmdLen, seq, TRUE);
    }
    if (mt7921u_mcu_build_uni_sta_rec_cmd(&DevCtx->McuSeq, &sta, cmdBuf, sizeof(cmdBuf), &cmdLen, &seq) == MT_OK) {
        (void)Mt7921uUsbSendPrebuiltMcuCmdSync(DevCtx, cmdBuf, cmdLen, seq, TRUE);
    }
}

static NTSTATUS
Mt7921uHandleTaskConnect(
    _In_ PMT7921U_DEVICE_CONTEXT DevCtx,
    _In_ uint16_t PortId,
    _In_reads_bytes_(TlvLen) const uint8_t *Tlvs,
    _In_ size_t TlvLen
)
{
    mt7921u_connect_params_t conn;
    uint8_t authFrame[128];
    size_t authLen = 0;
    uint8_t cmdBuf[256];
    size_t cmdLen = 0;
    uint8_t seq = 0;
    KIRQL oldIrql;

    if (mt_wdi_decode_connect_request(Tlvs, TlvLen, &conn) != MT_OK) {
        return STATUS_INVALID_PARAMETER;
    }

    /* Resolve BSSID / channel from cached scan results when omitted by OS */
    KeAcquireSpinLock(&DevCtx->ScanLock, &oldIrql);
    const mt7921u_parsed_bss_t *cached = conn.has_bssid
        ? mt7921u_bss_cache_find_bssid(&DevCtx->BssCache, conn.bssid)
        : mt7921u_bss_cache_find_ssid(&DevCtx->BssCache, conn.ssid, conn.ssid_len);
    if (cached != NULL) {
        if (!conn.has_bssid) {
            RtlCopyMemory(conn.bssid, cached->bssid, 6u);
            conn.has_bssid = true;
        }
        if (conn.channel_num == 0u) {
            conn.band = cached->band;
            conn.channel_num = cached->channel_num;
        }
        conn.beacon_interval_tu = cached->beacon_interval_tu;
    }
    KeReleaseSpinLock(&DevCtx->ScanLock, oldIrql);

    if (!conn.has_bssid || conn.channel_num == 0u) {
        return STATUS_OBJECT_NAME_NOT_FOUND;
    }

    /* Tune radio to target AP channel */
    mt7921u_chan_switch_params_t chsw;
    RtlZeroMemory(&chsw, sizeof(chsw));
    chsw.control_ch = conn.channel_num;
    chsw.center_ch = conn.channel_num;
    chsw.bw = MT_CMD_CBW_20MHZ;
    chsw.tx_streams = (DevCtx->NicCap.nss > 0u) ? DevCtx->NicCap.nss : 2u;
    chsw.rx_streams = chsw.tx_streams;
    chsw.switch_reason = MT_CH_SWITCH_NORMAL;
    chsw.channel_band = (conn.band == MT_BAND_6GHZ) ? 2u : (uint8_t)conn.band;

    if (mt7921u_mcu_build_channel_switch_cmd(&DevCtx->McuSeq, &chsw, cmdBuf, sizeof(cmdBuf), &cmdLen, &seq) == MT_OK) {
        (void)Mt7921uUsbSendPrebuiltMcuCmdSync(DevCtx, cmdBuf, cmdLen, seq, TRUE);
    }

    KeAcquireSpinLock(&DevCtx->MlmeLock, &oldIrql);
    DevCtx->ConnectPortId = PortId;
    mt_status_t st = mt7921u_mlme_start_connect(&DevCtx->Mlme, &conn, authFrame, sizeof(authFrame), &authLen);
    KeReleaseSpinLock(&DevCtx->MlmeLock, oldIrql);
    if (st != MT_OK) {
        return STATUS_INVALID_PARAMETER;
    }

    Mt7921uProgramBssAndSta(DevCtx, TRUE, MT_CONN_STATE_CONNECT);
    return Mt7921uSendRawMgmtFrame(DevCtx, authFrame, authLen);
}

static NTSTATUS
Mt7921uHandleTaskDisconnect(
    _In_ PMT7921U_DEVICE_CONTEXT DevCtx
)
{
    uint8_t deauthFrame[64];
    size_t deauthLen = 0;
    KIRQL oldIrql;

    KeAcquireSpinLock(&DevCtx->MlmeLock, &oldIrql);
    mt_status_t st = mt7921u_mlme_disconnect(
        &DevCtx->Mlme,
        MT_WLAN_REASON_DEAUTH_LEAVING,
        deauthFrame,
        sizeof(deauthFrame),
        &deauthLen
    );
    KeReleaseSpinLock(&DevCtx->MlmeLock, oldIrql);

    if (st == MT_OK && deauthLen > 0u) {
        (void)Mt7921uSendRawMgmtFrame(DevCtx, deauthFrame, deauthLen);
    }
    Mt7921uProgramBssAndSta(DevCtx, FALSE, MT_CONN_STATE_DISCONNECT);
    return STATUS_SUCCESS;
}

static NTSTATUS
Mt7921uHandleCipherKeys(
    _In_ PMT7921U_DEVICE_CONTEXT DevCtx,
    _In_ BOOLEAN IsInstall,
    _In_reads_bytes_(TlvLen) const uint8_t *Tlvs,
    _In_ size_t TlvLen
)
{
    mt7921u_cipher_key_params_t key;
    uint8_t cmdBuf[256];
    size_t cmdLen = 0;
    uint8_t seq = 0;
    uint8_t gtkCopy[16];
    uint8_t gtkId = 0;
    BOOLEAN hasGtk = FALSE;
    KIRQL oldIrql;

    if (mt_wdi_decode_cipher_key_req(Tlvs, TlvLen, IsInstall ? true : false, &key) != MT_OK) {
        return STATUS_INVALID_PARAMETER;
    }

    KeAcquireSpinLock(&DevCtx->MlmeLock, &oldIrql);
    if (IsInstall && !key.is_pairwise && key.cipher_id == MT_MCU_CIPHER_AES_CCMP && key.key_len == 16u) {
        RtlCopyMemory(DevCtx->Mlme.gtk_key, key.key, 16u);
        DevCtx->Mlme.gtk_key_id = key.key_id;
        DevCtx->Mlme.has_gtk = true;
    }
    if (DevCtx->Mlme.has_gtk) {
        RtlCopyMemory(gtkCopy, DevCtx->Mlme.gtk_key, 16u);
        gtkId = DevCtx->Mlme.gtk_key_id;
        hasGtk = TRUE;
    }
    if (IsInstall && key.is_pairwise) {
        DevCtx->Mlme.port_authorized = true;
    }
    KeReleaseSpinLock(&DevCtx->MlmeLock, oldIrql);

    uint16_t targetWcid = key.is_pairwise ? MT_MLME_PEER_WCID : MT_MLME_BMC_WCID;
    if (mt7921u_mcu_build_uni_sta_key_cmd(
            &DevCtx->McuSeq,
            0u,
            targetWcid,
            &key,
            hasGtk ? gtkCopy : NULL,
            gtkId,
            cmdBuf,
            sizeof(cmdBuf),
            &cmdLen,
            &seq) != MT_OK) {
        return STATUS_INVALID_PARAMETER;
    }

    NTSTATUS status = Mt7921uUsbSendPrebuiltMcuCmdSync(DevCtx, cmdBuf, cmdLen, seq, TRUE);
    if (NT_SUCCESS(status) && IsInstall && key.is_pairwise) {
        Mt7921uProgramBssAndSta(DevCtx, TRUE, MT_CONN_STATE_PORT_SECURE);
    }
    return status;
}

_Use_decl_annotations_
VOID
Mt7921uEvtMlmeWorkItem(
    WDFWORKITEM WorkItem
)
{
    WDFDEVICE device = (WDFDEVICE)WdfWorkItemGetParentObject(WorkItem);
    PMT7921U_DEVICE_CONTEXT devCtx = Mt7921uGetDeviceContext(device);
    mt7921u_mlme_event_out_t evt;
    uint8_t bssid[6];
    uint8_t reqBody[MT_MLME_MAX_MGMT_FRAME];
    size_t reqBodyLen = 0;
    uint16_t portId;
    BOOLEAN hasEvt = FALSE;
    KIRQL oldIrql;

    KeAcquireSpinLock(&devCtx->MlmeLock, &oldIrql);
    if (devCtx->HasPendingMlmeEvent) {
        evt = devCtx->PendingMlmeEvent;
        devCtx->HasPendingMlmeEvent = FALSE;
        RtlCopyMemory(bssid, devCtx->Mlme.bssid, 6u);
        reqBodyLen = devCtx->Mlme.last_assoc_req_body_len;
        if (reqBodyLen > 0u) {
            RtlCopyMemory(reqBody, devCtx->Mlme.last_assoc_req_body, reqBodyLen);
        }
        portId = devCtx->ConnectPortId;
        hasEvt = TRUE;
    }
    KeReleaseSpinLock(&devCtx->MlmeLock, oldIrql);

    if (!hasEvt) {
        return;
    }

    if (evt.action == MT_MLME_ACT_SEND_ASSOC_REQ && evt.tx_frame_len > 0u) {
        (void)Mt7921uSendRawMgmtFrame(devCtx, evt.tx_frame, evt.tx_frame_len);
        return;
    }

    if (evt.action == MT_MLME_ACT_ASSOC_SUCCEEDED || evt.action == MT_MLME_ACT_ASSOC_FAILED) {
        BOOLEAN ok = (evt.action == MT_MLME_ACT_ASSOC_SUCCEEDED);
        if (ok) {
            Mt7921uProgramBssAndSta(devCtx, TRUE, MT_CONN_STATE_CONNECT);
        } else {
            Mt7921uProgramBssAndSta(devCtx, FALSE, MT_CONN_STATE_DISCONNECT);
        }

        uint8_t *indBuf = (uint8_t *)ExAllocatePool2(POOL_FLAG_NON_PAGED, 2560, MT7921U_POOL_TAG);
        if (indBuf != NULL) {
            size_t indLen = 0;
            if (mt_wdi_build_assoc_result_indication(
                    portId,
                    bssid,
                    ok ? NDIS_STATUS_SUCCESS : NDIS_STATUS_FAILURE,
                    evt.status_or_reason,
                    reqBodyLen > 0u ? reqBody : NULL,
                    reqBodyLen,
                    evt.assoc_resp_body_len > 0u ? evt.assoc_resp_body : NULL,
                    evt.assoc_resp_body_len,
                    indBuf,
                    2560,
                    &indLen) == MT_OK) {
                WifiDeviceReceiveIndication(
                    devCtx->WdfDevice,
                    NDIS_STATUS_WDI_INDICATION_ASSOCIATION_RESULT,
                    indBuf,
                    (UINT)indLen
                );
            }
            ExFreePoolWithTag(indBuf, MT7921U_POOL_TAG);
        }
        return;
    }

    if (evt.action == MT_MLME_ACT_PEER_DISCONNECTED) {
        Mt7921uProgramBssAndSta(devCtx, FALSE, MT_CONN_STATE_DISCONNECT);
        uint8_t indBuf[64];
        size_t indLen = 0;
        if (mt_wdi_build_disassociation_indication(
                portId,
                bssid,
                evt.status_or_reason,
                indBuf,
                sizeof(indBuf),
                &indLen) == MT_OK) {
            WifiDeviceReceiveIndication(
                devCtx->WdfDevice,
                NDIS_STATUS_WDI_INDICATION_DISASSOCIATION,
                indBuf,
                (UINT)indLen
            );
        }
    }
}

_Use_decl_annotations_
VOID
Mt7921uOnRxMgmtFrame(
    PMT7921U_DEVICE_CONTEXT DevCtx,
    const mt7921u_rxd_info_t *RxdInfo,
    const uint8_t *Frame,
    size_t FrameLen
)
{
    mt7921u_parsed_bss_t parsed;
    mt_band_id_t band = (RxdInfo->channel_num <= 14u) ? MT_BAND_2GHZ : MT_BAND_5GHZ;
    int8_t rssi = RxdInfo->has_rssi ? RxdInfo->chain_rssi_dbm[0] : -75;
    KIRQL oldIrql;

    /* 1. Beacon / Probe Response -> BSS scan cache */
    if (mt7921u_parse_mgmt_beacon_or_probe(Frame, FrameLen, band, RxdInfo->channel_num, rssi, &parsed) == MT_OK) {
        KeAcquireSpinLock(&DevCtx->ScanLock, &oldIrql);
        (void)mt7921u_bss_cache_upsert(&DevCtx->BssCache, &parsed);
        KeReleaseSpinLock(&DevCtx->ScanLock, oldIrql);
        return;
    }

    /* 2. Auth / AssocResp / Deauth / Disassoc -> Station MLME */
    mt7921u_mlme_event_out_t mlmeEvt;
    BOOLEAN enqueueMlme = FALSE;

    KeAcquireSpinLock(&DevCtx->MlmeLock, &oldIrql);
    if (mt7921u_mlme_handle_rx_mgmt(&DevCtx->Mlme, Frame, FrameLen, &mlmeEvt) == MT_OK &&
        mlmeEvt.action != MT_MLME_ACT_NONE) {
        DevCtx->PendingMlmeEvent = mlmeEvt;
        DevCtx->HasPendingMlmeEvent = TRUE;
        enqueueMlme = TRUE;
    }
    KeReleaseSpinLock(&DevCtx->MlmeLock, oldIrql);

    if (enqueueMlme && DevCtx->MlmeWorkItem != NULL) {
        WdfWorkItemEnqueue(DevCtx->MlmeWorkItem);
    }
}

_Use_decl_annotations_
VOID
Mt7921uOnScanDoneEvent(
    PMT7921U_DEVICE_CONTEXT DevCtx,
    const mt7921u_scan_done_info_t *ScanDone
)
{
    KIRQL oldIrql;
    BOOLEAN shouldEnqueue = FALSE;

    UNREFERENCED_PARAMETER(ScanDone);

    KeAcquireSpinLock(&DevCtx->ScanLock, &oldIrql);
    if (DevCtx->ScanInProgress) {
        shouldEnqueue = TRUE;
    }
    KeReleaseSpinLock(&DevCtx->ScanLock, oldIrql);

    if (shouldEnqueue && DevCtx->ScanCompleteWorkItem != NULL) {
        WdfWorkItemEnqueue(DevCtx->ScanCompleteWorkItem);
    }
}

_Use_decl_annotations_
VOID
Mt7921uEvtScanCompleteWorkItem(
    WDFWORKITEM WorkItem
)
{
    WDFDEVICE device = (WDFDEVICE)WdfWorkItemGetParentObject(WorkItem);
    PMT7921U_DEVICE_CONTEXT devCtx = Mt7921uGetDeviceContext(device);
    mt7921u_bss_cache_t *snapshot;
    uint8_t *indBuf;
    size_t indLen = 0;
    uint32_t entriesWritten = 0;
    uint16_t portId;
    KIRQL oldIrql;

    snapshot = (mt7921u_bss_cache_t *)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*snapshot), MT7921U_POOL_TAG);
    indBuf = (uint8_t *)ExAllocatePool2(POOL_FLAG_NON_PAGED, 32768, MT7921U_POOL_TAG);

    KeAcquireSpinLock(&devCtx->ScanLock, &oldIrql);
    portId = devCtx->ScanPortId;
    devCtx->ScanInProgress = FALSE;
    if (snapshot != NULL) {
        *snapshot = devCtx->BssCache;
    }
    KeReleaseSpinLock(&devCtx->ScanLock, oldIrql);

    if (snapshot != NULL && indBuf != NULL && snapshot->count > 0u) {
        if (mt_wdi_build_bss_entry_list_indication(
                portId,
                snapshot,
                indBuf,
                32768,
                &indLen,
                &entriesWritten) == MT_OK && entriesWritten > 0u) {
            WifiDeviceReceiveIndication(
                devCtx->WdfDevice,
                NDIS_STATUS_WDI_INDICATION_BSS_ENTRY_LIST,
                indBuf,
                (UINT)indLen
            );
        }
    }

    uint8_t doneBuf[MT_WDI_MSG_HDR_SIZE];
    size_t doneLen = 0;
    if (mt_wdi_build_scan_complete_indication(portId, NDIS_STATUS_SUCCESS, doneBuf, sizeof(doneBuf), &doneLen) == MT_OK) {
        WifiDeviceReceiveIndication(
            devCtx->WdfDevice,
            NDIS_STATUS_WDI_INDICATION_SCAN_COMPLETE,
            doneBuf,
            (UINT)doneLen
        );
    }

    if (snapshot != NULL) {
        ExFreePoolWithTag(snapshot, MT7921U_POOL_TAG);
    }
    if (indBuf != NULL) {
        ExFreePoolWithTag(indBuf, MT7921U_POOL_TAG);
    }
}

_Use_decl_annotations_
NTSTATUS
Mt7921uEvtWifiDeviceCreateAdapter(
    WDFDEVICE Device,
    NETADAPTER_INIT *AdapterInit
)
{
    PMT7921U_DEVICE_CONTEXT devCtx = Mt7921uGetDeviceContext(Device);
    WDF_OBJECT_ATTRIBUTES adapterAttrs;
    NET_ADAPTER_DATAPATH_CALLBACKS datapathCallbacks;
    WIFI_ADAPTER_TX_DEMUX txDemux;
    NETADAPTER netAdapter = NULL;
    PMT7921U_ADAPTER_CONTEXT adapterCtx;
    NTSTATUS status;

    NET_ADAPTER_DATAPATH_CALLBACKS_INIT(
        &datapathCallbacks,
        Mt7921uEvtAdapterCreateTxQueue,
        Mt7921uEvtAdapterCreateRxQueue
    );
    NetAdapterInitSetDatapathCallbacks(AdapterInit, &datapathCallbacks);

    /* Configure WMM TID TX demux on AdapterInit before NetAdapterCreate */
    WIFI_ADAPTER_TX_DEMUX_INIT_WMMINFO(&txDemux);
    WifiAdapterInitAddTxDemux(AdapterInit, &txDemux);

    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&adapterAttrs, MT7921U_ADAPTER_CONTEXT);
    status = NetAdapterCreate(AdapterInit, &adapterAttrs, &netAdapter);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    adapterCtx = Mt7921uGetAdapterContext(netAdapter);
    RtlZeroMemory(adapterCtx, sizeof(*adapterCtx));
    adapterCtx->NetAdapter = netAdapter;
    adapterCtx->DeviceCtx = devCtx;

    status = WifiAdapterInitialize(netAdapter);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    if (devCtx->NicCap.has_mac_addr) {
        NET_ADAPTER_LINK_LAYER_ADDRESS macAddr;
        NET_ADAPTER_LINK_LAYER_ADDRESS_INIT(&macAddr, 6, devCtx->NicCap.mac_addr);
        NetAdapterSetPermanentLinkLayerAddress(netAdapter, &macAddr);
        NetAdapterSetCurrentLinkLayerAddress(netAdapter, &macAddr);
    }

    status = NetAdapterStart(netAdapter);
    if (NT_SUCCESS(status)) {
        adapterCtx->AdapterStarted = TRUE;
    }

    return status;
}

_Use_decl_annotations_
VOID
Mt7921uEvtWifiDeviceSendCommand(
    WDFDEVICE Device,
    WIFIREQUEST SendRequest
)
{
    PMT7921U_DEVICE_CONTEXT devCtx = Mt7921uGetDeviceContext(Device);
    UINT16 messageId = WifiRequestGetMessageId(SendRequest);
    UINT inLen = 0;
    const uint8_t *inBuf = (const uint8_t *)WifiRequestGetInOutBuffer(SendRequest, &inLen, NULL);
    mt_wdi_msg_hdr_t reqHdr;
    const uint8_t *tlvs = NULL;
    size_t tlvLen = 0;
    NTSTATUS status = STATUS_SUCCESS;

    if (inBuf == NULL || mt_wdi_parse_msg_hdr(inBuf, inLen, &reqHdr) != MT_OK) {
        WifiRequestComplete(SendRequest, STATUS_INVALID_PARAMETER, 0);
        return;
    }

    tlvs = inBuf + MT_WDI_MSG_HDR_SIZE;
    tlvLen = (size_t)inLen - MT_WDI_MSG_HDR_SIZE;

    switch (messageId) {
    case WDI_TASK_OPEN:
        devCtx->DeviceOpened = TRUE;
        Mt7921uCompleteWdiRequest(SendRequest, &reqHdr, NDIS_STATUS_SUCCESS, STATUS_SUCCESS);
        return;

    case WDI_TASK_CLOSE:
        devCtx->DeviceOpened = FALSE;
        Mt7921uCompleteWdiRequest(SendRequest, &reqHdr, NDIS_STATUS_SUCCESS, STATUS_SUCCESS);
        return;

    case WDI_TASK_SCAN:
        status = Mt7921uHandleTaskScan(devCtx, reqHdr.port_id, tlvs, tlvLen);
        Mt7921uCompleteWdiRequest(
            SendRequest,
            &reqHdr,
            NT_SUCCESS(status) ? NDIS_STATUS_SUCCESS : NDIS_STATUS_FAILURE,
            status
        );
        return;

    case WDI_TASK_CONNECT:
        status = Mt7921uHandleTaskConnect(devCtx, reqHdr.port_id, tlvs, tlvLen);
        Mt7921uCompleteWdiRequest(
            SendRequest,
            &reqHdr,
            NT_SUCCESS(status) ? NDIS_STATUS_SUCCESS : NDIS_STATUS_FAILURE,
            status
        );
        return;

    case WDI_TASK_DISCONNECT:
        status = Mt7921uHandleTaskDisconnect(devCtx);
        Mt7921uCompleteWdiRequest(
            SendRequest,
            &reqHdr,
            NT_SUCCESS(status) ? NDIS_STATUS_SUCCESS : NDIS_STATUS_FAILURE,
            status
        );
        return;

    case WDI_SET_ADD_CIPHER_KEYS:
        status = Mt7921uHandleCipherKeys(devCtx, TRUE, tlvs, tlvLen);
        Mt7921uCompleteWdiRequest(
            SendRequest,
            &reqHdr,
            NT_SUCCESS(status) ? NDIS_STATUS_SUCCESS : NDIS_STATUS_FAILURE,
            status
        );
        return;

    case WDI_SET_DELETE_CIPHER_KEYS:
        status = Mt7921uHandleCipherKeys(devCtx, FALSE, tlvs, tlvLen);
        Mt7921uCompleteWdiRequest(
            SendRequest,
            &reqHdr,
            NT_SUCCESS(status) ? NDIS_STATUS_SUCCESS : NDIS_STATUS_FAILURE,
            status
        );
        return;

    case WDI_TASK_SET_RADIO_STATE:
        status = Mt7921uHandleSetRadioState(devCtx, reqHdr.port_id, tlvs, tlvLen);
        Mt7921uCompleteWdiRequest(
            SendRequest,
            &reqHdr,
            NT_SUCCESS(status) ? NDIS_STATUS_SUCCESS : NDIS_STATUS_FAILURE,
            status
        );
        return;

    case WDI_SET_POWER_STATE:
        status = Mt7921uHandleSetPowerState(devCtx, tlvs, tlvLen);
        Mt7921uCompleteWdiRequest(
            SendRequest,
            &reqHdr,
            NT_SUCCESS(status) ? NDIS_STATUS_SUCCESS : NDIS_STATUS_FAILURE,
            status
        );
        return;

    case WDI_SET_PRIVACY_EXEMPTION_LIST:
        status = (mt_wdi_decode_privacy_exemption_list(tlvs, tlvLen, &devCtx->PrivacyExemptions) == MT_OK)
            ? STATUS_SUCCESS
            : STATUS_INVALID_PARAMETER;
        Mt7921uCompleteWdiRequest(
            SendRequest,
            &reqHdr,
            NT_SUCCESS(status) ? NDIS_STATUS_SUCCESS : NDIS_STATUS_INVALID_DATA,
            status
        );
        return;

    case WDI_SET_MULTICAST_LIST:
        status = (mt_wdi_decode_multicast_list(tlvs, tlvLen, &devCtx->MulticastList) == MT_OK)
            ? STATUS_SUCCESS
            : STATUS_INVALID_PARAMETER;
        Mt7921uCompleteWdiRequest(
            SendRequest,
            &reqHdr,
            NT_SUCCESS(status) ? NDIS_STATUS_SUCCESS : NDIS_STATUS_INVALID_DATA,
            status
        );
        return;

    case WDI_SET_RECEIVE_PACKET_FILTER:
        status = Mt7921uHandleSetPacketFilter(devCtx, tlvs, tlvLen);
        Mt7921uCompleteWdiRequest(
            SendRequest,
            &reqHdr,
            NT_SUCCESS(status) ? NDIS_STATUS_SUCCESS : NDIS_STATUS_FAILURE,
            status
        );
        return;

    default:
        KdPrintEx((DPFLTR_IHVNETWORK_ID, DPFLTR_INFO_LEVEL,
            "mt7921u: Unhandled WDI command 0x%04X\n",
            messageId));
        Mt7921uCompleteWdiRequest(SendRequest, &reqHdr, NDIS_STATUS_NOT_SUPPORTED, STATUS_NOT_SUPPORTED);
        return;
    }
}
