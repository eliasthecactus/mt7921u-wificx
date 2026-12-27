/*
 * SPDX-License-Identifier: BSD-3-Clause
 * The WiFiCx adapter, the commands of the OS and the messages to it.
 *
 * A property command ends with its completion (M3). A task is only accepted by the completion; its
 * result follows as an indication (M4) that repeats the header of the command. An M4 must never
 * overtake its M3, and there is none when the M3 reported a failure.
 *
 * Everything here runs at PASSIVE_LEVEL, with StateLock held except where noted.
 */

#include "driver.h"

/* The portable code has its own copies of the WDI constants. They must not drift apart. */
C_ASSERT(MT_WDI_MSG_SCAN == WDI_TASK_SCAN);
C_ASSERT(MT_WDI_MSG_CONNECT == WDI_TASK_CONNECT);
C_ASSERT(MT_WDI_MSG_ROAM == WDI_TASK_ROAM);
C_ASSERT(MT_WDI_MSG_DISCONNECT == WDI_TASK_DISCONNECT);
C_ASSERT(MT_WDI_MSG_DOT11_RESET == WDI_TASK_DOT11_RESET);
C_ASSERT(MT_WDI_MSG_SET_RADIO_STATE == WDI_TASK_SET_RADIO_STATE);
C_ASSERT(MT_WDI_MSG_CHANGE_OPERATION_MODE == WDI_TASK_CHANGE_OPERATION_MODE);
C_ASSERT(MT_WDI_MSG_ABORT_TASK == WDI_ABORT_TASK);
C_ASSERT(MT_WDI_MSG_SET_SAE_AUTH_PARAMS == WDI_SET_SAE_AUTH_PARAMS);
C_ASSERT(MT_WDI_MSG_SET_ADAPTER_CONFIGURATION == WDI_SET_ADAPTER_CONFIGURATION);
C_ASSERT(MT_WDI_MSG_GET_STATISTICS == WDI_GET_STATISTICS);
C_ASSERT(MT_WDI_MSG_GET_BSS_ENTRY_LIST == WDI_GET_BSS_ENTRY_LIST);
C_ASSERT(MT_WDI_IND_SCAN_COMPLETE == WDI_INDICATION_SCAN_COMPLETE);
C_ASSERT(MT_WDI_IND_CONNECT_COMPLETE == WDI_INDICATION_CONNECT_COMPLETE);
C_ASSERT(MT_WDI_IND_ROAM_COMPLETE == WDI_INDICATION_ROAM_COMPLETE);
C_ASSERT(MT_WDI_IND_DISCONNECT_COMPLETE == WDI_INDICATION_DISCONNECT_COMPLETE);
C_ASSERT(MT_WDI_IND_SET_RADIO_STATE_COMPLETE == WDI_INDICATION_SET_RADIO_STATE_COMPLETE);
C_ASSERT(MT_WDI_IND_DOT11_RESET_COMPLETE == WDI_INDICATION_DOT11_RESET_COMPLETE);
C_ASSERT(MT_WDI_IND_ASSOCIATION_RESULT == WDI_INDICATION_ASSOCIATION_RESULT);
C_ASSERT(MT_WDI_IND_DISASSOCIATION == WDI_INDICATION_DISASSOCIATION);
C_ASSERT(MT_WDI_IND_BSS_ENTRY_LIST == WDI_INDICATION_BSS_ENTRY_LIST);
C_ASSERT(MT_WDI_IND_LINK_STATE_CHANGE == WDI_INDICATION_LINK_STATE_CHANGE);
C_ASSERT(MT_WDI_IND_SAE_AUTH_PARAMS_NEEDED == WDI_INDICATION_SAE_AUTH_PARAMS_NEEDED);

/* ------------------------------------------------------------------ */
/* Messages to the OS                                                  */
/* ------------------------------------------------------------------ */

/* Send the message that a builder has put into Sta->IndBuf. */
_Use_decl_annotations_
VOID
Mt7921uIndicate(
    PMT7921U_DEVICE_CONTEXT DevCtx,
    uint32_t MessageId,
    mt_status_t BuildStatus,
    size_t Len
)
{
    WDF_OBJECT_ATTRIBUTES attrs;
    WDFMEMORY memory;
    PVOID buffer;

    if (BuildStatus != MT_OK || Len == 0) {
        Mt7921uTrace(DPFLTR_ERROR_LEVEL, "Cannot build indication %u: %d\n", MessageId, (int)BuildStatus);
        return;
    }
    WDF_OBJECT_ATTRIBUTES_INIT(&attrs);
    attrs.ParentObject = DevCtx->WdfDevice;
    NTSTATUS status = WdfMemoryCreate(&attrs, NonPagedPoolNx, MT7921U_POOL_TAG, Len, &memory, &buffer);
    if (!NT_SUCCESS(status)) {
        Mt7921uTrace(DPFLTR_ERROR_LEVEL, "No memory for indication %u\n", MessageId);
        return;
    }
    RtlCopyMemory(buffer, DevCtx->Sta->IndBuf, Len);
    WifiDeviceReceiveIndication(DevCtx->WdfDevice, (UINT16)MessageId, memory);
    WdfObjectDelete(memory);
}

_Use_decl_annotations_
VOID
Mt7921uCompleteTask(
    PMT7921U_DEVICE_CONTEXT DevCtx,
    PMT7921U_TASK Task,
    NTSTATUS Status
)
{
    PMT7921U_STATION sta = DevCtx->Sta;
    size_t len = 0;

    if (!Task->Active) {
        return;
    }
    Task->Active = FALSE;
    mt_status_t st = mt_wdi_build_simple_response(
        &Task->Header, (uint32_t)Status, sta->IndBuf, sizeof(sta->IndBuf), &len);
    Mt7921uIndicate(DevCtx, Task->MessageId, st, len);
}

/* M3 without a payload. The buffer of the request is gone afterwards. */
static VOID
Mt7921uRespond(
    _In_ WIFIREQUEST Request,
    _In_ const mt_wdi_msg_hdr_t *Header,
    _In_ NTSTATUS Status
)
{
    UINT inLen = 0;
    UINT outCap = 0;
    size_t len = 0;
    uint8_t *buf = (uint8_t *)WifiRequestGetInOutBuffer(Request, &inLen, &outCap);

    if (NT_SUCCESS(Status) &&
        (buf == NULL || mt_wdi_build_simple_response(Header, (uint32_t)Status, buf, outCap, &len) != MT_OK)) {
        WifiRequestSetBytesNeeded(Request, MT_WDI_MSG_HDR_SIZE);
        Status = STATUS_BUFFER_OVERFLOW;
        len = 0;
    }
    WifiRequestComplete(Request, Status, (UINT)len);
}

/* M3 with the payload that a builder has put into Sta->IndBuf. */
static VOID
Mt7921uRespondData(
    _In_ PMT7921U_DEVICE_CONTEXT DevCtx,
    _In_ WIFIREQUEST Request,
    _In_ mt_status_t BuildStatus,
    _In_ size_t Len
)
{
    UINT inLen = 0;
    UINT outCap = 0;
    uint8_t *buf = (uint8_t *)WifiRequestGetInOutBuffer(Request, &inLen, &outCap);

    if (BuildStatus != MT_OK || buf == NULL) {
        WifiRequestComplete(Request, STATUS_UNSUCCESSFUL, 0);
    } else if (Len > outCap) {
        WifiRequestSetBytesNeeded(Request, (UINT)Len);
        WifiRequestComplete(Request, STATUS_BUFFER_OVERFLOW, 0); /* asks for a larger buffer */
    } else {
        RtlCopyMemory(buf, DevCtx->Sta->IndBuf, Len);
        WifiRequestComplete(Request, STATUS_SUCCESS, (UINT)Len);
    }
}

/* Remember the header and accept the task. */
static VOID
Mt7921uAcceptTask(
    _In_ WIFIREQUEST Request,
    _In_ const mt_wdi_msg_hdr_t *Header,
    _In_ uint32_t CompletionId,
    _Out_ PMT7921U_TASK Task
)
{
    Task->Header = *Header;
    Task->MessageId = CompletionId;
    Task->Active = TRUE;
    Mt7921uRespond(Request, Header, STATUS_SUCCESS);
}

static NTSTATUS
Mt7921uFromMtStatus(
    _In_ mt_status_t Status
)
{
    return (Status == MT_OK) ? STATUS_SUCCESS
         : (Status == MT_ERR_UNSUPPORTED) ? STATUS_NOT_SUPPORTED : STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Tasks                                                               */
/* ------------------------------------------------------------------ */

static VOID
Mt7921uTaskScan(
    _In_ PMT7921U_DEVICE_CONTEXT DevCtx,
    _In_ WIFIREQUEST Request,
    _In_ const mt_wdi_msg_hdr_t *Header,
    _In_reads_bytes_(TlvLen) const uint8_t *Tlvs,
    _In_ size_t TlvLen
)
{
    PMT7921U_STATION sta = DevCtx->Sta;
    NTSTATUS status;

    if (!DevCtx->SoftwareRadioOn) {
        status = STATUS_INVALID_DEVICE_STATE;
    } else if (sta->ScanTask.Active || sta->ConnectTask.Active) {
        status = STATUS_DEVICE_BUSY; /* the request parameters and the radio are in use */
    } else {
        status = Mt7921uFromMtStatus(mt_wdi_decode_scan_request(Tlvs, TlvLen, &sta->ScanReq));
    }
    if (!NT_SUCCESS(status)) {
        Mt7921uRespond(Request, Header, status);
        return;
    }
    Mt7921uAcceptTask(Request, Header, MT_WDI_IND_SCAN_COMPLETE, &sta->ScanTask);
    Mt7921uScanStart(DevCtx);
}

static VOID
Mt7921uTaskConnect(
    _In_ PMT7921U_DEVICE_CONTEXT DevCtx,
    _In_ WIFIREQUEST Request,
    _In_ const mt_wdi_msg_hdr_t *Header,
    _In_ uint32_t CompletionId,
    _In_reads_bytes_(TlvLen) const uint8_t *Tlvs,
    _In_ size_t TlvLen
)
{
    PMT7921U_STATION sta = DevCtx->Sta;
    NTSTATUS status;

    if (!DevCtx->SoftwareRadioOn) {
        status = STATUS_INVALID_DEVICE_STATE;
    } else if (sta->ConnectTask.Active) {
        status = STATUS_DEVICE_BUSY;
    } else {
        status = Mt7921uFromMtStatus(mt_wdi_decode_connect_request(Tlvs, TlvLen, &sta->ConnectParams));
    }
    if (!NT_SUCCESS(status)) {
        Mt7921uRespond(Request, Header, status);
        return;
    }
    Mt7921uAcceptTask(Request, Header, CompletionId, &sta->ConnectTask);
    Mt7921uConnectStart(DevCtx);
}

static VOID
Mt7921uTaskDisconnect(
    _In_ PMT7921U_DEVICE_CONTEXT DevCtx,
    _In_ WIFIREQUEST Request,
    _In_ const mt_wdi_msg_hdr_t *Header,
    _In_reads_bytes_(TlvLen) const uint8_t *Tlvs,
    _In_ size_t TlvLen
)
{
    mt_wdi_disconnect_req_t req;
    MT7921U_TASK task;

    if (mt_wdi_decode_disconnect(Tlvs, TlvLen, &req) != MT_OK) {
        Mt7921uRespond(Request, Header, STATUS_INVALID_PARAMETER);
        return;
    }
    Mt7921uAcceptTask(Request, Header, MT_WDI_IND_DISCONNECT_COMPLETE, &task);
    Mt7921uConnectAbort(DevCtx, STATUS_CANCELLED, MT_WDI_ASSOC_STATUS_ABORTED);
    Mt7921uStationDisconnect(DevCtx, req.reason_code, MT_WDI_ASSOC_STATUS_BY_HOST);
    Mt7921uCompleteTask(DevCtx, &task, STATUS_SUCCESS);
}

static VOID
Mt7921uTaskSetRadioState(
    _In_ PMT7921U_DEVICE_CONTEXT DevCtx,
    _In_ WIFIREQUEST Request,
    _In_ const mt_wdi_msg_hdr_t *Header,
    _In_reads_bytes_(TlvLen) const uint8_t *Tlvs,
    _In_ size_t TlvLen
)
{
    PMT7921U_STATION sta = DevCtx->Sta;
    mt_wdi_radio_state_req_t req;
    MT7921U_TASK task;
    NTSTATUS status = STATUS_SUCCESS;
    size_t len = 0;

    if (mt_wdi_decode_set_radio_state(Tlvs, TlvLen, &req) != MT_OK) {
        Mt7921uRespond(Request, Header, STATUS_INVALID_PARAMETER);
        return;
    }
    Mt7921uAcceptTask(Request, Header, MT_WDI_IND_SET_RADIO_STATE_COMPLETE, &task);

    if (!req.software_radio_on) {
        Mt7921uScanFinish(DevCtx, STATUS_CANCELLED, TRUE);
        Mt7921uConnectAbort(DevCtx, STATUS_CANCELLED, MT_WDI_ASSOC_STATUS_RADIO_OFF);
        Mt7921uStationDisconnect(DevCtx, MT_WLAN_REASON_DEAUTH_LEAVING, MT_WDI_ASSOC_STATUS_RADIO_OFF);
    }
    if ((req.software_radio_on ? TRUE : FALSE) != DevCtx->SoftwareRadioOn) {
        status = Mt7921uSetMacEnable(DevCtx, req.software_radio_on ? TRUE : FALSE);
        if (NT_SUCCESS(status)) {
            DevCtx->SoftwareRadioOn = req.software_radio_on ? TRUE : FALSE;
        }
    }

    mt_status_t st = mt_wdi_build_radio_status_indication(
        Header->port_id, true, DevCtx->SoftwareRadioOn != FALSE, sta->IndBuf, sizeof(sta->IndBuf), &len);
    Mt7921uIndicate(DevCtx, MT_WDI_IND_RADIO_STATUS, st, len);
    Mt7921uCompleteTask(DevCtx, &task, status);
}

static VOID
Mt7921uTaskDot11Reset(
    _In_ PMT7921U_DEVICE_CONTEXT DevCtx,
    _In_ WIFIREQUEST Request,
    _In_ const mt_wdi_msg_hdr_t *Header,
    _In_reads_bytes_(TlvLen) const uint8_t *Tlvs,
    _In_ size_t TlvLen
)
{
    mt_wdi_dot11_reset_req_t req;
    MT7921U_TASK task;
    NTSTATUS status = STATUS_SUCCESS;
    KIRQL oldIrql;

    if (mt_wdi_decode_dot11_reset(Tlvs, TlvLen, &req) != MT_OK) {
        Mt7921uRespond(Request, Header, STATUS_INVALID_PARAMETER);
        return;
    }
    Mt7921uAcceptTask(Request, Header, MT_WDI_IND_DOT11_RESET_COMPLETE, &task);

    Mt7921uScanFinish(DevCtx, STATUS_CANCELLED, TRUE);
    Mt7921uConnectAbort(DevCtx, STATUS_CANCELLED, MT_WDI_ASSOC_STATUS_ABORTED);
    Mt7921uStationDisconnect(DevCtx, MT_WLAN_REASON_DEAUTH_LEAVING, MT_WDI_ASSOC_STATUS_BY_HOST);
    if (req.set_default_mib) {
        KeAcquireSpinLock(&DevCtx->RxLock, &oldIrql);
        RtlZeroMemory(&DevCtx->PrivacyExemptions, sizeof(DevCtx->PrivacyExemptions));
        RtlZeroMemory(&DevCtx->MulticastList, sizeof(DevCtx->MulticastList));
        KeReleaseSpinLock(&DevCtx->RxLock, oldIrql);
    }
    if (req.has_mac) {
        status = Mt7921uSetMacAddress(DevCtx, req.mac);
    }
    Mt7921uCompleteTask(DevCtx, &task, status);
}

static VOID
Mt7921uTaskChangeOperationMode(
    _In_ PMT7921U_DEVICE_CONTEXT DevCtx,
    _In_ WIFIREQUEST Request,
    _In_ const mt_wdi_msg_hdr_t *Header,
    _In_reads_bytes_(TlvLen) const uint8_t *Tlvs,
    _In_ size_t TlvLen
)
{
    MT7921U_TASK task;
    uint32_t mode = 0;

    if (mt_wdi_decode_operation_mode(Tlvs, TlvLen, &mode) != MT_OK) {
        Mt7921uRespond(Request, Header, STATUS_INVALID_PARAMETER);
    } else if (mode != MT_WDI_OPERATION_MODE_STA) {
        Mt7921uRespond(Request, Header, STATUS_NOT_SUPPORTED);
    } else {
        Mt7921uAcceptTask(Request, Header, MT_WDI_IND_CHANGE_OPERATION_MODE_COMPLETE, &task);
        Mt7921uCompleteTask(DevCtx, &task, STATUS_SUCCESS);
    }
}

static VOID
Mt7921uAbortTask(
    _In_ PMT7921U_DEVICE_CONTEXT DevCtx,
    _In_ WIFIREQUEST Request,
    _In_ const mt_wdi_msg_hdr_t *Header,
    _In_reads_bytes_(TlvLen) const uint8_t *Tlvs,
    _In_ size_t TlvLen
)
{
    PMT7921U_STATION sta = DevCtx->Sta;
    mt_wdi_cancel_req_t req;

    if (mt_wdi_decode_cancel(Tlvs, TlvLen, &req) != MT_OK) {
        Mt7921uRespond(Request, Header, STATUS_INVALID_PARAMETER);
        return;
    }
    /* The abort itself always succeeds; a task that has just finished needs nothing more. */
    Mt7921uRespond(Request, Header, STATUS_SUCCESS);

    if (req.task_message_id == MT_WDI_MSG_SCAN && sta->ScanTask.Header.transaction_id == req.transaction_id) {
        Mt7921uScanFinish(DevCtx, STATUS_CANCELLED, TRUE);
    } else if ((req.task_message_id == MT_WDI_MSG_CONNECT || req.task_message_id == MT_WDI_MSG_ROAM) &&
               sta->ConnectTask.Header.transaction_id == req.transaction_id) {
        Mt7921uConnectAbort(DevCtx, STATUS_CANCELLED, MT_WDI_ASSOC_STATUS_ABORTED);
    }
}

/* ------------------------------------------------------------------ */
/* Properties                                                          */
/* ------------------------------------------------------------------ */

static NTSTATUS
Mt7921uSetCipherKeys(
    _In_ PMT7921U_DEVICE_CONTEXT DevCtx,
    _In_ BOOLEAN Install,
    _In_reads_bytes_(TlvLen) const uint8_t *Tlvs,
    _In_ size_t TlvLen
)
{
    /* The integrity key is programmed together with the group key, so that one goes first. */
    static const mt_key_type_t order[] = { MT_KEY_PAIRWISE, MT_KEY_GROUP, MT_KEY_IGTK, MT_KEY_BIGTK };
    mt7921u_cipher_key_params_t keys[8];
    size_t count = 0;

    NTSTATUS status = Mt7921uFromMtStatus(
        mt_wdi_decode_cipher_keys(Tlvs, TlvLen, Install != FALSE, keys, MT_ARRAY_SIZE(keys), &count));
    for (size_t t = 0; t < MT_ARRAY_SIZE(order); t++) {
        for (size_t i = 0; i < count && NT_SUCCESS(status); i++) {
            if (keys[i].key_type == order[t]) {
                status = Mt7921uInstallKey(DevCtx, &keys[i]);
            }
        }
    }
    RtlSecureZeroMemory(keys, sizeof(keys));
    return status;
}

_Use_decl_annotations_
NTSTATUS
Mt7921uSendRxFilter(
    PMT7921U_DEVICE_CONTEXT DevCtx
)
{
    Mt7921uMcuLock(DevCtx);
    mt_status_t st = mt7921u_mcu_build_rx_filter_cmd(
        &DevCtx->McuSeq, mt7921u_wdi_filter_to_fif(DevCtx->PacketFilterMask), MT_RX_FILTER_BIT_NONE, 0,
        MT7921U_MCU_OUT(DevCtx));
    return Mt7921uMcuSubmit(DevCtx, MT_MCU_CE_CMD(MT_MCU_CE_CMD_SET_RX_FILTER), st, FALSE, NULL, 0, NULL);
}

/* NetAdapterCx passes on which frames the network stack wants. PASSIVE_LEVEL, without StateLock. */
_Use_decl_annotations_
static VOID
Mt7921uEvtAdapterSetReceiveFilter(
    NETADAPTER Adapter,
    NETRECEIVEFILTER ReceiveFilter
)
{
    PMT7921U_DEVICE_CONTEXT devCtx = Mt7921uGetAdapterContext(Adapter)->DeviceCtx;
    const SIZE_T count = NetReceiveFilterGetMulticastAddressCount(ReceiveFilter);
    const NET_ADAPTER_LINK_LAYER_ADDRESS *list = NetReceiveFilterGetMulticastAddressList(ReceiveFilter);
    KIRQL oldIrql;

    KeAcquireSpinLock(&devCtx->RxLock, &oldIrql);
    /* The flags have the values of the WDI packet filter. */
    devCtx->PacketFilterMask = (uint32_t)NetReceiveFilterGetPacketFilter(ReceiveFilter);
    RtlZeroMemory(&devCtx->MulticastList, sizeof(devCtx->MulticastList));
    for (SIZE_T i = 0; i < count && i < MT_WDI_MAX_MULTICAST_ADDRS; i++) {
        RtlCopyMemory(devCtx->MulticastList.addrs[i], list[i].Address, 6);
        devCtx->MulticastList.count++;
    }
    devCtx->MulticastList.overflow = count > MT_WDI_MAX_MULTICAST_ADDRS;
    KeReleaseSpinLock(&devCtx->RxLock, oldIrql);

    InterlockedExchange(&devCtx->RxFilterPending, 1);
    WdfWorkItemEnqueue(devCtx->WorkerItem);
}

static NTSTATUS
Mt7921uSetPacketFilter(
    _In_ PMT7921U_DEVICE_CONTEXT DevCtx,
    _In_reads_bytes_(TlvLen) const uint8_t *Tlvs,
    _In_ size_t TlvLen
)
{
    mt_wdi_packet_filter_req_t req;
    KIRQL oldIrql;

    if (mt_wdi_decode_packet_filter(Tlvs, TlvLen, &req) != MT_OK) {
        return STATUS_INVALID_PARAMETER;
    }
    KeAcquireSpinLock(&DevCtx->RxLock, &oldIrql);
    DevCtx->PacketFilterMask = req.filter_mask;
    KeReleaseSpinLock(&DevCtx->RxLock, oldIrql);
    return Mt7921uSendRxFilter(DevCtx);
}

static NTSTATUS
Mt7921uSetRxLists(
    _In_ PMT7921U_DEVICE_CONTEXT DevCtx,
    _In_ BOOLEAN Multicast,
    _In_reads_bytes_(TlvLen) const uint8_t *Tlvs,
    _In_ size_t TlvLen
)
{
    mt_wdi_privacy_exemption_list_t exemptions = {0};
    mt_wdi_multicast_list_t multicast = {0};
    KIRQL oldIrql;

    mt_status_t st = Multicast ? mt_wdi_decode_multicast_list(Tlvs, TlvLen, &multicast)
                               : mt_wdi_decode_privacy_exemption_list(Tlvs, TlvLen, &exemptions);
    if (st != MT_OK) {
        return STATUS_INVALID_PARAMETER;
    }
    KeAcquireSpinLock(&DevCtx->RxLock, &oldIrql);
    if (Multicast) {
        DevCtx->MulticastList = multicast;
    } else {
        DevCtx->PrivacyExemptions = exemptions;
    }
    KeReleaseSpinLock(&DevCtx->RxLock, oldIrql);
    return STATUS_SUCCESS;
}

static NTSTATUS
Mt7921uSetAdapterConfiguration(
    _In_ PMT7921U_DEVICE_CONTEXT DevCtx,
    _In_reads_bytes_(TlvLen) const uint8_t *Tlvs,
    _In_ size_t TlvLen
)
{
    mt_wdi_adapter_config_req_t req;

    if (mt_wdi_decode_adapter_config(Tlvs, TlvLen, &req) != MT_OK) {
        return STATUS_INVALID_PARAMETER;
    }
    if (req.has_band_list) {
        for (uint32_t b = 0; b < MT_MAX_BANDS && b < MT_ARRAY_SIZE(req.band_disallowed); b++) {
            DevCtx->BandDisallowed[b] = req.band_disallowed[b] ? TRUE : FALSE;
        }
    }
    return req.has_mac ? Mt7921uSetMacAddress(DevCtx, req.mac) : STATUS_SUCCESS;
}

static mt_status_t
Mt7921uBuildStatistics(
    _In_ PMT7921U_DEVICE_CONTEXT DevCtx,
    _In_ const mt_wdi_msg_hdr_t *Header,
    _Out_ size_t *Len
)
{
    PMT7921U_STATION sta = DevCtx->Sta;
    const mt7921u_datapath_stats_t *s = &DevCtx->Stats;
    const mt7921u_assoc_profile_t *p = &sta->Mlme.profile;
    mt_wdi_statistics_t out;

    /* 64-bit reads are atomic on ARM64; the counters need not match each other exactly. */
    RtlZeroMemory(&out, sizeof(out));
    RtlCopyMemory(out.peer_mac, sta->Mlme.bssid, 6);
    out.phy_type = p->use_he ? MT_WDI_PHY_HE : p->use_vht ? MT_WDI_PHY_VHT : p->use_ht ? MT_WDI_PHY_HT
                 : (p->chandef.band == MT_BAND_2GHZ) ? MT_WDI_PHY_ERP : MT_WDI_PHY_OFDM;
    out.tx_frames = s->tx_packets;
    out.tx_multicast = s->tx_multicast;
    out.tx_unicast = s->tx_packets - min(s->tx_packets, s->tx_multicast);
    out.tx_failed = s->tx_errors;
    out.rx_frames = s->rx_packets;
    out.rx_multicast = s->rx_multicast;
    out.rx_unicast = s->rx_packets - min(s->rx_packets, s->rx_multicast);
    out.rx_decrypt_ok = s->rx_decrypt_ok;
    out.rx_decrypt_fail = s->rx_decrypt_errors;
    out.rx_fcs_errors = s->rx_fcs_errors;
    return mt_wdi_build_statistics_response(Header, &out, sta->IndBuf, sizeof(sta->IndBuf), Len);
}

_Use_decl_annotations_
VOID
Mt7921uProcessCommand(
    PMT7921U_DEVICE_CONTEXT DevCtx,
    WIFIREQUEST Request
)
{
    PMT7921U_STATION sta = DevCtx->Sta;
    const UINT16 messageId = WifiRequestGetMessageId(Request);
    UINT inLen = 0;
    UINT outLen = 0;
    const uint8_t *buf = (const uint8_t *)WifiRequestGetInOutBuffer(Request, &inLen, &outLen);
    mt_wdi_msg_hdr_t hdr;
    NTSTATUS status = STATUS_SUCCESS;
    size_t len = 0;
    KIRQL oldIrql;

    if (buf == NULL || mt_wdi_parse_msg_hdr(buf, inLen, &hdr) != MT_OK) {
        WifiRequestComplete(Request, STATUS_INVALID_PARAMETER, 0);
        return;
    }
    if (outLen < MT_WDI_MSG_HDR_SIZE) { /* before any work is done, because the OS will try again */
        WifiRequestSetBytesNeeded(Request, MT_WDI_MSG_HDR_SIZE);
        WifiRequestComplete(Request, STATUS_BUFFER_OVERFLOW, 0);
        return;
    }
    const uint8_t *tlvs = buf + MT_WDI_MSG_HDR_SIZE;
    const size_t tlvLen = (size_t)inLen - MT_WDI_MSG_HDR_SIZE;

    /* WDF and the device power callbacks do the work; this is only a notification. */
    if (messageId == MT_WDI_MSG_SET_POWER_STATE) {
        Mt7921uRespond(Request, &hdr, STATUS_SUCCESS);
        return;
    }
    if (!DevCtx->InD0) {
        Mt7921uRespond(Request, &hdr, STATUS_DEVICE_NOT_READY);
        return;
    }

    switch (messageId) {
    case MT_WDI_MSG_SCAN:
        Mt7921uTaskScan(DevCtx, Request, &hdr, tlvs, tlvLen);
        return;
    case MT_WDI_MSG_CONNECT:
        Mt7921uTaskConnect(DevCtx, Request, &hdr, MT_WDI_IND_CONNECT_COMPLETE, tlvs, tlvLen);
        return;
    case MT_WDI_MSG_ROAM:
        Mt7921uTaskConnect(DevCtx, Request, &hdr, MT_WDI_IND_ROAM_COMPLETE, tlvs, tlvLen);
        return;
    case MT_WDI_MSG_DISCONNECT:
        Mt7921uTaskDisconnect(DevCtx, Request, &hdr, tlvs, tlvLen);
        return;
    case MT_WDI_MSG_SET_RADIO_STATE:
        Mt7921uTaskSetRadioState(DevCtx, Request, &hdr, tlvs, tlvLen);
        return;
    case MT_WDI_MSG_DOT11_RESET:
        Mt7921uTaskDot11Reset(DevCtx, Request, &hdr, tlvs, tlvLen);
        return;
    case MT_WDI_MSG_CHANGE_OPERATION_MODE:
        Mt7921uTaskChangeOperationMode(DevCtx, Request, &hdr, tlvs, tlvLen);
        return;
    case MT_WDI_MSG_ABORT_TASK:
        Mt7921uAbortTask(DevCtx, Request, &hdr, tlvs, tlvLen);
        return;

    case MT_WDI_MSG_SET_SAE_AUTH_PARAMS: {
        mt_wdi_sae_params_req_t sae; /* points into the request buffer */
        status = Mt7921uFromMtStatus(mt_wdi_decode_sae_params(tlvs, tlvLen, &sae));
        if (NT_SUCCESS(status)) {
            status = Mt7921uSaeParams(DevCtx, &sae);
        }
        Mt7921uRespond(Request, &hdr, status);
        if (NT_SUCCESS(status)) {
            Mt7921uRunMlmeEvent(DevCtx);
        }
        return;
    }

    case MT_WDI_MSG_GET_STATISTICS: {
        mt_status_t st = Mt7921uBuildStatistics(DevCtx, &hdr, &len);
        Mt7921uRespondData(DevCtx, Request, st, len);
        return;
    }
    case MT_WDI_MSG_GET_AUTO_POWER_SAVE: {
        mt_status_t st = mt_wdi_build_auto_power_save_response(
            &hdr, sta->Mlme.ap.beacon_interval_tu, sta->IndBuf, sizeof(sta->IndBuf), &len);
        Mt7921uRespondData(DevCtx, Request, st, len);
        return;
    }
    case MT_WDI_MSG_GET_BSS_ENTRY_LIST:
        Mt7921uIndicateBssList(DevCtx); /* the entries travel in indications of their own */
        break;

    case MT_WDI_MSG_SET_ADD_CIPHER_KEYS:
    case MT_WDI_MSG_SET_DELETE_CIPHER_KEYS:
        status = Mt7921uSetCipherKeys(DevCtx, messageId == MT_WDI_MSG_SET_ADD_CIPHER_KEYS, tlvs, tlvLen);
        break;
    case MT_WDI_MSG_SET_DEFAULT_KEY_ID: {
        /* Selects the WEP key for transmission. A station on an RSN network has no use for it. */
        uint32_t keyId;
        status = Mt7921uFromMtStatus(mt_wdi_decode_default_key_id(tlvs, tlvLen, &keyId));
        break;
    }
    case MT_WDI_MSG_SET_RECEIVE_PACKET_FILTER:
        status = Mt7921uSetPacketFilter(DevCtx, tlvs, tlvLen);
        break;
    case MT_WDI_MSG_SET_MULTICAST_LIST:
    case MT_WDI_MSG_SET_PRIVACY_EXEMPTION_LIST:
        status = Mt7921uSetRxLists(DevCtx, messageId == MT_WDI_MSG_SET_MULTICAST_LIST, tlvs, tlvLen);
        break;
    case MT_WDI_MSG_SET_ADAPTER_CONFIGURATION:
        status = Mt7921uSetAdapterConfiguration(DevCtx, tlvs, tlvLen);
        break;
    case MT_WDI_MSG_SET_FLUSH_BSS_ENTRY:
        KeAcquireSpinLock(&DevCtx->ScanLock, &oldIrql);
        mt7921u_bss_cache_clear(&sta->BssCache);
        KeReleaseSpinLock(&DevCtx->ScanLock, oldIrql);
        break;

    /* Hints that need no action: latency preference, roaming neighbours, state of a former AP */
    case MT_WDI_MSG_SET_CONNECTION_QUALITY:
    case MT_WDI_MSG_SET_NEIGHBOR_REPORT_ENTRIES:
    case MT_WDI_MSG_DELETE_PEER_STATE:
        break;

    case MT_WDI_MSG_SET_AUTO_POWER_SAVE:   /* not advertised */
    case MT_WDI_MSG_SET_END_DWELL_TIME:    /* the firmware runs the scan on its own */
    default:
        Mt7921uTrace(DPFLTR_INFO_LEVEL, "Unsupported WDI command %u\n", messageId);
        status = STATUS_NOT_SUPPORTED;
        break;
    }
    Mt7921uRespond(Request, &hdr, status);
}

/* ------------------------------------------------------------------ */
/* Adapter                                                             */
/* ------------------------------------------------------------------ */

static EVT_WDF_OBJECT_CONTEXT_CLEANUP Mt7921uEvtAdapterCleanup;

static VOID
Mt7921uEvtAdapterCleanup(
    WDFOBJECT Object
)
{
    PMT7921U_DEVICE_CONTEXT devCtx = Mt7921uGetAdapterContext(Object)->DeviceCtx;

    if (devCtx != NULL) {
        (void)InterlockedCompareExchangePointer((PVOID volatile *)&devCtx->StationAdapter, NULL, (PVOID)Object);
    }
}

/* No Wi-Fi Direct. The capabilities say so, but a missing callback could not. */
_Use_decl_annotations_
NTSTATUS
Mt7921uEvtWifiDeviceCreateWifiDirectDevice(
    WDFDEVICE Device,
    WIFIDIRECT_DEVICE_INIT *WifiDirectDeviceInit
)
{
    UNREFERENCED_PARAMETER(Device);
    UNREFERENCED_PARAMETER(WifiDirectDeviceInit);
    return STATUS_NOT_SUPPORTED;
}

/* Called by WiFiCx at PASSIVE_LEVEL without StateLock. */
_Use_decl_annotations_
NTSTATUS
Mt7921uEvtWifiDeviceCreateAdapter(
    WDFDEVICE Device,
    NETADAPTER_INIT *AdapterInit
)
{
    PMT7921U_DEVICE_CONTEXT devCtx = Mt7921uGetDeviceContext(Device);
    NET_ADAPTER_DATAPATH_CALLBACKS datapath;
    NET_ADAPTER_LINK_LAYER_CAPABILITIES linkCaps;
    NET_ADAPTER_LINK_LAYER_ADDRESS address;
    NET_ADAPTER_TX_CAPABILITIES txCaps;
    NET_ADAPTER_RX_CAPABILITIES rxCaps;
    NET_ADAPTER_RECEIVE_FILTER_CAPABILITIES filterCaps;
    WIFI_ADAPTER_TX_DEMUX demux;
    WDF_OBJECT_ATTRIBUTES attrs;
    NETADAPTER adapter = NULL;

    if (WifiAdapterInitGetType(AdapterInit) != WIFI_ADAPTER_EXTENSIBLE_STATION) {
        return STATUS_NOT_SUPPORTED;
    }

    NET_ADAPTER_DATAPATH_CALLBACKS_INIT(&datapath, Mt7921uEvtAdapterCreateTxQueue, Mt7921uEvtAdapterCreateRxQueue);
    NetAdapterInitSetDatapathCallbacks(AdapterInit, &datapath);

    /* One TX queue per 802.1p priority, so that voice traffic does not wait behind a download */
    WIFI_ADAPTER_TX_WMMINFO_DEMUX_INIT(&demux);
    WifiAdapterInitAddTxDemux(AdapterInit, &demux);

    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attrs, MT7921U_ADAPTER_CONTEXT);
    attrs.EvtCleanupCallback = Mt7921uEvtAdapterCleanup;
    NTSTATUS status = NetAdapterCreate(AdapterInit, &attrs, &adapter);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    Mt7921uGetAdapterContext(adapter)->DeviceCtx = devCtx;

    status = WifiAdapterInitialize(adapter);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    WdfWaitLockAcquire(devCtx->StateLock, NULL);
    NET_ADAPTER_LINK_LAYER_ADDRESS_INIT(&address, 6, devCtx->NicCap.mac_addr);
    NetAdapterSetPermanentLinkLayerAddress(adapter, &address);
    NET_ADAPTER_LINK_LAYER_ADDRESS_INIT(&address, 6, devCtx->MacAddr);
    NetAdapterSetCurrentLinkLayerAddress(adapter, &address);

    /* 2x2 HE with 80 MHz, or 160 MHz where the module has it */
    const ULONG64 maxSpeed = 1201000000ull * (devCtx->NicCap.max_bw >= MT_CMD_CBW_160MHZ ? 2u : 1u);
    NET_ADAPTER_LINK_LAYER_CAPABILITIES_INIT(&linkCaps, maxSpeed, maxSpeed);
    NetAdapterSetLinkLayerCapabilities(adapter, &linkCaps);
    NetAdapterSetLinkLayerMtuSize(adapter, 1500);

    NET_ADAPTER_TX_CAPABILITIES_INIT(&txCaps, MT7921U_MAX_TX_QUEUES);
    NET_ADAPTER_RX_CAPABILITIES_INIT_SYSTEM_MANAGED(&rxCaps, MT_DATAPATH_MAX_FRAME_LEN + MT_80211_OVERHEAD, 1);
    NetAdapterSetDataPathCapabilities(adapter, &txCaps, &rxCaps);

    /* Without these, every attempt of the network stack to set its filter fails. */
    NET_ADAPTER_RECEIVE_FILTER_CAPABILITIES_INIT(&filterCaps, Mt7921uEvtAdapterSetReceiveFilter);
    filterCaps.SupportedPacketFilters = NetPacketFilterFlagDirected | NetPacketFilterFlagMulticast |
                                        NetPacketFilterFlagAllMulticast | NetPacketFilterFlagBroadcast;
    filterCaps.MaximumMulticastAddresses = MT_WDI_MAX_MULTICAST_ADDRS;
    NetAdapterSetReceiveFilterCapabilities(adapter, &filterCaps);

    devCtx->StationPortId = (uint16_t)WifiAdapterGetPortId(adapter); /* 16 bits in every WDI header */
    devCtx->StationAdapter = adapter;
    WdfWaitLockRelease(devCtx->StateLock);

    /* Without StateLock: WiFiCx sends the first commands from here. */
    return NetAdapterStart(adapter);
}
