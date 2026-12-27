/*
 * SPDX-License-Identifier: BSD-3-Clause
 * KMDF USB transport layer for MT7921U (EP0 vendor control + 2 Bulk-IN / 6 Bulk-OUT).
 */

#include "driver.h"

#define MT7921U_CTRL_MAX_RETRIES   10

static EVT_WDF_USB_READER_COMPLETION_ROUTINE Mt7921uEvtCmdRespReadComplete;
static EVT_WDF_USB_READER_COMPLETION_ROUTINE Mt7921uEvtDataRxReadComplete;
static EVT_WDF_USB_READERS_FAILED Mt7921uEvtReadersFailed;

#define MT7921U_RX_TRANSFER_BYTES  16384 /* one frame each; an A-MSDU can be this large */
#define MT7921U_RX_PENDING_READS   8

_Use_decl_annotations_
VOID
Mt7921uTriggerRecovery(
    PMT7921U_DEVICE_CONTEXT DevCtx,
    PCSTR Reason
)
{
    /* BusHung stays set until the recovery has finished, so a failing recovery cannot re-arm itself. */
    if (InterlockedCompareExchange(&DevCtx->BusHung, MT7921U_BUS_HUNG, MT7921U_BUS_OK) == MT7921U_BUS_OK) {
        Mt7921uTrace(DPFLTR_ERROR_LEVEL, "%s, resetting the adapter\n", Reason);
        WdfWorkItemEnqueue(DevCtx->RecoveryWorkItem);
    }
}

static NTSTATUS
Mt7921uSendVendorCtrlReq(
    _In_ PMT7921U_DEVICE_CONTEXT DevCtx,
    _Inout_ mt7921u_usb_ctrl_req_t *Req,
    _In_ BOOLEAN IsRead
)
{
    WDF_USB_CONTROL_SETUP_PACKET setup;
    WDF_MEMORY_DESCRIPTOR memDesc;
    PWDF_MEMORY_DESCRIPTOR pMemDesc = NULL;
    WDF_REQUEST_SEND_OPTIONS sendOpts;
    ULONG bytesTransferred = 0;
    NTSTATUS status = STATUS_UNSUCCESSFUL;

    WDF_REQUEST_SEND_OPTIONS_INIT(&sendOpts, WDF_REQUEST_SEND_OPTION_TIMEOUT);
    WDF_REQUEST_SEND_OPTIONS_SET_TIMEOUT(&sendOpts, WDF_REL_TIMEOUT_IN_MS(MT7921U_USB_CTRL_TIMEOUT_MS));

    RtlZeroMemory(&setup, sizeof(setup));
    setup.Packet.bm.Byte = Req->bm_request_type;
    setup.Packet.bRequest = Req->b_request;
    setup.Packet.wValue.Value = Req->w_value;
    setup.Packet.wIndex.Value = Req->w_index;
    setup.Packet.wLength = Req->w_length;

    if (Req->w_length > 0) {
        WDF_MEMORY_DESCRIPTOR_INIT_BUFFER(&memDesc, Req->data, Req->w_length);
        pMemDesc = &memDesc;
    }

    WdfWaitLockAcquire(DevCtx->UsbCtrlLock, NULL);

    for (int attempt = 0; attempt < MT7921U_CTRL_MAX_RETRIES; attempt++) {
        status = WdfUsbTargetDeviceSendControlTransferSynchronously(
            DevCtx->UsbDevice,
            WDF_NO_HANDLE,
            &sendOpts,
            &setup,
            pMemDesc,
            &bytesTransferred
        );

        if (NT_SUCCESS(status)) {
            if (!IsRead || bytesTransferred == Req->w_length) {
                break;
            }
            status = STATUS_IO_DEVICE_ERROR;
        }

        if (status == STATUS_DEVICE_NOT_CONNECTED || status == STATUS_NO_SUCH_DEVICE) {
            break;
        }
    }

    WdfWaitLockRelease(DevCtx->UsbCtrlLock);

    if (status == STATUS_IO_TIMEOUT) {
        Mt7921uTriggerRecovery(DevCtx, "control transfer timeout");
    }

    return status;
}

/*
 * The Wi-Fi function is the vendor-specific interface. On adapters with Bluetooth it is interface 3, behind
 * the three Bluetooth interfaces; without Bluetooth, or below the USB composite driver, it is the only one.
 */
static WDFUSBINTERFACE
Mt7921uFindWifiInterface(
    _In_ PMT7921U_DEVICE_CONTEXT DevCtx
)
{
    const BYTE count = WdfUsbTargetDeviceGetNumInterfaces(DevCtx->UsbDevice);

    for (BYTE i = 0; i < count; i++) {
        USB_INTERFACE_DESCRIPTOR desc;
        WDFUSBINTERFACE usbInterface = WdfUsbTargetDeviceGetInterface(DevCtx->UsbDevice, i);

        if (usbInterface == NULL) {
            continue;
        }
        WdfUsbInterfaceGetDescriptor(usbInterface, 0, &desc);
        if (mt7921u_is_wifi_interface(desc.bInterfaceClass, desc.bInterfaceSubClass, desc.bInterfaceProtocol)) {
            Mt7921uTrace(DPFLTR_INFO_LEVEL, "Wi-Fi is USB interface %u, %u in total\n", desc.bInterfaceNumber, count);
            return usbInterface;
        }
    }
    Mt7921uTrace(DPFLTR_ERROR_LEVEL, "None of the %u USB interfaces is the Wi-Fi function\n", count);
    return NULL;
}

_Use_decl_annotations_
NTSTATUS
Mt7921uUsbInit(
    PMT7921U_DEVICE_CONTEXT DevCtx
)
{
    WDF_USB_DEVICE_CREATE_CONFIG usbCreateConfig;
    WDF_USB_DEVICE_SELECT_CONFIG_PARAMS selectParams;
    USB_DEVICE_DESCRIPTOR devDesc;
    BYTE numPipes;
    uint32_t inIdx = 0;
    uint32_t outIdx = 0;
    NTSTATUS status;

    /* PrepareHardware can run again for the same device; the USB target then already exists. */
    if (DevCtx->UsbDevice == NULL) {
        WDF_USB_DEVICE_CREATE_CONFIG_INIT(&usbCreateConfig, USBD_CLIENT_CONTRACT_VERSION_602);
        status = WdfUsbTargetDeviceCreateWithParameters(
            DevCtx->WdfDevice,
            &usbCreateConfig,
            WDF_NO_OBJECT_ATTRIBUTES,
            &DevCtx->UsbDevice
        );
        if (!NT_SUCCESS(status)) {
            Mt7921uTrace(DPFLTR_ERROR_LEVEL, "Cannot open the USB device: 0x%08X\n", status);
            return status;
        }
    }

    WdfUsbTargetDeviceGetDeviceDescriptor(DevCtx->UsbDevice, &devDesc);
    DevCtx->UsbVid = devDesc.idVendor;
    DevCtx->UsbPid = devDesc.idProduct;
    DevCtx->DeviceInfo = mt7921u_lookup_usb_device(DevCtx->UsbVid, DevCtx->UsbPid);

    if (DevCtx->DeviceInfo == NULL) {
        Mt7921uTrace(DPFLTR_ERROR_LEVEL, "Unknown adapter %04x:%04x\n", DevCtx->UsbVid, DevCtx->UsbPid);
        return STATUS_NOT_SUPPORTED;
    }

    DevCtx->UsbInterface = Mt7921uFindWifiInterface(DevCtx);
    if (DevCtx->UsbInterface == NULL) {
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    }

    /* A configuration covers all interfaces. Those we do not use stay at alternate setting 0. */
    if (WdfUsbTargetDeviceGetNumInterfaces(DevCtx->UsbDevice) == 1) {
        WDF_USB_DEVICE_SELECT_CONFIG_PARAMS_INIT_SINGLE_INTERFACE(&selectParams);
    } else {
        WDF_USB_DEVICE_SELECT_CONFIG_PARAMS_INIT_MULTIPLE_INTERFACES(&selectParams, 0, NULL);
    }
    status = WdfUsbTargetDeviceSelectConfig(DevCtx->UsbDevice, WDF_NO_OBJECT_ATTRIBUTES, &selectParams);
    if (!NT_SUCCESS(status)) {
        Mt7921uTrace(DPFLTR_ERROR_LEVEL, "Cannot select the USB configuration: 0x%08X\n", status);
        return status;
    }

    numPipes = WdfUsbInterfaceGetNumConfiguredPipes(DevCtx->UsbInterface);

    for (BYTE i = 0; i < numPipes; i++) {
        WDF_USB_PIPE_INFORMATION pipeInfo;
        WDFUSBPIPE pipe;

        WDF_USB_PIPE_INFORMATION_INIT(&pipeInfo);
        pipe = WdfUsbInterfaceGetConfiguredPipe(DevCtx->UsbInterface, i, &pipeInfo);
        if (pipe == NULL || pipeInfo.PipeType != WdfUsbPipeTypeBulk) {
            continue;
        }
        /* The UDMA engine ends every transfer by itself; transfers need not be multiples of wMaxPacketSize. */
        WdfUsbTargetPipeSetNoMaximumPacketSizeCheck(pipe);

        if (WdfUsbTargetPipeIsInEndpoint(pipe)) {
            if (inIdx < MT_EP_IN_MAX) {
                DevCtx->InPipes[inIdx++] = pipe;
            }
        } else if (WdfUsbTargetPipeIsOutEndpoint(pipe)) {
            if (outIdx < MT_EP_OUT_MAX) {
                DevCtx->OutPipes[outIdx++] = pipe;
            }
        }
    }

    if (inIdx != MT_EP_IN_MAX || outIdx != MT_EP_OUT_MAX) {
        Mt7921uTrace(DPFLTR_ERROR_LEVEL, "Unexpected bulk endpoints: in=%u (need %u), out=%u (need %u)\n",
                     inIdx, MT_EP_IN_MAX, outIdx, MT_EP_OUT_MAX);
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    }

    /* Configure continuous reader on Bulk-IN MCU event pipe */
    WDF_USB_CONTINUOUS_READER_CONFIG cmdReaderCfg;
    WDF_USB_CONTINUOUS_READER_CONFIG_INIT(
        &cmdReaderCfg,
        Mt7921uEvtCmdRespReadComplete,
        DevCtx,
        MT7921U_MCU_RESP_MAX_BYTES
    );
    cmdReaderCfg.EvtUsbTargetPipeReadersFailed = Mt7921uEvtReadersFailed;
    status = WdfUsbTargetPipeConfigContinuousReader(DevCtx->InPipes[MT_EP_IN_CMD_RESP], &cmdReaderCfg);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    /* Configure continuous reader on Bulk-IN RX data pipe */
    WDF_USB_CONTINUOUS_READER_CONFIG dataReaderCfg;
    WDF_USB_CONTINUOUS_READER_CONFIG_INIT(
        &dataReaderCfg,
        Mt7921uEvtDataRxReadComplete,
        DevCtx,
        MT7921U_RX_TRANSFER_BYTES
    );
    dataReaderCfg.NumPendingReads = MT7921U_RX_PENDING_READS;
    dataReaderCfg.EvtUsbTargetPipeReadersFailed = Mt7921uEvtReadersFailed;
    status = WdfUsbTargetPipeConfigContinuousReader(DevCtx->InPipes[MT_EP_IN_PKT_RX], &dataReaderCfg);
    return status;
}

static BOOLEAN
Mt7921uEvtReadersFailed(
    _In_ WDFUSBPIPE Pipe,
    _In_ NTSTATUS Status,
    _In_ USBD_STATUS UsbdStatus
)
{
    UNREFERENCED_PARAMETER(Pipe);
    Mt7921uTrace(DPFLTR_WARNING_LEVEL, "Bulk-IN reader failed: 0x%08X (USBD 0x%08X)\n", Status, (ULONG)UsbdStatus);
    return TRUE; /* reset the pipe and go on reading */
}

_Use_decl_annotations_
NTSTATUS
Mt7921uUsbStartPipes(
    PMT7921U_DEVICE_CONTEXT DevCtx
)
{
    if (DevCtx->PipesStarted) {
        return STATUS_SUCCESS;
    }

    NTSTATUS status = STATUS_SUCCESS;
    for (uint32_t i = 0; i < MT_EP_OUT_MAX && NT_SUCCESS(status); i++) {
        status = WdfIoTargetStart(WdfUsbTargetPipeGetIoTarget(DevCtx->OutPipes[i]));
    }
    for (uint32_t i = 0; i < MT_EP_IN_MAX && NT_SUCCESS(status); i++) {
        status = WdfIoTargetStart(WdfUsbTargetPipeGetIoTarget(DevCtx->InPipes[i]));
    }

    DevCtx->PipesStarted = TRUE; /* also after a failure, so that the pipes already running get stopped */
    if (!NT_SUCCESS(status)) {
        Mt7921uUsbStopPipes(DevCtx);
    }
    return status;
}

/* Cancels all bulk transfers and waits for their completion routines. */
_Use_decl_annotations_
VOID
Mt7921uUsbStopPipes(
    PMT7921U_DEVICE_CONTEXT DevCtx
)
{
    if (!DevCtx->PipesStarted) {
        return;
    }
    for (uint32_t i = 0; i < MT_EP_OUT_MAX; i++) {
        WdfIoTargetStop(WdfUsbTargetPipeGetIoTarget(DevCtx->OutPipes[i]), WdfIoTargetCancelSentIo);
    }
    for (uint32_t i = 0; i < MT_EP_IN_MAX; i++) {
        WdfIoTargetStop(WdfUsbTargetPipeGetIoTarget(DevCtx->InPipes[i]), WdfIoTargetCancelSentIo);
    }
    DevCtx->PipesStarted = FALSE;
}

_Use_decl_annotations_
NTSTATUS
Mt7921uUsbReadReg32(
    PMT7921U_DEVICE_CONTEXT DevCtx,
    uint32_t Addr,
    uint32_t *Value
)
{
    mt7921u_usb_ctrl_req_t req;
    NTSTATUS status;

    mt7921u_build_reg_read_req(Addr, &req);
    status = Mt7921uSendVendorCtrlReq(DevCtx, &req, TRUE);
    if (NT_SUCCESS(status)) {
        *Value = mt_get_le32(req.data);
    }
    return status;
}

_Use_decl_annotations_
NTSTATUS
Mt7921uUsbWriteReg32(
    PMT7921U_DEVICE_CONTEXT DevCtx,
    uint32_t Addr,
    uint32_t Value
)
{
    mt7921u_usb_ctrl_req_t req;

    mt7921u_build_reg_write_req(Addr, Value, &req);
    return Mt7921uSendVendorCtrlReq(DevCtx, &req, FALSE);
}

_Use_decl_annotations_
NTSTATUS
Mt7921uUsbRmwReg32(
    PMT7921U_DEVICE_CONTEXT DevCtx,
    uint32_t Addr,
    uint32_t ClearMask,
    uint32_t SetBits
)
{
    uint32_t val = 0;
    NTSTATUS status = Mt7921uUsbReadReg32(DevCtx, Addr, &val);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    val = (val & ~ClearMask) | SetBits;
    return Mt7921uUsbWriteReg32(DevCtx, Addr, val);
}

_Use_decl_annotations_
NTSTATUS
Mt7921uUsbUhwReadReg32(
    PMT7921U_DEVICE_CONTEXT DevCtx,
    uint32_t Addr,
    uint32_t *Value
)
{
    mt7921u_usb_ctrl_req_t req;
    NTSTATUS status;

    mt7921u_build_uhw_read_req(Addr, &req);
    status = Mt7921uSendVendorCtrlReq(DevCtx, &req, TRUE);
    if (NT_SUCCESS(status)) {
        *Value = mt_get_le32(req.data);
    }
    return status;
}

_Use_decl_annotations_
NTSTATUS
Mt7921uUsbUhwWriteReg32(
    PMT7921U_DEVICE_CONTEXT DevCtx,
    uint32_t Addr,
    uint32_t Value
)
{
    mt7921u_usb_ctrl_req_t req;

    mt7921u_build_uhw_write_req(Addr, Value, &req);
    return Mt7921uSendVendorCtrlReq(DevCtx, &req, FALSE);
}

_Use_decl_annotations_
NTSTATUS
Mt7921uUsbPowerOn(
    PMT7921U_DEVICE_CONTEXT DevCtx
)
{
    mt7921u_usb_ctrl_req_t req;

    mt7921u_build_power_on_req(&req);
    return Mt7921uSendVendorCtrlReq(DevCtx, &req, FALSE);
}

_Use_decl_annotations_
NTSTATUS
Mt7921uUsbSendBulkSync(
    PMT7921U_DEVICE_CONTEXT DevCtx,
    mt_usb_out_ep_t Ep,
    const uint8_t *Data,
    size_t Len
)
{
    WDF_MEMORY_DESCRIPTOR memDesc;
    WDF_REQUEST_SEND_OPTIONS sendOpts;
    ULONG bytesWritten = 0;

    if (Ep >= MT_EP_OUT_MAX || Data == NULL || Len == 0) {
        return STATUS_INVALID_PARAMETER;
    }

    WDF_MEMORY_DESCRIPTOR_INIT_BUFFER(&memDesc, (PVOID)Data, (ULONG)Len);
    WDF_REQUEST_SEND_OPTIONS_INIT(&sendOpts, WDF_REQUEST_SEND_OPTION_TIMEOUT);
    WDF_REQUEST_SEND_OPTIONS_SET_TIMEOUT(&sendOpts, WDF_REL_TIMEOUT_IN_MS(MT7921U_USB_BULK_TIMEOUT_MS));

    return WdfUsbTargetPipeWriteSynchronously(
        DevCtx->OutPipes[Ep],
        WDF_NO_HANDLE,
        &sendOpts,
        &memDesc,
        &bytesWritten
    );
}

_Use_decl_annotations_
VOID
Mt7921uMcuLock(
    PMT7921U_DEVICE_CONTEXT DevCtx
)
{
    WdfWaitLockAcquire(DevCtx->McuLock, NULL);
}

static VOID
Mt7921uMcuExpect(
    _In_ PMT7921U_DEVICE_CONTEXT DevCtx,
    _In_ BOOLEAN Active,
    _In_ uint32_t Cmd
)
{
    KIRQL oldIrql;

    KeAcquireSpinLock(&DevCtx->McuRespLock, &oldIrql);
    DevCtx->McuWaitActive = Active;
    if (Active) {
        DevCtx->McuWaitCmd = Cmd;
        DevCtx->McuExpectedSeq = DevCtx->McuTxSeq;
        DevCtx->McuRespLen = 0;
        KeClearEvent(&DevCtx->McuRespEvent);
    }
    KeReleaseSpinLock(&DevCtx->McuRespLock, oldIrql);
}

_Use_decl_annotations_
NTSTATUS
Mt7921uMcuSubmit(
    PMT7921U_DEVICE_CONTEXT DevCtx,
    uint32_t Cmd,
    mt_status_t BuildStatus,
    BOOLEAN WaitResp,
    uint8_t *RespBuf,
    size_t RespCap,
    size_t *OutRespLen
)
{
    NTSTATUS status;

    if (OutRespLen != NULL) {
        *OutRespLen = 0;
    }
    if (BuildStatus != MT_OK) {
        WdfWaitLockRelease(DevCtx->McuLock);
        return (BuildStatus == MT_ERR_UNSUPPORTED) ? STATUS_NOT_SUPPORTED : STATUS_INVALID_PARAMETER;
    }

    if (DevCtx->BusHung == MT7921U_BUS_HUNG) {
        WdfWaitLockRelease(DevCtx->McuLock); /* do not add another timeout to the one that led here */
        return STATUS_DEVICE_NOT_READY;
    }

    if (WaitResp) {
        Mt7921uMcuExpect(DevCtx, TRUE, Cmd);
    }

    status = Mt7921uUsbSendBulkSync(DevCtx, MT_EP_OUT_INBAND_CMD, DevCtx->McuTxBuf, DevCtx->McuTxLen);
    if (NT_SUCCESS(status) && WaitResp) {
        LARGE_INTEGER timeout;
        timeout.QuadPart = -((LONGLONG)MT7921U_MCU_RESP_TIMEOUT_MS * 10000LL);
        status = KeWaitForSingleObject(&DevCtx->McuRespEvent, Executive, KernelMode, FALSE, &timeout);
        status = (status == STATUS_SUCCESS) ? STATUS_SUCCESS : STATUS_IO_TIMEOUT;
    }

    if (WaitResp) {
        /* From here on the completion routine no longer touches McuRespBuf; McuLock keeps others out. */
        Mt7921uMcuExpect(DevCtx, FALSE, 0);
        if (NT_SUCCESS(status)) {
            mt7921u_mcu_resp_view_t view;
            if (mt7921u_mcu_parse_rxd(Cmd, DevCtx->McuRespBuf, DevCtx->McuRespLen, 0, &view) != MT_OK) {
                status = STATUS_DEVICE_PROTOCOL_ERROR;
            } else if (mt7921u_mcu_check_response(Cmd, view.payload, view.payload_len) != MT_OK) {
                Mt7921uTrace(DPFLTR_ERROR_LEVEL, "Firmware refused command 0x%08x\n", Cmd);
                status = STATUS_IO_DEVICE_ERROR;
            } else if (RespBuf != NULL) {
                const size_t copyLen = min(RespCap, DevCtx->McuRespLen);
                RtlCopyMemory(RespBuf, DevCtx->McuRespBuf, copyLen);
                if (OutRespLen != NULL) {
                    *OutRespLen = copyLen; /* never more than the caller's buffer holds */
                }
            }
        }
    }

    if (!NT_SUCCESS(status)) {
        Mt7921uTrace(DPFLTR_ERROR_LEVEL, "Firmware command 0x%08x, sequence %u: failed, 0x%08X\n",
                     Cmd, DevCtx->McuTxSeq, status);
    } else {
        Mt7921uTrace(DPFLTR_TRACE_LEVEL, "Firmware command 0x%08x, sequence %u: ok, %u bytes back\n",
                     Cmd, DevCtx->McuTxSeq, WaitResp ? (ULONG)DevCtx->McuRespLen : 0u);
    }

    RtlSecureZeroMemory(DevCtx->McuTxBuf, DevCtx->McuTxLen); /* may have carried a key */
    WdfWaitLockRelease(DevCtx->McuLock);

    if (status == STATUS_IO_TIMEOUT) {
        Mt7921uTriggerRecovery(DevCtx, "firmware command timeout");
    }
    return status;
}

_Use_decl_annotations_
NTSTATUS
Mt7921uUsbSendMcuCmdSync(
    PMT7921U_DEVICE_CONTEXT DevCtx,
    uint32_t Cmd,
    const uint8_t *Body,
    size_t BodyLen,
    BOOLEAN WaitResp,
    uint8_t *RespBuf,
    size_t RespCap,
    size_t *OutRespLen
)
{
    Mt7921uMcuLock(DevCtx);
    mt_status_t st = mt7921u_mcu_build_usb_cmd(&DevCtx->McuSeq, Cmd, Body, BodyLen, MT7921U_MCU_OUT(DevCtx), NULL);
    return Mt7921uMcuSubmit(DevCtx, Cmd, st, WaitResp, RespBuf, RespCap, OutRespLen);
}

/* A message from the firmware: the response someone waits for, or an event. */
static VOID
Mt7921uOnMcuMessage(
    _In_ PMT7921U_DEVICE_CONTEXT DevCtx,
    _In_reads_bytes_(Len) const uint8_t *Raw,
    _In_ size_t Len
)
{
    KIRQL oldIrql;

    KeAcquireSpinLock(&DevCtx->McuRespLock, &oldIrql);
    if (DevCtx->McuWaitActive && DevCtx->McuRespLen == 0) {
        /* The waiting command decides about the header format, which is shorter for the patch commands. */
        mt7921u_mcu_resp_view_t view;
        if (mt7921u_mcu_parse_rxd(DevCtx->McuWaitCmd, Raw, Len, DevCtx->McuExpectedSeq, &view) == MT_OK &&
            !mt7921u_mcu_is_unsolicited(&view) &&
            mt7921u_mcu_check_response(DevCtx->McuWaitCmd, view.payload, view.payload_len) != MT_ERR_SEQ_MISMATCH) {
            DevCtx->McuRespLen = min(Len, sizeof(DevCtx->McuRespBuf));
            RtlCopyMemory(DevCtx->McuRespBuf, Raw, DevCtx->McuRespLen);
            KeSetEvent(&DevCtx->McuRespEvent, IO_NO_INCREMENT, FALSE);
            KeReleaseSpinLock(&DevCtx->McuRespLock, oldIrql);
            return;
        }
    }
    KeReleaseSpinLock(&DevCtx->McuRespLock, oldIrql);

    mt7921u_mcu_resp_view_t event;
    if (mt7921u_mcu_parse_rxd(0, Raw, Len, 0, &event) == MT_OK && mt7921u_mcu_is_unsolicited(&event)) {
        Mt7921uOnMcuEvent(DevCtx, &event);
    } else {
        Mt7921uTrace(DPFLTR_WARNING_LEVEL, "Unexpected message from the firmware, %u bytes: %08x %08x %08x %08x\n",
                     (ULONG)Len, mt_get_le32(Raw), (Len >= 28u) ? mt_get_le32(Raw + 24) : 0u,
                     (Len >= 32u) ? mt_get_le32(Raw + 28) : 0u, (Len >= 36u) ? mt_get_le32(Raw + 32) : 0u);
    }
}

/* Both bulk-IN pipes can carry both kinds of traffic, so the descriptor decides. */
static VOID
Mt7921uOnBulkIn(
    _In_ PMT7921U_DEVICE_CONTEXT DevCtx,
    _In_ WDFMEMORY Buffer,
    _In_ size_t NumBytesTransferred
)
{
    const uint8_t *raw = (const uint8_t *)WdfMemoryGetBuffer(Buffer, NULL);
    size_t len = 0;

    if (NumBytesTransferred < 4u || mt7921u_usb_rx_entry_len(raw, NumBytesTransferred, &len) != MT_OK) {
        return;
    }

    const uint32_t dw0 = mt_get_le32(raw);
    const uint32_t type = mt_field_get(MT_RXD0_PKT_TYPE, dw0);
    if (type == MT_RX_PKT_RX_EVENT && mt_field_get(MT_RXD0_PKT_FLAG, dw0) != 1u) {
        Mt7921uOnMcuMessage(DevCtx, raw, len);
    } else if (type == MT_RX_PKT_NORMAL || type == MT_RX_PKT_NORMAL_MCU || type == MT_RX_PKT_RX_EVENT) {
        Mt7921uOnRxPacket(DevCtx, raw, len);
    }
}

_Use_decl_annotations_
static VOID
Mt7921uEvtCmdRespReadComplete(
    WDFUSBPIPE Pipe,
    WDFMEMORY Buffer,
    size_t NumBytesTransferred,
    WDFCONTEXT Context
)
{
    UNREFERENCED_PARAMETER(Pipe);
    Mt7921uOnBulkIn((PMT7921U_DEVICE_CONTEXT)Context, Buffer, NumBytesTransferred);
}

_Use_decl_annotations_
static VOID
Mt7921uEvtDataRxReadComplete(
    WDFUSBPIPE Pipe,
    WDFMEMORY Buffer,
    size_t NumBytesTransferred,
    WDFCONTEXT Context
)
{
    UNREFERENCED_PARAMETER(Pipe);
    Mt7921uOnBulkIn((PMT7921U_DEVICE_CONTEXT)Context, Buffer, NumBytesTransferred);
}
