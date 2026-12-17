/*
 * SPDX-License-Identifier: BSD-3-Clause
 * NetAdapterCx 2.0+ TX and RX data queues for MT7921U (802.3 HW encap/decap offload).
 */

#include "driver.h"

typedef struct _MT7921U_TXQ_CONTEXT {
    PMT7921U_DEVICE_CONTEXT DeviceCtx;
    NET_EXTENSION VirtualAddressExtension;
    uint8_t WmmTid;
    uint8_t NextPid;
} MT7921U_TXQ_CONTEXT, *PMT7921U_TXQ_CONTEXT;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(MT7921U_TXQ_CONTEXT, Mt7921uGetTxQueueContext)

typedef struct _MT7921U_RXQ_CONTEXT {
    PMT7921U_DEVICE_CONTEXT DeviceCtx;
    NET_EXTENSION VirtualAddressExtension;
} MT7921U_RXQ_CONTEXT, *PMT7921U_RXQ_CONTEXT;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(MT7921U_RXQ_CONTEXT, Mt7921uGetRxQueueContext)

typedef struct _MT7921U_ASYNC_TX_CONTEXT {
    PMT7921U_DEVICE_CONTEXT DeviceCtx;
    uint8_t *UsbBuf;
} MT7921U_ASYNC_TX_CONTEXT, *PMT7921U_ASYNC_TX_CONTEXT;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(MT7921U_ASYNC_TX_CONTEXT, Mt7921uGetAsyncTxContext)

static EVT_WDF_REQUEST_COMPLETION_ROUTINE Mt7921uEvtAsyncDataTxComplete;
static EVT_PACKET_QUEUE_ADVANCE Mt7921uEvtTxQueueAdvance;
static EVT_PACKET_QUEUE_SET_NOTIFICATION_ENABLED Mt7921uEvtTxQueueSetNotificationEnabled;
static EVT_PACKET_QUEUE_CANCEL Mt7921uEvtTxQueueCancel;
static EVT_PACKET_QUEUE_ADVANCE Mt7921uEvtRxQueueAdvance;
static EVT_PACKET_QUEUE_SET_NOTIFICATION_ENABLED Mt7921uEvtRxQueueSetNotificationEnabled;
static EVT_PACKET_QUEUE_CANCEL Mt7921uEvtRxQueueCancel;

static VOID
Mt7921uEvtAsyncDataTxComplete(
    _In_ WDFREQUEST Request,
    _In_ WDFIOTARGET Target,
    _In_ PWDF_REQUEST_COMPLETION_PARAMS Params,
    _In_ WDFCONTEXT Context
)
{
    PMT7921U_ASYNC_TX_CONTEXT txCtx = (PMT7921U_ASYNC_TX_CONTEXT)Context;

    UNREFERENCED_PARAMETER(Target);

    if (txCtx != NULL) {
        if (!NT_SUCCESS(Params->IoStatus.Status) && txCtx->DeviceCtx != NULL) {
            InterlockedIncrement64((volatile LONG64 *)&txCtx->DeviceCtx->Stats.tx_errors);
        }
        if (txCtx->UsbBuf != NULL) {
            ExFreePoolWithTag(txCtx->UsbBuf, MT7921U_POOL_TAG);
            txCtx->UsbBuf = NULL;
        }
    }

    WdfObjectDelete(Request);
}

static NTSTATUS
Mt7921uSubmitAsyncBulkTx(
    _In_ PMT7921U_DEVICE_CONTEXT DevCtx,
    _In_ mt_usb_out_ep_t Ep,
    _In_reads_bytes_(UsbLen) uint8_t *UsbBuf,
    _In_ size_t UsbLen
)
{
    WDF_OBJECT_ATTRIBUTES reqAttrs;
    WDFREQUEST req = NULL;
    WDFMEMORY mem = NULL;
    PMT7921U_ASYNC_TX_CONTEXT txCtx;
    NTSTATUS status;

    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&reqAttrs, MT7921U_ASYNC_TX_CONTEXT);
    status = WdfRequestCreate(&reqAttrs, WdfUsbTargetPipeGetIoTarget(DevCtx->OutPipes[Ep]), &req);
    if (!NT_SUCCESS(status)) {
        ExFreePoolWithTag(UsbBuf, MT7921U_POOL_TAG);
        return status;
    }

    txCtx = Mt7921uGetAsyncTxContext(req);
    txCtx->DeviceCtx = DevCtx;
    txCtx->UsbBuf = UsbBuf;

    WDF_OBJECT_ATTRIBUTES memAttrs;
    WDF_OBJECT_ATTRIBUTES_INIT(&memAttrs);
    memAttrs.ParentObject = req;
    status = WdfMemoryCreatePreallocated(&memAttrs, UsbBuf, UsbLen, &mem);
    if (!NT_SUCCESS(status)) {
        ExFreePoolWithTag(UsbBuf, MT7921U_POOL_TAG);
        WdfObjectDelete(req);
        return status;
    }

    status = WdfUsbTargetPipeFormatRequestForWrite(DevCtx->OutPipes[Ep], req, mem, NULL);
    if (!NT_SUCCESS(status)) {
        ExFreePoolWithTag(UsbBuf, MT7921U_POOL_TAG);
        WdfObjectDelete(req);
        return status;
    }

    WdfRequestSetCompletionRoutine(req, Mt7921uEvtAsyncDataTxComplete, txCtx);
    if (!WdfRequestSend(req, WdfUsbTargetPipeGetIoTarget(DevCtx->OutPipes[Ep]), WDF_NO_SEND_OPTIONS)) {
        status = WdfRequestGetStatus(req);
        ExFreePoolWithTag(UsbBuf, MT7921U_POOL_TAG);
        WdfObjectDelete(req);
        return status;
    }

    return STATUS_SUCCESS;
}

_Use_decl_annotations_
static VOID
Mt7921uEvtTxQueueAdvance(
    NETPACKETQUEUE TxQueue
)
{
    PMT7921U_TXQ_CONTEXT qCtx = Mt7921uGetTxQueueContext(TxQueue);
    PMT7921U_DEVICE_CONTEXT devCtx = qCtx->DeviceCtx;
    NET_RING_COLLECTION const *rings = NetTxQueueGetRingCollection(TxQueue);
    NET_RING *pktRing = rings->Rings[NetRingTypePacket];
    NET_RING *fragRing = rings->Rings[NetRingTypeFragment];

    uint8_t linearFrame[MT_DATAPATH_MAX_FRAME_LEN];

    while (pktRing->BeginIndex != pktRing->EndIndex) {
        NET_PACKET *pkt = NetRingGetPacketAtIndex(pktRing, pktRing->BeginIndex);
        size_t totalLen = 0u;
        BOOLEAN drop = pkt->Ignore ? TRUE : FALSE;

        for (UINT32 i = 0u; i < pkt->FragmentCount; i++) {
            UINT32 fIdx = (pkt->FragmentIndex + i) & fragRing->ElementIndexMask;
            NET_FRAGMENT *frag = NetRingGetFragmentAtIndex(fragRing, fIdx);
            NET_FRAGMENT_VIRTUAL_ADDRESS const *va =
                NetExtensionGetFragmentVirtualAddress(&qCtx->VirtualAddressExtension, fIdx);

            if (va == NULL || va->VirtualAddress == NULL ||
                totalLen + frag->ValidLength > sizeof(linearFrame)) {
                drop = TRUE;
                break;
            }
            RtlCopyMemory(linearFrame + totalLen, (const uint8_t *)va->VirtualAddress + frag->Offset, frag->ValidLength);
            totalLen += frag->ValidLength;
        }

        if (!drop && totalLen >= MT_ETH_HDR_LEN) {
            size_t usbCap = mt7921u_usb_calc_bulk_tx_size(MT_USB_TXD_SIZE + totalLen);
            uint8_t *usbBuf = (uint8_t *)ExAllocatePool2(POOL_FLAG_NON_PAGED, usbCap, MT7921U_POOL_TAG);
            if (usbBuf != NULL) {
                mt7921u_data_tx_opts_t opts;
                RtlZeroMemory(&opts, sizeof(opts));
                opts.wlan_idx = MT_MLME_PEER_WCID;
                opts.own_mac_idx = 0u;
                opts.tid = qCtx->WmmTid;
                opts.pid = ++qCtx->NextPid;
                opts.link_encrypted = devCtx->Mlme.port_authorized;
                opts.checksum_offload = true;
                opts.exemptions = &devCtx->PrivacyExemptions;

                size_t usbLen = 0u;
                mt_usb_out_ep_t outEp = MT_EP_OUT_AC_BE;
                if (mt7921u_build_usb_data_tx(linearFrame, totalLen, &opts, usbBuf, usbCap, &usbLen, &outEp) == MT_OK) {
                    if (NT_SUCCESS(Mt7921uSubmitAsyncBulkTx(devCtx, outEp, usbBuf, usbLen))) {
                        InterlockedIncrement64((volatile LONG64 *)&devCtx->Stats.tx_packets);
                        InterlockedAdd64((volatile LONG64 *)&devCtx->Stats.tx_bytes, (LONG64)totalLen);
                    } else {
                        InterlockedIncrement64((volatile LONG64 *)&devCtx->Stats.tx_errors);
                    }
                } else {
                    ExFreePoolWithTag(usbBuf, MT7921U_POOL_TAG);
                    InterlockedIncrement64((volatile LONG64 *)&devCtx->Stats.tx_errors);
                }
            } else {
                InterlockedIncrement64((volatile LONG64 *)&devCtx->Stats.tx_errors);
            }
        }

        fragRing->BeginIndex = (pkt->FragmentIndex + pkt->FragmentCount) & fragRing->ElementIndexMask;
        pktRing->BeginIndex = NetRingIncrementIndex(pktRing, pktRing->BeginIndex);
    }
}

_Use_decl_annotations_
static VOID
Mt7921uEvtTxQueueSetNotificationEnabled(
    NETPACKETQUEUE TxQueue,
    BOOLEAN NotificationEnabled
)
{
    UNREFERENCED_PARAMETER(TxQueue);
    UNREFERENCED_PARAMETER(NotificationEnabled);
}

_Use_decl_annotations_
static VOID
Mt7921uEvtTxQueueCancel(
    NETPACKETQUEUE TxQueue
)
{
    NET_RING_COLLECTION const *rings = NetTxQueueGetRingCollection(TxQueue);
    NET_RING *pktRing = rings->Rings[NetRingTypePacket];
    NET_RING *fragRing = rings->Rings[NetRingTypeFragment];

    pktRing->BeginIndex = pktRing->EndIndex;
    fragRing->BeginIndex = fragRing->EndIndex;
}

_Use_decl_annotations_
static VOID
Mt7921uEvtRxQueueAdvance(
    NETPACKETQUEUE RxQueue
)
{
    PMT7921U_RXQ_CONTEXT qCtx = Mt7921uGetRxQueueContext(RxQueue);
    PMT7921U_DEVICE_CONTEXT devCtx = qCtx->DeviceCtx;
    NET_RING_COLLECTION const *rings = NetRxQueueGetRingCollection(RxQueue);
    NET_RING *pktRing = rings->Rings[NetRingTypePacket];
    NET_RING *fragRing = rings->Rings[NetRingTypeFragment];
    KIRQL oldIrql;

    while (pktRing->BeginIndex != pktRing->EndIndex) {
        UINT32 fIdx = fragRing->BeginIndex;
        NET_FRAGMENT *frag = NetRingGetFragmentAtIndex(fragRing, fIdx);
        NET_FRAGMENT_VIRTUAL_ADDRESS const *va =
            NetExtensionGetFragmentVirtualAddress(&qCtx->VirtualAddressExtension, fIdx);

        if (va == NULL || va->VirtualAddress == NULL) {
            break;
        }

        size_t rxLen = 0u;
        mt_status_t popSt;
        KeAcquireSpinLock(&devCtx->RxRingLock, &oldIrql);
        popSt = mt7921u_rx_ring_pop(
            &devCtx->RxStagingRing,
            (uint8_t *)va->VirtualAddress + frag->Offset,
            (size_t)(frag->Capacity - frag->Offset),
            &rxLen
        );
        KeReleaseSpinLock(&devCtx->RxRingLock, oldIrql);

        if (popSt != MT_OK) {
            break;
        }

        NET_PACKET *pkt = NetRingGetPacketAtIndex(pktRing, pktRing->BeginIndex);
        frag->ValidLength = (UINT64)rxLen;
        pkt->FragmentIndex = fIdx;
        pkt->FragmentCount = 1u;
        pkt->Layout.Layer2Type = NetPacketLayer2TypeEthernet;
        pkt->Layout.Layer2HeaderLength = MT_ETH_HDR_LEN;

        fragRing->BeginIndex = NetRingIncrementIndex(fragRing, fragRing->BeginIndex);
        pktRing->BeginIndex = NetRingIncrementIndex(pktRing, pktRing->BeginIndex);

        InterlockedIncrement64((volatile LONG64 *)&devCtx->Stats.rx_packets);
        InterlockedAdd64((volatile LONG64 *)&devCtx->Stats.rx_bytes, (LONG64)rxLen);
    }
}

_Use_decl_annotations_
static VOID
Mt7921uEvtRxQueueSetNotificationEnabled(
    NETPACKETQUEUE RxQueue,
    BOOLEAN NotificationEnabled
)
{
    PMT7921U_RXQ_CONTEXT qCtx = Mt7921uGetRxQueueContext(RxQueue);
    PMT7921U_DEVICE_CONTEXT devCtx = qCtx->DeviceCtx;
    KIRQL oldIrql;
    BOOLEAN hasBuffered = FALSE;

    KeAcquireSpinLock(&devCtx->RxRingLock, &oldIrql);
    devCtx->RxNotificationEnabled = NotificationEnabled;
    hasBuffered = (mt7921u_rx_ring_count(&devCtx->RxStagingRing) > 0u);
    KeReleaseSpinLock(&devCtx->RxRingLock, oldIrql);

    if (NotificationEnabled && hasBuffered) {
        NetRxQueueNotifyMoreReceivedPacketsAvailable(RxQueue);
    }
}

_Use_decl_annotations_
static VOID
Mt7921uEvtRxQueueCancel(
    NETPACKETQUEUE RxQueue
)
{
    PMT7921U_RXQ_CONTEXT qCtx = Mt7921uGetRxQueueContext(RxQueue);
    PMT7921U_DEVICE_CONTEXT devCtx = qCtx->DeviceCtx;
    NET_RING_COLLECTION const *rings = NetRxQueueGetRingCollection(RxQueue);
    NET_RING *pktRing = rings->Rings[NetRingTypePacket];
    NET_RING *fragRing = rings->Rings[NetRingTypeFragment];
    KIRQL oldIrql;

    KeAcquireSpinLock(&devCtx->RxRingLock, &oldIrql);
    devCtx->RxQueue = NULL;
    devCtx->RxNotificationEnabled = FALSE;
    mt7921u_rx_ring_init(&devCtx->RxStagingRing);
    KeReleaseSpinLock(&devCtx->RxRingLock, oldIrql);

    while (pktRing->BeginIndex != pktRing->EndIndex) {
        NET_PACKET *pkt = NetRingGetPacketAtIndex(pktRing, pktRing->BeginIndex);
        pkt->Ignore = 1;
        pktRing->BeginIndex = NetRingIncrementIndex(pktRing, pktRing->BeginIndex);
    }
    fragRing->BeginIndex = fragRing->EndIndex;
}

_Use_decl_annotations_
NTSTATUS
Mt7921uEvtAdapterCreateTxQueue(
    NETADAPTER Adapter,
    NETTXQUEUE_INIT *TxQueueInit
)
{
    PMT7921U_ADAPTER_CONTEXT adapterCtx = Mt7921uGetAdapterContext(Adapter);
    NET_PACKET_QUEUE_CONFIG txConfig;
    WDF_OBJECT_ATTRIBUTES attrs;
    NETPACKETQUEUE txQueue = NULL;
    PMT7921U_TXQ_CONTEXT qCtx;
    NTSTATUS status;

    NET_PACKET_QUEUE_CONFIG_INIT(
        &txConfig,
        Mt7921uEvtTxQueueAdvance,
        Mt7921uEvtTxQueueSetNotificationEnabled,
        Mt7921uEvtTxQueueCancel
    );

    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attrs, MT7921U_TXQ_CONTEXT);
    status = NetTxQueueCreate(TxQueueInit, &attrs, &txConfig, &txQueue);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    qCtx = Mt7921uGetTxQueueContext(txQueue);
    RtlZeroMemory(qCtx, sizeof(*qCtx));
    qCtx->DeviceCtx = adapterCtx->DeviceCtx;
    qCtx->WmmTid = (uint8_t)(WifiTxQueueGetDemux80211WmmInfo(txQueue) & 0x07u);

    NET_EXTENSION_QUERY extQuery;
    NET_EXTENSION_QUERY_INIT(&extQuery, NET_FRAGMENT_EXTENSION_VIRTUAL_ADDRESS_NAME,
                             NET_FRAGMENT_EXTENSION_VIRTUAL_ADDRESS_VERSION_1, NetExtensionTypeFragment);
    NetTxQueueGetExtension(txQueue, &extQuery, &qCtx->VirtualAddressExtension);
    return STATUS_SUCCESS;
}

_Use_decl_annotations_
NTSTATUS
Mt7921uEvtAdapterCreateRxQueue(
    NETADAPTER Adapter,
    NETRXQUEUE_INIT *RxQueueInit
)
{
    PMT7921U_ADAPTER_CONTEXT adapterCtx = Mt7921uGetAdapterContext(Adapter);
    PMT7921U_DEVICE_CONTEXT devCtx = adapterCtx->DeviceCtx;
    NET_PACKET_QUEUE_CONFIG rxConfig;
    WDF_OBJECT_ATTRIBUTES attrs;
    NETPACKETQUEUE rxQueue = NULL;
    PMT7921U_RXQ_CONTEXT qCtx;
    KIRQL oldIrql;
    NTSTATUS status;

    NET_PACKET_QUEUE_CONFIG_INIT(
        &rxConfig,
        Mt7921uEvtRxQueueAdvance,
        Mt7921uEvtRxQueueSetNotificationEnabled,
        Mt7921uEvtRxQueueCancel
    );

    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attrs, MT7921U_RXQ_CONTEXT);
    status = NetRxQueueCreate(RxQueueInit, &attrs, &rxConfig, &rxQueue);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    qCtx = Mt7921uGetRxQueueContext(rxQueue);
    RtlZeroMemory(qCtx, sizeof(*qCtx));
    qCtx->DeviceCtx = devCtx;

    NET_EXTENSION_QUERY extQuery;
    NET_EXTENSION_QUERY_INIT(&extQuery, NET_FRAGMENT_EXTENSION_VIRTUAL_ADDRESS_NAME,
                             NET_FRAGMENT_EXTENSION_VIRTUAL_ADDRESS_VERSION_1, NetExtensionTypeFragment);
    NetRxQueueGetExtension(rxQueue, &extQuery, &qCtx->VirtualAddressExtension);

    KeAcquireSpinLock(&devCtx->RxRingLock, &oldIrql);
    devCtx->RxQueue = rxQueue;
    KeReleaseSpinLock(&devCtx->RxRingLock, oldIrql);

    return STATUS_SUCCESS;
}

_Use_decl_annotations_
VOID
Mt7921uOnRxDataFrame8023(
    PMT7921U_DEVICE_CONTEXT DevCtx,
    const uint8_t *Frame,
    size_t FrameLen
)
{
    KIRQL oldIrql;
    NETPACKETQUEUE rxQueue = NULL;
    BOOLEAN notify = FALSE;

    KeAcquireSpinLock(&DevCtx->RxRingLock, &oldIrql);
    if (mt7921u_rx_ring_push(&DevCtx->RxStagingRing, Frame, FrameLen) == MT_OK) {
        if (DevCtx->RxQueue != NULL && DevCtx->RxNotificationEnabled) {
            rxQueue = DevCtx->RxQueue;
            notify = TRUE;
        }
    } else {
        InterlockedIncrement64((volatile LONG64 *)&DevCtx->Stats.rx_drops);
    }
    KeReleaseSpinLock(&DevCtx->RxRingLock, oldIrql);

    if (notify && rxQueue != NULL) {
        NetRxQueueNotifyMoreReceivedPacketsAvailable(rxQueue);
    }
}
