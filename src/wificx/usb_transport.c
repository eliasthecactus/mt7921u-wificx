/*
 * SPDX-License-Identifier: BSD-3-Clause
 * KMDF USB transport layer for MT7921U (EP0 vendor control + 2 Bulk-IN / 6 Bulk-OUT).
 */

#include "driver.h"

#define MT7921U_CTRL_MAX_RETRIES   10

static EVT_WDF_USB_READER_COMPLETION_ROUTINE Mt7921uEvtCmdRespReadComplete;
static EVT_WDF_USB_READER_COMPLETION_ROUTINE Mt7921uEvtDataRxReadComplete;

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

    WdfWaitLockAcquire(DevCtx->CtrlLock, NULL);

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

    WdfWaitLockRelease(DevCtx->CtrlLock);

    if (status == STATUS_IO_TIMEOUT &&
        InterlockedCompareExchange(&DevCtx->BusHung, 1, 0) == 0 &&
        DevCtx->RecoveryWorkItem != NULL) {
        KdPrintEx((DPFLTR_IHVNETWORK_ID, DPFLTR_ERROR_LEVEL,
            "mt7921u: USB EP0 control timeout — queueing WFSYS recovery\n"));
        WdfWorkItemEnqueue(DevCtx->RecoveryWorkItem);
    }

    return status;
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

    WDF_USB_DEVICE_CREATE_CONFIG_INIT(&usbCreateConfig, USBD_CLIENT_CONTRACT_VERSION_602);
    status = WdfUsbTargetDeviceCreateWithParameters(
        DevCtx->WdfDevice,
        &usbCreateConfig,
        WDF_NO_OBJECT_ATTRIBUTES,
        &DevCtx->UsbDevice
    );
    if (!NT_SUCCESS(status)) {
        return status;
    }

    WdfUsbTargetDeviceGetDeviceDescriptor(DevCtx->UsbDevice, &devDesc);
    DevCtx->UsbVid = devDesc.idVendor;
    DevCtx->UsbPid = devDesc.idProduct;
    DevCtx->DeviceInfo = mt7921u_lookup_usb_device(DevCtx->UsbVid, DevCtx->UsbPid);

    WDF_USB_DEVICE_SELECT_CONFIG_PARAMS_INIT_SINGLE_INTERFACE(&selectParams);
    status = WdfUsbTargetDeviceSelectConfig(DevCtx->UsbDevice, WDF_NO_OBJECT_ATTRIBUTES, &selectParams);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    DevCtx->UsbInterface = selectParams.Types.SingleInterface.ConfiguredUsbInterface;
    numPipes = WdfUsbInterfaceGetNumConfiguredPipes(DevCtx->UsbInterface);

    for (BYTE i = 0; i < numPipes; i++) {
        WDF_USB_PIPE_INFORMATION pipeInfo;
        WDFUSBPIPE pipe;

        WDF_USB_PIPE_INFORMATION_INIT(&pipeInfo);
        pipe = WdfUsbInterfaceGetConfiguredPipe(DevCtx->UsbInterface, i, &pipeInfo);
        if (pipe == NULL || pipeInfo.PipeType != WdfUsbPipeTypeBulk) {
            continue;
        }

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
        KdPrintEx((DPFLTR_IHVNETWORK_ID, DPFLTR_ERROR_LEVEL,
            "mt7921u: Unexpected bulk endpoints: in=%u (need %u), out=%u (need %u)\n",
            inIdx, MT_EP_IN_MAX, outIdx, MT_EP_OUT_MAX));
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
        4096
    );
    status = WdfUsbTargetPipeConfigContinuousReader(DevCtx->InPipes[MT_EP_IN_PKT_RX], &dataReaderCfg);
    return status;
}

_Use_decl_annotations_
NTSTATUS
Mt7921uUsbStartReaders(
    PMT7921U_DEVICE_CONTEXT DevCtx
)
{
    NTSTATUS status;

    if (DevCtx->ReadersActive) {
        return STATUS_SUCCESS;
    }

    for (uint32_t i = 0; i < MT_EP_IN_MAX; i++) {
        status = WdfIoTargetStart(WdfUsbTargetPipeGetIoTarget(DevCtx->InPipes[i]));
        if (!NT_SUCCESS(status)) {
            Mt7921uUsbStopReaders(DevCtx);
            return status;
        }
    }

    DevCtx->ReadersActive = TRUE;
    return STATUS_SUCCESS;
}

_Use_decl_annotations_
VOID
Mt7921uUsbStopReaders(
    PMT7921U_DEVICE_CONTEXT DevCtx
)
{
    if (!DevCtx->ReadersActive) {
        return;
    }

    for (uint32_t i = 0; i < MT_EP_IN_MAX; i++) {
        if (DevCtx->InPipes[i] != NULL) {
            WdfIoTargetStop(WdfUsbTargetPipeGetIoTarget(DevCtx->InPipes[i]), WdfIoTargetCancelSentIo);
        }
    }

    DevCtx->ReadersActive = FALSE;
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
    uint8_t *txBuf;
    size_t txCap;
    size_t txLen = 0;
    uint8_t seq = 0;
    uint8_t ep = 0;
    mt_status_t mstat;
    NTSTATUS status;
    KIRQL oldIrql;

    txCap = sizeof(mt7921u_mcu_txd_t) + BodyLen + MT_USB_HDR_SIZE + MT_USB_TAIL_SIZE + 8u;
    txBuf = (uint8_t *)ExAllocatePool2(POOL_FLAG_NON_PAGED, txCap, MT7921U_POOL_TAG);
    if (txBuf == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    WdfWaitLockAcquire(DevCtx->McuLock, NULL);

    mstat = mt7921u_mcu_build_usb_cmd(
        &DevCtx->McuSeq,
        Cmd,
        Body,
        BodyLen,
        txBuf,
        txCap,
        &txLen,
        &seq,
        &ep
    );
    if (mstat != MT_OK) {
        WdfWaitLockRelease(DevCtx->McuLock);
        ExFreePoolWithTag(txBuf, MT7921U_POOL_TAG);
        return STATUS_INVALID_PARAMETER;
    }

    if (WaitResp) {
        KeAcquireSpinLock(&DevCtx->McuRespLock, &oldIrql);
        DevCtx->McuWaitActive = TRUE;
        DevCtx->McuExpectedSeq = seq;
        DevCtx->McuRespLen = 0;
        KeClearEvent(&DevCtx->McuRespEvent);
        KeReleaseSpinLock(&DevCtx->McuRespLock, oldIrql);
    }

    status = Mt7921uUsbSendBulkSync(DevCtx, (mt_usb_out_ep_t)ep, txBuf, txLen);
    if (NT_SUCCESS(status) && WaitResp) {
        LARGE_INTEGER timeout;
        timeout.QuadPart = -((LONGLONG)MT7921U_MCU_RESP_TIMEOUT_MS * 10000LL);

        NTSTATUS waitStatus = KeWaitForSingleObject(
            &DevCtx->McuRespEvent,
            Executive,
            KernelMode,
            FALSE,
            &timeout
        );

        KeAcquireSpinLock(&DevCtx->McuRespLock, &oldIrql);
        DevCtx->McuWaitActive = FALSE;
        if (waitStatus == STATUS_SUCCESS) {
            size_t copyLen = DevCtx->McuRespLen;
            if (RespBuf != NULL && RespCap > 0) {
                if (copyLen > RespCap) {
                    copyLen = RespCap;
                }
                RtlCopyMemory(RespBuf, DevCtx->McuRespBuf, copyLen);
            }
            if (OutRespLen != NULL) {
                *OutRespLen = DevCtx->McuRespLen;
            }
            status = STATUS_SUCCESS;
        } else {
            status = STATUS_IO_TIMEOUT;
        }
        KeReleaseSpinLock(&DevCtx->McuRespLock, oldIrql);
    } else if (WaitResp) {
        KeAcquireSpinLock(&DevCtx->McuRespLock, &oldIrql);
        DevCtx->McuWaitActive = FALSE;
        KeReleaseSpinLock(&DevCtx->McuRespLock, oldIrql);
    }

    WdfWaitLockRelease(DevCtx->McuLock);
    ExFreePoolWithTag(txBuf, MT7921U_POOL_TAG);
    return status;
}

_Use_decl_annotations_
NTSTATUS
Mt7921uUsbSendPrebuiltMcuCmdSync(
    PMT7921U_DEVICE_CONTEXT DevCtx,
    const uint8_t *TxBuf,
    size_t TxLen,
    uint8_t ExpectedSeq,
    BOOLEAN WaitResp
)
{
    NTSTATUS status;
    KIRQL oldIrql;

    if (TxBuf == NULL || TxLen == 0) {
        return STATUS_INVALID_PARAMETER;
    }

    WdfWaitLockAcquire(DevCtx->McuLock, NULL);

    if (WaitResp) {
        KeAcquireSpinLock(&DevCtx->McuRespLock, &oldIrql);
        DevCtx->McuWaitActive = TRUE;
        DevCtx->McuExpectedSeq = ExpectedSeq;
        DevCtx->McuRespLen = 0;
        KeClearEvent(&DevCtx->McuRespEvent);
        KeReleaseSpinLock(&DevCtx->McuRespLock, oldIrql);
    }

    status = Mt7921uUsbSendBulkSync(DevCtx, MT_EP_OUT_INBAND_CMD, TxBuf, TxLen);
    if (NT_SUCCESS(status) && WaitResp) {
        LARGE_INTEGER timeout;
        timeout.QuadPart = -((LONGLONG)MT7921U_MCU_RESP_TIMEOUT_MS * 10000LL);

        NTSTATUS waitStatus = KeWaitForSingleObject(
            &DevCtx->McuRespEvent,
            Executive,
            KernelMode,
            FALSE,
            &timeout
        );

        KeAcquireSpinLock(&DevCtx->McuRespLock, &oldIrql);
        DevCtx->McuWaitActive = FALSE;
        KeReleaseSpinLock(&DevCtx->McuRespLock, oldIrql);
        status = (waitStatus == STATUS_SUCCESS) ? STATUS_SUCCESS : STATUS_IO_TIMEOUT;
    } else if (WaitResp) {
        KeAcquireSpinLock(&DevCtx->McuRespLock, &oldIrql);
        DevCtx->McuWaitActive = FALSE;
        KeReleaseSpinLock(&DevCtx->McuRespLock, oldIrql);
    }

    WdfWaitLockRelease(DevCtx->McuLock);
    return status;
}

static VOID
Mt7921uEvtCmdRespReadComplete(
    _In_ WDFUSBPIPE Pipe,
    _In_ WDFMEMORY Buffer,
    _In_ size_t NumBytesTransferred,
    _In_ WDFCONTEXT Context
)
{
    PMT7921U_DEVICE_CONTEXT devCtx = (PMT7921U_DEVICE_CONTEXT)Context;
    const uint8_t *raw;
    size_t pktLen = 0;
    KIRQL oldIrql;

    UNREFERENCED_PARAMETER(Pipe);

    if (NumBytesTransferred < MT_RXD_BASE_SIZE) {
        return;
    }

    raw = (const uint8_t *)WdfMemoryGetBuffer(Buffer, NULL);
    if (mt7921u_usb_rx_entry_len(raw, NumBytesTransferred, &pktLen) != MT_OK) {
        return;
    }

    KeAcquireSpinLock(&devCtx->McuRespLock, &oldIrql);
    BOOLEAN matchedSync = FALSE;
    if (devCtx->McuWaitActive && pktLen >= sizeof(mt7921u_mcu_rxd_t) - 4u) {
        const mt7921u_mcu_rxd_t *rxd = (const mt7921u_mcu_rxd_t *)raw;
        if (rxd->seq == devCtx->McuExpectedSeq) {
            size_t copyLen = pktLen;
            if (copyLen > sizeof(devCtx->McuRespBuf)) {
                copyLen = sizeof(devCtx->McuRespBuf);
            }
            RtlCopyMemory(devCtx->McuRespBuf, raw, copyLen);
            devCtx->McuRespLen = copyLen;
            KeSetEvent(&devCtx->McuRespEvent, IO_NO_INCREMENT, FALSE);
            matchedSync = TRUE;
        }
    }
    KeReleaseSpinLock(&devCtx->McuRespLock, oldIrql);

    /* Dispatch unsolicited MCU events (e.g., HW scan completion) */
    if (!matchedSync && pktLen >= sizeof(mt7921u_mcu_rxd_t)) {
        const mt7921u_mcu_rxd_t *rxd = (const mt7921u_mcu_rxd_t *)raw;
        if (rxd->eid == MT_MCU_EVENT_SCAN_DONE) {
            mt7921u_scan_done_info_t doneInfo;
            if (mt7921u_mcu_parse_scan_done_event(
                    raw + sizeof(mt7921u_mcu_rxd_t),
                    pktLen - sizeof(mt7921u_mcu_rxd_t),
                    &doneInfo) == MT_OK) {
                Mt7921uOnScanDoneEvent(devCtx, &doneInfo);
            }
        }
    }
}

static VOID
Mt7921uEvtDataRxReadComplete(
    _In_ WDFUSBPIPE Pipe,
    _In_ WDFMEMORY Buffer,
    _In_ size_t NumBytesTransferred,
    _In_ WDFCONTEXT Context
)
{
    PMT7921U_DEVICE_CONTEXT devCtx = (PMT7921U_DEVICE_CONTEXT)Context;
    const uint8_t *raw;
    mt7921u_rxd_info_t rxdInfo;

    UNREFERENCED_PARAMETER(Pipe);

    if (NumBytesTransferred < MT_RXD_BASE_SIZE) {
        return;
    }

    raw = (const uint8_t *)WdfMemoryGetBuffer(Buffer, NULL);
    if (mt7921u_parse_rxd(raw, NumBytesTransferred, &rxdInfo) != MT_OK) {
        return;
    }

    if (rxdInfo.fcs_error || rxdInfo.payload_len == 0u) {
        return;
    }

    if (rxdInfo.pkt_type == MT_RX_PKT_NORMAL || rxdInfo.pkt_type == MT_RX_PKT_NORMAL_MCU) {
        if (rxdInfo.hdr_translated_8023) {
            /* Hardware-decap 802.3 Ethernet data frame -> NetAdapterCx RX queue */
            Mt7921uOnRxDataFrame8023(devCtx, raw + rxdInfo.payload_offset, rxdInfo.payload_len);
        } else {
            /* Raw 802.11 management frame (Beacon / Probe Response / Auth / Assoc) */
            Mt7921uOnRxMgmtFrame(devCtx, &rxdInfo, raw + rxdInfo.payload_offset, rxdInfo.payload_len);
        }
    }
}
