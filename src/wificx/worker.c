/*
 * SPDX-License-Identifier: BSD-3-Clause
 * Hands commands, management frames and firmware events over from DISPATCH_LEVEL to one
 * PASSIVE_LEVEL worker.
 */

#include "driver.h"

_Use_decl_annotations_
VOID
Mt7921uEvtWifiDeviceSendCommand(
    WDFDEVICE Device,
    WIFIREQUEST SendRequest
)
{
    PMT7921U_DEVICE_CONTEXT devCtx = Mt7921uGetDeviceContext(Device);
    BOOLEAN queued = FALSE;
    KIRQL oldIrql;

    KeAcquireSpinLock(&devCtx->EventLock, &oldIrql);
    if (devCtx->CommandCount < MT7921U_COMMAND_SLOTS) {
        devCtx->Commands[(devCtx->CommandHead + devCtx->CommandCount) % MT7921U_COMMAND_SLOTS] = SendRequest;
        devCtx->CommandCount++;
        queued = TRUE;
    }
    KeReleaseSpinLock(&devCtx->EventLock, oldIrql);

    if (queued) {
        WdfWorkItemEnqueue(devCtx->WorkerItem);
    } else {
        WifiRequestComplete(SendRequest, STATUS_DEVICE_BUSY, 0);
    }
}

static WIFIREQUEST
Mt7921uTakeCommand(
    _In_ PMT7921U_DEVICE_CONTEXT DevCtx
)
{
    WIFIREQUEST request = NULL;
    KIRQL oldIrql;

    KeAcquireSpinLock(&DevCtx->EventLock, &oldIrql);
    if (DevCtx->CommandCount > 0) {
        request = DevCtx->Commands[DevCtx->CommandHead];
        DevCtx->CommandHead = (DevCtx->CommandHead + 1) % MT7921U_COMMAND_SLOTS;
        DevCtx->CommandCount--;
    }
    KeReleaseSpinLock(&DevCtx->EventLock, oldIrql);
    return request;
}

_Use_decl_annotations_
VOID
Mt7921uWorkerFailCommands(
    PMT7921U_DEVICE_CONTEXT DevCtx
)
{
    WIFIREQUEST request;

    while ((request = Mt7921uTakeCommand(DevCtx)) != NULL) {
        WifiRequestComplete(request, STATUS_DEVICE_NOT_READY, 0);
    }
}

_Use_decl_annotations_
VOID
Mt7921uQueueMgmtFrame(
    PMT7921U_DEVICE_CONTEXT DevCtx,
    const uint8_t *Frame,
    size_t Len,
    BOOLEAN Decrypted
)
{
    PMT7921U_STATION sta = DevCtx->Sta;
    KIRQL oldIrql;

    if (Len > MT7921U_MGMT_FRAME_MAX) {
        return;
    }

    KeAcquireSpinLock(&DevCtx->EventLock, &oldIrql);
    if (sta->MgmtCount < MT7921U_MGMT_RING_SLOTS) {
        MT7921U_MGMT_FRAME *slot = &sta->MgmtRing[(sta->MgmtHead + sta->MgmtCount) % MT7921U_MGMT_RING_SLOTS];
        RtlCopyMemory(slot->Data, Frame, Len);
        slot->Len = (uint16_t)Len;
        slot->Decrypted = Decrypted;
        sta->MgmtCount++;
    } /* else: drop it, the sender repeats management frames */
    KeReleaseSpinLock(&DevCtx->EventLock, oldIrql);

    WdfWorkItemEnqueue(DevCtx->WorkerItem);
}

static BOOLEAN
Mt7921uTakeMgmtFrame(
    _In_ PMT7921U_DEVICE_CONTEXT DevCtx
)
{
    PMT7921U_STATION sta = DevCtx->Sta;
    BOOLEAN found = FALSE;
    KIRQL oldIrql;

    KeAcquireSpinLock(&DevCtx->EventLock, &oldIrql);
    if (sta->MgmtCount > 0) {
        const MT7921U_MGMT_FRAME *slot = &sta->MgmtRing[sta->MgmtHead];
        sta->RxFrame.Len = slot->Len;
        sta->RxFrame.Decrypted = slot->Decrypted;
        RtlCopyMemory(sta->RxFrame.Data, slot->Data, slot->Len);
        sta->MgmtHead = (sta->MgmtHead + 1) % MT7921U_MGMT_RING_SLOTS;
        sta->MgmtCount--;
        found = TRUE;
    }
    KeReleaseSpinLock(&DevCtx->EventLock, oldIrql);
    return found;
}

/* An event from the firmware, at DISPATCH_LEVEL */
_Use_decl_annotations_
VOID
Mt7921uOnMcuEvent(
    PMT7921U_DEVICE_CONTEXT DevCtx,
    const mt7921u_mcu_resp_view_t *View
)
{
    mt7921u_scan_done_info_t done;
    KIRQL oldIrql;

    switch (View->eid) {
    case MT_MCU_EVENT_SCAN_DONE:
        if (mt7921u_mcu_parse_scan_done_event(View->payload, View->payload_len, &done) != MT_OK) {
            return;
        }
        KeAcquireSpinLock(&DevCtx->EventLock, &oldIrql);
        DevCtx->ScanDonePending = TRUE;
        DevCtx->ScanDoneSeq = done.seq_num;
        KeReleaseSpinLock(&DevCtx->EventLock, oldIrql);
        break;

    case MT_MCU_EVENT_BSS_BEACON_LOSS:
        KeAcquireSpinLock(&DevCtx->EventLock, &oldIrql);
        DevCtx->BeaconLossPending = TRUE;
        KeReleaseSpinLock(&DevCtx->EventLock, oldIrql);
        break;

    case MT_MCU_EVENT_COREDUMP:
        Mt7921uTriggerRecovery(DevCtx, "firmware crash");
        return;

    default:
        return;
    }
    WdfWorkItemEnqueue(DevCtx->WorkerItem);
}

_Use_decl_annotations_
VOID
Mt7921uArmTick(
    PMT7921U_DEVICE_CONTEXT DevCtx
)
{
    if (InterlockedExchange(&DevCtx->TickArmed, 1) == 0) {
        (void)WdfTimerStart(DevCtx->TickTimer, WDF_REL_TIMEOUT_IN_MS(MT7921U_TICK_MS));
    }
}

_Use_decl_annotations_
VOID
Mt7921uEvtTickTimer(
    WDFTIMER Timer
)
{
    PMT7921U_DEVICE_CONTEXT devCtx = Mt7921uGetDeviceContext(WdfTimerGetParentObject(Timer));

    InterlockedExchange(&devCtx->TickArmed, 0);
    Mt7921uRxTick(devCtx);
    InterlockedExchange(&devCtx->WorkerNeedsTick, 1);
    WdfWorkItemEnqueue(devCtx->WorkerItem);
}

_Use_decl_annotations_
VOID
Mt7921uEvtWorker(
    WDFWORKITEM WorkItem
)
{
    PMT7921U_DEVICE_CONTEXT devCtx = Mt7921uGetDeviceContext(WdfWorkItemGetParentObject(WorkItem));
    WIFIREQUEST request;
    KIRQL oldIrql;

    WdfWaitLockAcquire(devCtx->StateLock, NULL);

    while ((request = Mt7921uTakeCommand(devCtx)) != NULL) {
        Mt7921uProcessCommand(devCtx, request);
    }
    while (Mt7921uTakeMgmtFrame(devCtx)) {
        if (devCtx->InD0) {
            Mt7921uHandleMgmtFrame(devCtx);
        }
    }

    KeAcquireSpinLock(&devCtx->EventLock, &oldIrql);
    const BOOLEAN scanDone = devCtx->ScanDonePending;
    const uint8_t scanSeq = devCtx->ScanDoneSeq;
    const BOOLEAN beaconLoss = devCtx->BeaconLossPending;
    devCtx->ScanDonePending = FALSE;
    devCtx->BeaconLossPending = FALSE;
    KeReleaseSpinLock(&devCtx->EventLock, oldIrql);

    const BOOLEAN tick = InterlockedExchange(&devCtx->WorkerNeedsTick, 0) != 0;

    if (devCtx->InD0) {
        if (scanDone && scanSeq == devCtx->Sta->ScanSeqNum) { /* not one that was cancelled earlier */
            Mt7921uScanFinish(devCtx, STATUS_SUCCESS, FALSE);
        }
        if (InterlockedExchange(&devCtx->RxFilterPending, 0) != 0) {
            (void)Mt7921uSendRxFilter(devCtx);
        }
        if (beaconLoss) {
            Mt7921uHandleBeaconLoss(devCtx);
        }
        if (tick) {
            Mt7921uStationTick(devCtx);
        }
        if (Mt7921uStationNeedsTick(devCtx)) {
            Mt7921uArmTick(devCtx);
        }
    }

    WdfWaitLockRelease(devCtx->StateLock);
}
