/*
 * SPDX-License-Identifier: BSD-3-Clause
 * NetAdapterCx transmit and receive queues. Windows exchanges 802.11 data frames with a Wi-Fi
 * adapter, but the chip adds and removes that header itself. Both directions therefore translate,
 * and everything in between handles Ethernet frames.
 */

#include "driver.h"

typedef struct _MT7921U_TXQ_CONTEXT {
    PMT7921U_DEVICE_CONTEXT DeviceCtx;
    NET_EXTENSION VirtualAddressExtension;
    NET_EXTENSION ExemptionExtension;
    uint8_t Tid;
    BOOLEAN NotificationEnabled;       /* TxLock */
} MT7921U_TXQ_CONTEXT, *PMT7921U_TXQ_CONTEXT;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(MT7921U_TXQ_CONTEXT, Mt7921uGetTxQueueContext)

typedef struct _MT7921U_RXQ_CONTEXT {
    PMT7921U_DEVICE_CONTEXT DeviceCtx;
    NET_EXTENSION VirtualAddressExtension;
} MT7921U_RXQ_CONTEXT, *PMT7921U_RXQ_CONTEXT;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(MT7921U_RXQ_CONTEXT, Mt7921uGetRxQueueContext)

static EVT_WDF_REQUEST_COMPLETION_ROUTINE Mt7921uEvtDataTxComplete;
static EVT_PACKET_QUEUE_START Mt7921uEvtTxQueueStart;
static EVT_PACKET_QUEUE_ADVANCE Mt7921uEvtTxQueueAdvance;
static EVT_PACKET_QUEUE_SET_NOTIFICATION_ENABLED Mt7921uEvtTxQueueSetNotificationEnabled;
static EVT_PACKET_QUEUE_CANCEL Mt7921uEvtTxQueueCancel;
static EVT_PACKET_QUEUE_START Mt7921uEvtRxQueueStart;
static EVT_PACKET_QUEUE_ADVANCE Mt7921uEvtRxQueueAdvance;
static EVT_PACKET_QUEUE_SET_NOTIFICATION_ENABLED Mt7921uEvtRxQueueSetNotificationEnabled;
static EVT_PACKET_QUEUE_CANCEL Mt7921uEvtRxQueueCancel;

/* ------------------------------------------------------------------ */
/* Transmit                                                            */
/* ------------------------------------------------------------------ */

/*
 * All requests and buffers are allocated once. When they run out, packets stay in the ring until
 * a transfer completes, which is the back-pressure the network stack needs.
 */
_Use_decl_annotations_
NTSTATUS
Mt7921uTxEntriesCreate(
    PMT7921U_DEVICE_CONTEXT DevCtx
)
{
    const size_t bufLen = mt7921u_usb_tx_size(MT_DATAPATH_MAX_FRAME_LEN);

    if (DevCtx->TxEntries[0].Request != NULL) {
        return STATUS_SUCCESS; /* PrepareHardware ran before */
    }

    for (ULONG i = 0; i < MT7921U_TX_ENTRIES; i++) {
        PMT7921U_TX_ENTRY entry = &DevCtx->TxEntries[i];
        WDF_OBJECT_ATTRIBUTES attrs;
        WDFREQUEST request;
        PVOID buffer;

        WDF_OBJECT_ATTRIBUTES_INIT(&attrs);
        attrs.ParentObject = DevCtx->UsbDevice;
        NTSTATUS status = WdfRequestCreate(
            &attrs, WdfUsbTargetPipeGetIoTarget(DevCtx->OutPipes[MT_EP_OUT_AC_BE]), &request);
        if (!NT_SUCCESS(status)) {
            return status;
        }
        attrs.ParentObject = request;
        status = WdfMemoryCreate(&attrs, NonPagedPoolNx, MT7921U_POOL_TAG, bufLen, &entry->Memory, &buffer);
        if (!NT_SUCCESS(status)) {
            WdfObjectDelete(request);
            return status;
        }
        entry->DeviceCtx = DevCtx;
        entry->Buffer = (uint8_t *)buffer;
        entry->Request = request;
        PushEntryList(&DevCtx->TxFree, &entry->Link);
        DevCtx->TxFreeCount++;
    }
    return STATUS_SUCCESS;
}

static PMT7921U_TX_ENTRY
Mt7921uTxEntryTake(
    _In_ PMT7921U_DEVICE_CONTEXT DevCtx
)
{
    KIRQL oldIrql;

    KeAcquireSpinLock(&DevCtx->TxLock, &oldIrql);
    PSINGLE_LIST_ENTRY link = PopEntryList(&DevCtx->TxFree);
    if (link != NULL) {
        DevCtx->TxFreeCount--;
    }
    KeReleaseSpinLock(&DevCtx->TxLock, oldIrql);
    return (link != NULL) ? CONTAINING_RECORD(link, MT7921U_TX_ENTRY, Link) : NULL;
}

static VOID
Mt7921uTxEntryReturn(
    _In_ PMT7921U_TX_ENTRY Entry
)
{
    PMT7921U_DEVICE_CONTEXT devCtx = Entry->DeviceCtx;
    KIRQL oldIrql;

    KeAcquireSpinLock(&devCtx->TxLock, &oldIrql);
    PushEntryList(&devCtx->TxFree, &Entry->Link);
    devCtx->TxFreeCount++;

    /*
     * Wake the queues that wait for a free entry. The lock keeps a queue from being cancelled in
     * between; the notification itself only signals the queue's execution context.
     */
    for (ULONG i = 0; i < MT7921U_MAX_TX_QUEUES; i++) {
        NETPACKETQUEUE queue = devCtx->TxQueues[i];
        if (queue != NULL && Mt7921uGetTxQueueContext(queue)->NotificationEnabled) {
            Mt7921uGetTxQueueContext(queue)->NotificationEnabled = FALSE;
            NetTxQueueNotifyMoreCompletedPacketsAvailable(queue);
        }
    }
    KeReleaseSpinLock(&devCtx->TxLock, oldIrql);
}

_Use_decl_annotations_
static VOID
Mt7921uEvtDataTxComplete(
    WDFREQUEST Request,
    WDFIOTARGET Target,
    PWDF_REQUEST_COMPLETION_PARAMS Params,
    WDFCONTEXT Context
)
{
    PMT7921U_TX_ENTRY entry = (PMT7921U_TX_ENTRY)Context;

    UNREFERENCED_PARAMETER(Request);
    UNREFERENCED_PARAMETER(Target);

    if (!NT_SUCCESS(Params->IoStatus.Status)) {
        Mt7921uStatAdd(&entry->DeviceCtx->Stats.tx_errors, 1u);
    }
    Mt7921uTxEntryReturn(entry);
}

static NTSTATUS
Mt7921uTxEntrySend(
    _In_ PMT7921U_TX_ENTRY Entry,
    _In_ mt_usb_out_ep_t Ep,
    _In_ size_t UsbLen
)
{
    WDFUSBPIPE pipe = Entry->DeviceCtx->OutPipes[Ep];
    WDF_REQUEST_REUSE_PARAMS reuse;
    WDFMEMORY_OFFSET range;

    WDF_REQUEST_REUSE_PARAMS_INIT(&reuse, WDF_REQUEST_REUSE_NO_FLAGS, STATUS_SUCCESS);
    NTSTATUS status = WdfRequestReuse(Entry->Request, &reuse);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    range.BufferOffset = 0;
    range.BufferLength = UsbLen;
    status = WdfUsbTargetPipeFormatRequestForWrite(pipe, Entry->Request, Entry->Memory, &range);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    WdfRequestSetCompletionRoutine(Entry->Request, Mt7921uEvtDataTxComplete, Entry);
    if (!WdfRequestSend(Entry->Request, WdfUsbTargetPipeGetIoTarget(pipe), WDF_NO_SEND_OPTIONS)) {
        status = WdfRequestGetStatus(Entry->Request);
        return NT_SUCCESS(status) ? STATUS_UNSUCCESSFUL : status;
    }
    return STATUS_SUCCESS;
}

/*
 * Copy one packet into `Buffer`, as an Ethernet frame behind the headroom. Returns its length, or 0
 * if it does not fit. The 802.11 frame starts so much earlier that the payload is usually in place.
 */
static size_t
Mt7921uTxGatherPacket(
    _In_ PMT7921U_TXQ_CONTEXT QueueCtx,
    _In_ const NET_PACKET *Packet,
    _In_ NET_RING *FragmentRing,
    _Inout_ uint8_t *Buffer
)
{
    uint8_t *eth = Buffer + MT_USB_TX_HEADROOM;
    uint8_t *frame = eth - MT_80211_OVERHEAD;
    uint8_t hdr[MT_ETH_HDR_LEN];
    size_t payload = 0;
    size_t total = 0;

    for (UINT32 i = 0; i < Packet->FragmentCount; i++) {
        const UINT32 index = (Packet->FragmentIndex + i) & FragmentRing->ElementIndexMask;
        const NET_FRAGMENT *frag = NetRingGetFragmentAtIndex(FragmentRing, index);
        const NET_FRAGMENT_VIRTUAL_ADDRESS *va =
            NetExtensionGetFragmentVirtualAddress(&QueueCtx->VirtualAddressExtension, index);
        const size_t len = (size_t)frag->ValidLength;

        if (va->VirtualAddress == NULL || len > MT_DATAPATH_MAX_FRAME_LEN + MT_80211_OVERHEAD - total) {
            return 0;
        }
        RtlCopyMemory(frame + total, (const uint8_t *)va->VirtualAddress + frag->Offset, len);
        total += len;
    }

    if (mt7921u_80211_to_ethernet(frame, total, hdr, &payload) != MT_OK ||
        total - payload > MT_DATAPATH_MAX_FRAME_LEN - MT_ETH_HDR_LEN) {
        return 0;
    }
    if (frame + payload != eth + MT_ETH_HDR_LEN) {
        RtlMoveMemory(eth + MT_ETH_HDR_LEN, frame + payload, total - payload);
    }
    RtlCopyMemory(eth, hdr, MT_ETH_HDR_LEN);
    return MT_ETH_HDR_LEN + total - payload;
}

/* Returns FALSE when the packet has to wait for a free entry. */
static BOOLEAN
Mt7921uTxPacket(
    _In_ PMT7921U_TXQ_CONTEXT QueueCtx,
    _In_ UINT32 PacketIndex,
    _In_ const NET_PACKET *Packet,
    _In_ NET_RING *FragmentRing
)
{
    PMT7921U_DEVICE_CONTEXT devCtx = QueueCtx->DeviceCtx;

    if (!devCtx->TxLinkUp) {
        Mt7921uStatAdd(&devCtx->Stats.tx_errors, 1u);
        return TRUE;
    }

    PMT7921U_TX_ENTRY entry = Mt7921uTxEntryTake(devCtx);
    if (entry == NULL) {
        return FALSE;
    }

    const uint8_t *eth = entry->Buffer + MT_USB_TX_HEADROOM;
    const size_t ethLen = Mt7921uTxGatherPacket(QueueCtx, Packet, FragmentRing, entry->Buffer);
    BOOLEAN send = ethLen != 0;

    if (send) {
        UINT8 exemption = DOT11_EXEMPT_NO_EXEMPTION;
        if (QueueCtx->ExemptionExtension.Enabled) {
            exemption = (UINT8)WifiExtensionGetExemptionAction(&QueueCtx->ExemptionExtension, PacketIndex)->ExemptionAction;
        }

        mt7921u_data_tx_opts_t opts;
        RtlZeroMemory(&opts, sizeof(opts));
        opts.wlan_idx = MT_MLME_PEER_WCID;
        opts.tid = QueueCtx->Tid;
        opts.qos = devCtx->TxQos != FALSE;
        opts.protect = devCtx->TxProtect && exemption != DOT11_EXEMPT_ALWAYS;
        opts.hw_amsdu = devCtx->TxHwAmsdu && opts.protect == (devCtx->TxNeedKey != FALSE);
        RtlCopyMemory(opts.bssid, devCtx->TxBssid, 6);
        opts.min_rate = devCtx->TxMinRate;
        opts.num_antennas = (devCtx->NicCap.nss == 1u) ? 1u : 2u;

        /* On an encrypted network only the key handshake may leave before there is a key. */
        if (devCtx->TxNeedKey && !devCtx->TxProtect && exemption == DOT11_EXEMPT_NO_EXEMPTION &&
            mt_get_be16(eth + 12) != MT_ETH_TYPE_EAPOL) {
            send = FALSE;
        }

        size_t usbLen = 0;
        mt_usb_out_ep_t ep = MT_EP_OUT_AC_BE;
        const BOOLEAN multicast = (eth[0] & 1u) != 0u;
        send = send &&
               mt7921u_finish_usb_data_tx(entry->Buffer, mt7921u_usb_tx_size(MT_DATAPATH_MAX_FRAME_LEN), ethLen,
                                          &opts, &usbLen, &ep) == MT_OK &&
               NT_SUCCESS(Mt7921uTxEntrySend(entry, ep, usbLen));
        if (send) {
            /* The entry now belongs to its completion routine. */
            Mt7921uStatAdd(&devCtx->Stats.tx_packets, 1u);
            Mt7921uStatAdd(&devCtx->Stats.tx_bytes, ethLen);
            if (multicast) {
                Mt7921uStatAdd(&devCtx->Stats.tx_multicast, 1u);
            }
        }
    }
    if (!send) {
        Mt7921uStatAdd(&devCtx->Stats.tx_errors, 1u);
        Mt7921uTxEntryReturn(entry);
    }
    return TRUE;
}

/* Runs before a queue is used, also after Windows has paused it, which cancels it. */
_Use_decl_annotations_
static VOID
Mt7921uEvtTxQueueStart(
    NETPACKETQUEUE TxQueue
)
{
    PMT7921U_TXQ_CONTEXT qCtx = Mt7921uGetTxQueueContext(TxQueue);
    PMT7921U_DEVICE_CONTEXT devCtx = qCtx->DeviceCtx;
    KIRQL oldIrql;

    KeAcquireSpinLock(&devCtx->TxLock, &oldIrql);
    qCtx->NotificationEnabled = FALSE;
    for (ULONG i = 0; i < MT7921U_MAX_TX_QUEUES; i++) { /* never more queues than declared */
        if (devCtx->TxQueues[i] == NULL) {
            devCtx->TxQueues[i] = TxQueue;
            break;
        }
    }
    KeReleaseSpinLock(&devCtx->TxLock, oldIrql);
}

_Use_decl_annotations_
static VOID
Mt7921uEvtTxQueueAdvance(
    NETPACKETQUEUE TxQueue
)
{
    PMT7921U_TXQ_CONTEXT qCtx = Mt7921uGetTxQueueContext(TxQueue);
    NET_RING_COLLECTION const *rings = NetTxQueueGetRingCollection(TxQueue);
    NET_RING *pktRing = rings->Rings[NetRingTypePacket];
    NET_RING *fragRing = rings->Rings[NetRingTypeFragment];

    while (pktRing->BeginIndex != pktRing->EndIndex) {
        NET_PACKET *pkt = NetRingGetPacketAtIndex(pktRing, pktRing->BeginIndex);

        if (!pkt->Ignore) {
            if (!Mt7921uTxPacket(qCtx, pktRing->BeginIndex, pkt, fragRing)) {
                break; /* a completed transfer triggers the next call */
            }
            fragRing->BeginIndex = (pkt->FragmentIndex + pkt->FragmentCount) & fragRing->ElementIndexMask;
        }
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
    PMT7921U_TXQ_CONTEXT qCtx = Mt7921uGetTxQueueContext(TxQueue);
    PMT7921U_DEVICE_CONTEXT devCtx = qCtx->DeviceCtx;
    NET_RING *pktRing = NetTxQueueGetRingCollection(TxQueue)->Rings[NetRingTypePacket];
    KIRQL oldIrql;

    KeAcquireSpinLock(&devCtx->TxLock, &oldIrql);
    /* An entry may have come back after the last Advance call found none. */
    if (NotificationEnabled && devCtx->TxFreeCount > 0 && pktRing->BeginIndex != pktRing->EndIndex) {
        qCtx->NotificationEnabled = FALSE;
        NetTxQueueNotifyMoreCompletedPacketsAvailable(TxQueue);
    } else {
        qCtx->NotificationEnabled = NotificationEnabled;
    }
    KeReleaseSpinLock(&devCtx->TxLock, oldIrql);
}

_Use_decl_annotations_
static VOID
Mt7921uEvtTxQueueCancel(
    NETPACKETQUEUE TxQueue
)
{
    PMT7921U_DEVICE_CONTEXT devCtx = Mt7921uGetTxQueueContext(TxQueue)->DeviceCtx;
    NET_RING_COLLECTION const *rings = NetTxQueueGetRingCollection(TxQueue);
    KIRQL oldIrql;

    KeAcquireSpinLock(&devCtx->TxLock, &oldIrql);
    for (ULONG i = 0; i < MT7921U_MAX_TX_QUEUES; i++) {
        if (devCtx->TxQueues[i] == TxQueue) {
            devCtx->TxQueues[i] = NULL;
        }
    }
    KeReleaseSpinLock(&devCtx->TxLock, oldIrql);

    /* Packets are copied before they are sent, so the rings can be handed back at once. */
    rings->Rings[NetRingTypePacket]->BeginIndex = rings->Rings[NetRingTypePacket]->EndIndex;
    rings->Rings[NetRingTypeFragment]->BeginIndex = rings->Rings[NetRingTypeFragment]->EndIndex;
}

_Use_decl_annotations_
NTSTATUS
Mt7921uEvtAdapterCreateTxQueue(
    NETADAPTER Adapter,
    NETTXQUEUE_INIT *TxQueueInit
)
{
    PMT7921U_DEVICE_CONTEXT devCtx = Mt7921uGetAdapterContext(Adapter)->DeviceCtx;
    NET_PACKET_QUEUE_CONFIG config;
    WDF_OBJECT_ATTRIBUTES attrs;
    NETPACKETQUEUE queue = NULL;
    NET_EXTENSION_QUERY query;

    NET_PACKET_QUEUE_CONFIG_INIT(
        &config, Mt7921uEvtTxQueueAdvance, Mt7921uEvtTxQueueSetNotificationEnabled, Mt7921uEvtTxQueueCancel);
    config.EvtStart = Mt7921uEvtTxQueueStart;
    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attrs, MT7921U_TXQ_CONTEXT);
    NTSTATUS status = NetTxQueueCreate(TxQueueInit, &attrs, &config, &queue);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    PMT7921U_TXQ_CONTEXT qCtx = Mt7921uGetTxQueueContext(queue);
    qCtx->DeviceCtx = devCtx;
    qCtx->Tid = (uint8_t)(WifiTxQueueGetDemuxWmmInfo(queue) & 0x07u);

    NET_EXTENSION_QUERY_INIT(&query, NET_FRAGMENT_EXTENSION_VIRTUAL_ADDRESS_NAME,
                             NET_FRAGMENT_EXTENSION_VIRTUAL_ADDRESS_VERSION_1, NetExtensionTypeFragment);
    NetTxQueueGetExtension(queue, &query, &qCtx->VirtualAddressExtension);
    NET_EXTENSION_QUERY_INIT(&query, NET_PACKET_EXTENSION_WIFI_EXEMPTION_ACTION_NAME,
                             NET_PACKET_EXTENSION_WIFI_EXEMPTION_ACTION_VERSION_1, NetExtensionTypePacket);
    NetTxQueueGetExtension(queue, &query, &qCtx->ExemptionExtension);
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Receive                                                             */
/* ------------------------------------------------------------------ */

/* Tell the queue about buffered frames. RxLock held, which keeps the queue from being cancelled. */
static VOID
Mt7921uRxNotifyLocked(
    _In_ PMT7921U_DEVICE_CONTEXT DevCtx
)
{
    if (DevCtx->RxDeliver && DevCtx->RxNotificationEnabled && DevCtx->RxQueue != NULL && mt7921u_rx_pool_peek(DevCtx->RxPool) != NULL) {
        DevCtx->RxNotificationEnabled = FALSE;
        NetRxQueueNotifyMoreReceivedPacketsAvailable(DevCtx->RxQueue);
    }
}

/* Should the stack see this frame? RxLock held. */
static BOOLEAN
Mt7921uRxAcceptLocked(
    _In_ PMT7921U_DEVICE_CONTEXT DevCtx,
    _In_ const mt7921u_rxd_info_t *Info,
    _In_reads_bytes_(MT_ETH_HDR_LEN) const uint8_t *Eth
)
{
    const BOOLEAN multicast = (Eth[0] & 1u) != 0u;

    if (!multicast) {
        if (!mt_mac_equal(Eth, DevCtx->RxOwnMac)) {
            return FALSE;
        }
    } else {
        if (mt_mac_equal(Eth + 6, DevCtx->RxOwnMac)) {
            return FALSE; /* our own frame, repeated by the access point */
        }
        if (!mt_mac_is_broadcast(Eth) &&
            (DevCtx->PacketFilterMask & MT_WDI_PKT_FILTER_MULTICAST) != 0u &&
            (DevCtx->PacketFilterMask & (MT_WDI_PKT_FILTER_ALL_MULTICAST | MT_WDI_PKT_FILTER_PROMISCUOUS)) == 0u &&
            !DevCtx->MulticastList.overflow) {
            BOOLEAN listed = FALSE;
            for (uint32_t i = 0; i < DevCtx->MulticastList.count && !listed; i++) {
                listed = mt_mac_equal(Eth, DevCtx->MulticastList.addrs[i]);
            }
            if (!listed) {
                return FALSE;
            }
        }
    }

    if (DevCtx->RxNeedKey && !Info->decrypted &&
        !mt7921u_rx_accept_plaintext(mt_get_be16(Eth + 12), multicast != FALSE,
                                     (multicast ? DevCtx->RxGroupKey : DevCtx->RxPairwiseKey) != FALSE,
                                     &DevCtx->PrivacyExemptions)) {
        Mt7921uStatAdd(&DevCtx->Stats.rx_decrypt_errors, 1u);
        return FALSE;
    }
    return TRUE;
}

/* Drop an A-MSDU as a whole when its first subframe gives it away. RxLock held. */
static BOOLEAN
Mt7921uRxIsForgedLocked(
    _In_ PMT7921U_DEVICE_CONTEXT DevCtx,
    _In_ const mt7921u_rxd_info_t *Info,
    _In_reads_bytes_(MT_ETH_HDR_LEN) const uint8_t *Eth
)
{
    if (!Info->is_amsdu) {
        DevCtx->RxDropAmsdu = FALSE;
    } else if (Info->amsdu_first) {
        DevCtx->RxDropAmsdu = mt7921u_rx_amsdu_is_forged(Eth) ? TRUE : FALSE;
    }
    return DevCtx->RxDropAmsdu;
}

static VOID
Mt7921uOnRxData(
    _In_ PMT7921U_DEVICE_CONTEXT DevCtx,
    _In_ const mt7921u_rxd_info_t *Info,
    _In_reads_bytes_(Info->payload_len) const uint8_t *Payload
)
{
    KIRQL oldIrql;
    BOOLEAN holds = FALSE;

    KeAcquireSpinLock(&DevCtx->RxLock, &oldIrql);
    mt7921u_rx_slot_t *slot = DevCtx->RxLinkUp ? mt7921u_rx_pool_alloc(DevCtx->RxPool) : NULL;
    size_t len = 0;

    if (slot == NULL) {
        Mt7921uStatAdd(&DevCtx->Stats.rx_drops, 1u);
    } else if (mt7921u_rx_to_ethernet(Payload, Info->payload_len, Info, slot->data, sizeof(slot->data), &len) != MT_OK ||
               Mt7921uRxIsForgedLocked(DevCtx, Info, slot->data) ||
               !Mt7921uRxAcceptLocked(DevCtx, Info, slot->data)) {
        Mt7921uStatAdd(&DevCtx->Stats.rx_drops, 1u);
        mt7921u_rx_pool_free(DevCtx->RxPool, slot);
    } else {
        const BOOLEAN multicast = (slot->data[0] & 1u) != 0u;

        slot->len = (uint16_t)len;
        slot->meta.is_multicast = multicast != FALSE;
        slot->meta.tid = Info->tid & 7u;
        slot->meta.seq = (uint16_t)(Info->seq_ctrl >> 4);
        slot->meta.reorder = !multicast && Info->has_fc && (Info->frame_control & 0x0080u) != 0u; /* QoS data */
        slot->meta.is_amsdu = Info->is_amsdu;
        slot->meta.amsdu_first = Info->amsdu_first;
        slot->meta.amsdu_last = Info->amsdu_last;
        slot->meta.check_pn = Info->decrypted && Info->has_pn;
        slot->meta.key_id = Info->key_id;
        slot->meta.pn = Info->pn;
        if (Info->decrypted) {
            Mt7921uStatAdd(&DevCtx->Stats.rx_decrypt_ok, 1u);
        }
        mt7921u_rx_pool_input(DevCtx->RxPool, slot, Mt7921uNowMs());
        Mt7921uRxNotifyLocked(DevCtx);
        holds = mt7921u_rx_pool_holds(DevCtx->RxPool);
    }
    KeReleaseSpinLock(&DevCtx->RxLock, oldIrql);

    if (holds) {
        Mt7921uArmTick(DevCtx);
    }
}

/* Beacons and probe responses go straight into the BSS cache: too many of them for the worker. */
static VOID
Mt7921uOnRxBeacon(
    _In_ PMT7921U_DEVICE_CONTEXT DevCtx,
    _In_ const mt7921u_rxd_info_t *Info,
    _In_reads_bytes_(Info->payload_len) const uint8_t *Frame
)
{
    const mt_band_id_t band = Info->is_6ghz ? MT_BAND_6GHZ : (Info->is_5ghz ? MT_BAND_5GHZ : MT_BAND_2GHZ);
    mt7921u_parsed_bss_t *bss = &DevCtx->Sta->ParsedBss;
    LARGE_INTEGER now;
    KIRQL oldIrql;

    KeQuerySystemTime(&now);
    KeAcquireSpinLock(&DevCtx->ScanLock, &oldIrql);
    if (mt7921u_parse_mgmt_beacon_or_probe(Frame, Info->payload_len, band, Info->channel_num,
                                           mt7921u_rxd_best_rssi(Info), bss) == MT_OK) {
        bss->host_time_100ns = (uint64_t)now.QuadPart;
        (void)mt7921u_bss_cache_upsert(&DevCtx->Sta->BssCache, bss);
    }
    KeReleaseSpinLock(&DevCtx->ScanLock, oldIrql);
}

/* The access point has given up on some frames, so do not wait for them. */
static VOID
Mt7921uOnRxBlockAckReq(
    _In_ PMT7921U_DEVICE_CONTEXT DevCtx,
    _In_reads_bytes_(20) const uint8_t *Frame
)
{
    KIRQL oldIrql;

    KeAcquireSpinLock(&DevCtx->RxLock, &oldIrql);
    if (DevCtx->RxLinkUp && mt_mac_equal(Frame + 4, DevCtx->RxOwnMac) && mt_mac_equal(Frame + 10, DevCtx->RxBssid)) {
        mt7921u_rx_pool_bar(DevCtx->RxPool, (uint8_t)(mt_get_le16(Frame + 16) >> 12), (uint16_t)(mt_get_le16(Frame + 18) >> 4));
        Mt7921uRxNotifyLocked(DevCtx);
    }
    KeReleaseSpinLock(&DevCtx->RxLock, oldIrql);
}

_Use_decl_annotations_
VOID
Mt7921uOnRxPacket(
    PMT7921U_DEVICE_CONTEXT DevCtx,
    const uint8_t *Raw,
    size_t Len
)
{
    mt7921u_rxd_info_t info;

    if (mt7921u_parse_rxd(Raw, Len, &info) != MT_OK || info.payload_len == 0u) {
        return;
    }
    if (info.fcs_error) {
        Mt7921uStatAdd(&DevCtx->Stats.rx_fcs_errors, 1u);
        return;
    }
    if (info.mic_error) {
        Mt7921uStatAdd(&DevCtx->Stats.rx_decrypt_errors, 1u);
        return;
    }

    const uint8_t *payload = Raw + info.payload_offset;
    if (info.hdr_translated_8023) {
        Mt7921uOnRxData(DevCtx, &info, payload);
        return;
    }
    if (info.payload_len < 20u) {
        return;
    }

    const uint16_t fc = mt_get_le16(payload);
    const uint32_t type = (uint32_t)(fc >> 2) & 3u;
    const uint32_t subtype = (uint32_t)(fc >> 4) & 15u;
    if (type == 1u && subtype == 8u) {
        Mt7921uOnRxBlockAckReq(DevCtx, payload);
        return;
    }
    if (info.payload_len < MT_IEEE80211_MGMT_HDR_LEN) {
        return;
    }
    if (type == MT_IEEE80211_FTYPE_MGMT) {
        if (subtype == MT_IEEE80211_STYPE_BEACON || subtype == MT_IEEE80211_STYPE_PROBE_RESP) {
            Mt7921uOnRxBeacon(DevCtx, &info, payload);
        } else {
            KIRQL oldIrql;
            KeAcquireSpinLock(&DevCtx->RxLock, &oldIrql);
            const BOOLEAN isProtected =
                mt7921u_rx_pool_mgmt_is_protected(DevCtx->RxPool, &info, payload, info.payload_len) ? TRUE : FALSE;
            KeReleaseSpinLock(&DevCtx->RxLock, oldIrql);
            Mt7921uQueueMgmtFrame(DevCtx, payload, info.payload_len, isProtected);
        }
    } else if (type == 2u && (subtype & 4u) == 0u) { /* data, but not a null frame */
        Mt7921uOnRxData(DevCtx, &info, payload);
    }
}

/*
 * The association request is about to go out. From now on data is buffered, because a fast access
 * point starts the key handshake long before the firmware has taken over the new station record.
 */
_Use_decl_annotations_
VOID
Mt7921uDatapathRxOpen(
    PMT7921U_DEVICE_CONTEXT DevCtx,
    BOOLEAN NeedKey
)
{
    KIRQL oldIrql;

    KeAcquireSpinLock(&DevCtx->RxLock, &oldIrql);
    if (!DevCtx->RxLinkUp) { /* a repeated request keeps what has arrived */
        mt7921u_rx_pool_reset(DevCtx->RxPool);
        RtlCopyMemory(DevCtx->RxOwnMac, DevCtx->MacAddr, 6);
        RtlCopyMemory(DevCtx->RxBssid, DevCtx->Sta->Mlme.bssid, 6);
        DevCtx->RxPairwiseKey = FALSE;
        DevCtx->RxGroupKey = FALSE;
        DevCtx->RxNeedKey = NeedKey;
        DevCtx->RxDeliver = FALSE;
        DevCtx->RxLinkUp = TRUE;
    }
    KeReleaseSpinLock(&DevCtx->RxLock, oldIrql);
}

/* Associated: let the stack send. */
_Use_decl_annotations_
VOID
Mt7921uDatapathTxOpen(
    PMT7921U_DEVICE_CONTEXT DevCtx,
    BOOLEAN NeedKey,
    BOOLEAN Qos,
    BOOLEAN HwAmsdu
)
{
    const mt7921u_sta_mlme_t *mlme = &DevCtx->Sta->Mlme;

    RtlCopyMemory(DevCtx->TxBssid, mlme->bssid, 6);
    DevCtx->TxMinRate = mt7921u_lowest_basic_rate(
        mlme->ap.rates, mlme->ap.num_rates, mlme->profile.chandef.band == MT_BAND_2GHZ);
    DevCtx->TxProtect = FALSE;
    DevCtx->TxNeedKey = NeedKey;
    DevCtx->TxQos = Qos;
    DevCtx->TxHwAmsdu = HwAmsdu;
    KeMemoryBarrier();
    DevCtx->TxLinkUp = TRUE;
}

/* The OS has been told about the association: hand over the buffered frames. */
_Use_decl_annotations_
VOID
Mt7921uDatapathDeliver(
    PMT7921U_DEVICE_CONTEXT DevCtx
)
{
    KIRQL oldIrql;

    KeAcquireSpinLock(&DevCtx->RxLock, &oldIrql);
    DevCtx->RxDeliver = DevCtx->RxLinkUp;
    Mt7921uRxNotifyLocked(DevCtx);
    KeReleaseSpinLock(&DevCtx->RxLock, oldIrql);
}

_Use_decl_annotations_
VOID
Mt7921uDatapathLinkDown(
    PMT7921U_DEVICE_CONTEXT DevCtx
)
{
    KIRQL oldIrql;

    DevCtx->TxLinkUp = FALSE;
    DevCtx->TxProtect = FALSE;

    KeAcquireSpinLock(&DevCtx->RxLock, &oldIrql);
    DevCtx->RxLinkUp = FALSE;
    DevCtx->RxDeliver = FALSE;
    DevCtx->RxPairwiseKey = FALSE;
    DevCtx->RxGroupKey = FALSE;
    mt7921u_rx_pool_reset(DevCtx->RxPool);
    KeReleaseSpinLock(&DevCtx->RxLock, oldIrql);
}

/* Follow an installed or deleted data key: replay counters, and what may stay unencrypted. */
_Use_decl_annotations_
VOID
Mt7921uDatapathSetKey(
    PMT7921U_DEVICE_CONTEXT DevCtx,
    const mt7921u_cipher_key_params_t *Key
)
{
    uint64_t rsc = 0;
    KIRQL oldIrql;

    for (int i = 5; i >= 0 && Key->has_rsc; i--) {
        rsc = (rsc << 8) | Key->rsc[i];
    }

    KeAcquireSpinLock(&DevCtx->RxLock, &oldIrql);
    if (Key->key_type == MT_KEY_PAIRWISE) {
        if (Key->is_install) {
            mt7921u_rx_pool_set_pairwise_key(DevCtx->RxPool, rsc);
        }
        DevCtx->RxPairwiseKey = Key->is_install ? TRUE : FALSE;
    } else if (Key->key_type == MT_KEY_GROUP && Key->is_install) {
        mt7921u_rx_pool_set_group_key(DevCtx->RxPool, Key->key_id, rsc);
        DevCtx->RxGroupKey = TRUE; /* stays set while any of the group keys may be in use */
    } else if (Key->key_type == MT_KEY_IGTK && Key->is_install) {
        mt7921u_rx_pool_set_igtk(DevCtx->RxPool, Key->key_id, rsc);
    }
    KeReleaseSpinLock(&DevCtx->RxLock, oldIrql);

    if (Key->key_type == MT_KEY_PAIRWISE) {
        DevCtx->TxProtect = Key->is_install ? TRUE : FALSE;
    }
}

/* Release frames that waited too long for a missing predecessor. */
_Use_decl_annotations_
VOID
Mt7921uRxTick(
    PMT7921U_DEVICE_CONTEXT DevCtx
)
{
    KIRQL oldIrql;

    KeAcquireSpinLock(&DevCtx->RxLock, &oldIrql);
    if (mt7921u_rx_pool_tick(DevCtx->RxPool, Mt7921uNowMs())) {
        Mt7921uRxNotifyLocked(DevCtx);
    }
    const BOOLEAN holds = mt7921u_rx_pool_holds(DevCtx->RxPool);
    KeReleaseSpinLock(&DevCtx->RxLock, oldIrql);

    if (holds) {
        Mt7921uArmTick(DevCtx);
    }
}

/* Runs before the queue is used, also after Windows has paused it, which cancels it. */
_Use_decl_annotations_
static VOID
Mt7921uEvtRxQueueStart(
    NETPACKETQUEUE RxQueue
)
{
    PMT7921U_DEVICE_CONTEXT devCtx = Mt7921uGetRxQueueContext(RxQueue)->DeviceCtx;
    KIRQL oldIrql;

    KeAcquireSpinLock(&devCtx->RxLock, &oldIrql);
    devCtx->RxQueue = RxQueue;
    devCtx->RxNotificationEnabled = FALSE;
    KeReleaseSpinLock(&devCtx->RxLock, oldIrql);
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
    const mt7921u_rx_slot_t *slot;
    KIRQL oldIrql;

    KeAcquireSpinLock(&devCtx->RxLock, &oldIrql);
    while (devCtx->RxDeliver && pktRing->BeginIndex != pktRing->EndIndex && fragRing->BeginIndex != fragRing->EndIndex &&
           (slot = mt7921u_rx_pool_peek(devCtx->RxPool)) != NULL) {
        const UINT32 fragIndex = fragRing->BeginIndex;
        NET_FRAGMENT *frag = NetRingGetFragmentAtIndex(fragRing, fragIndex);
        const NET_FRAGMENT_VIRTUAL_ADDRESS *va =
            NetExtensionGetFragmentVirtualAddress(&qCtx->VirtualAddressExtension, fragIndex);
        size_t len = 0;

        if (mt7921u_ethernet_to_80211(slot->data, slot->len, devCtx->RxBssid, (uint8_t *)va->VirtualAddress,
                                      (size_t)frag->Capacity, &len) != MT_OK) {
            /* Waiting would not make the frame fit, and would block everything behind it. */
            Mt7921uStatAdd(&devCtx->Stats.rx_drops, 1u);
            mt7921u_rx_pool_pop(devCtx->RxPool);
            continue;
        }

        NET_PACKET *pkt = NetRingGetPacketAtIndex(pktRing, pktRing->BeginIndex);
        frag->Offset = 0;
        frag->ValidLength = len;
        RtlZeroMemory(&pkt->Layout, sizeof(pkt->Layout)); /* unspecified: NetAdapterCx looks itself */
        pkt->FragmentIndex = fragIndex;
        pkt->FragmentCount = 1;

        Mt7921uStatAdd(&devCtx->Stats.rx_packets, 1u);
        Mt7921uStatAdd(&devCtx->Stats.rx_bytes, slot->len);
        if ((slot->data[0] & 1u) != 0u) {
            Mt7921uStatAdd(&devCtx->Stats.rx_multicast, 1u);
        }

        mt7921u_rx_pool_pop(devCtx->RxPool);
        fragRing->BeginIndex = NetRingIncrementIndex(fragRing, fragRing->BeginIndex);
        pktRing->BeginIndex = NetRingIncrementIndex(pktRing, pktRing->BeginIndex);
    }
    KeReleaseSpinLock(&devCtx->RxLock, oldIrql);
}

_Use_decl_annotations_
static VOID
Mt7921uEvtRxQueueSetNotificationEnabled(
    NETPACKETQUEUE RxQueue,
    BOOLEAN NotificationEnabled
)
{
    PMT7921U_DEVICE_CONTEXT devCtx = Mt7921uGetRxQueueContext(RxQueue)->DeviceCtx;
    KIRQL oldIrql;

    KeAcquireSpinLock(&devCtx->RxLock, &oldIrql);
    devCtx->RxNotificationEnabled = NotificationEnabled;
    Mt7921uRxNotifyLocked(devCtx); /* frames that arrived since the last Advance call */
    KeReleaseSpinLock(&devCtx->RxLock, oldIrql);
}

_Use_decl_annotations_
static VOID
Mt7921uEvtRxQueueCancel(
    NETPACKETQUEUE RxQueue
)
{
    PMT7921U_DEVICE_CONTEXT devCtx = Mt7921uGetRxQueueContext(RxQueue)->DeviceCtx;
    NET_RING_COLLECTION const *rings = NetRxQueueGetRingCollection(RxQueue);
    NET_RING *pktRing = rings->Rings[NetRingTypePacket];
    NET_RING *fragRing = rings->Rings[NetRingTypeFragment];
    KIRQL oldIrql;

    KeAcquireSpinLock(&devCtx->RxLock, &oldIrql);
    if (devCtx->RxQueue == RxQueue) {
        devCtx->RxQueue = NULL;
        devCtx->RxNotificationEnabled = FALSE;
    }
    KeReleaseSpinLock(&devCtx->RxLock, oldIrql);

    while (pktRing->BeginIndex != pktRing->EndIndex) {
        NetRingGetPacketAtIndex(pktRing, pktRing->BeginIndex)->Ignore = 1;
        pktRing->BeginIndex = NetRingIncrementIndex(pktRing, pktRing->BeginIndex);
    }
    fragRing->BeginIndex = fragRing->EndIndex;
}

_Use_decl_annotations_
NTSTATUS
Mt7921uEvtAdapterCreateRxQueue(
    NETADAPTER Adapter,
    NETRXQUEUE_INIT *RxQueueInit
)
{
    PMT7921U_DEVICE_CONTEXT devCtx = Mt7921uGetAdapterContext(Adapter)->DeviceCtx;
    NET_PACKET_QUEUE_CONFIG config;
    WDF_OBJECT_ATTRIBUTES attrs;
    NETPACKETQUEUE queue = NULL;
    NET_EXTENSION_QUERY query;

    NET_PACKET_QUEUE_CONFIG_INIT(
        &config, Mt7921uEvtRxQueueAdvance, Mt7921uEvtRxQueueSetNotificationEnabled, Mt7921uEvtRxQueueCancel);
    config.EvtStart = Mt7921uEvtRxQueueStart;
    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attrs, MT7921U_RXQ_CONTEXT);
    NTSTATUS status = NetRxQueueCreate(RxQueueInit, &attrs, &config, &queue);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    PMT7921U_RXQ_CONTEXT qCtx = Mt7921uGetRxQueueContext(queue);
    qCtx->DeviceCtx = devCtx;
    NET_EXTENSION_QUERY_INIT(&query, NET_FRAGMENT_EXTENSION_VIRTUAL_ADDRESS_NAME,
                             NET_FRAGMENT_EXTENSION_VIRTUAL_ADDRESS_VERSION_1, NetExtensionTypeFragment);
    NetRxQueueGetExtension(queue, &query, &qCtx->VirtualAddressExtension);
    return STATUS_SUCCESS;
}
