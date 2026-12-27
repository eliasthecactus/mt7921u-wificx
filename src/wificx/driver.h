/*
 * SPDX-License-Identifier: BSD-3-Clause
 * Shared Windows ARM64 KMDF + NetAdapterCx + WiFiCx driver declarations.
 *
 * Threads and locks
 * -----------------
 * - Everything that talks to the firmware on behalf of the OS or the MLME runs at PASSIVE_LEVEL
 *   with StateLock held: the worker (worker.c), the recovery work item and the power callbacks.
 *   WiFiCx delivers commands at up to DISPATCH_LEVEL, so they are only queued there.
 * - Lock order: StateLock > McuLock > UsbCtrlLock > any spin lock. No spin lock nests in another.
 * - RxLock protects the RX pool, the RX queue handle and the receive policy. TxLock protects the
 *   TX entries and queue list. ScanLock protects the BSS cache. EventLock protects the command
 *   queue, the management frame ring and the event flags.
 */

#ifndef MT7921U_WIFICX_DRIVER_H
#define MT7921U_WIFICX_DRIVER_H

#ifdef MT7921U_HOST_SIM
#include "wdk_shim.h"   /* tests/test_driver_sim.c */
#else
#include <ntddk.h>
#include <wdf.h>
#include <usb.h>
#include <usbdlib.h>
#include <wdfusb.h>
#include <netadaptercx.h>
#include <net/virtualaddress.h>
#include <net/wifi/exemptionaction.h>
#include <wificx.h>
#include <ntstrsafe.h>
#endif

#include "mt7921u/types.h"
#include "mt7921u/regs.h"
#include "mt7921u/usb_proto.h"
#include "mt7921u/fw_format.h"
#include "mt7921u/ap_caps.h"
#include "mt7921u/mcu.h"
#include "mt7921u/mac_desc.h"
#include "mt7921u/datapath.h"
#include "mt7921u/mlme.h"
#include "mt7921u/radio_caps.h"
#include "mt7921u/scan.h"
#include "mt7921u/wdi_tlv.h"

#define MT7921U_POOL_TAG              '79TM'
#define MT7921U_USB_CTRL_TIMEOUT_MS   300
#define MT7921U_USB_BULK_TIMEOUT_MS   1000
#define MT7921U_MCU_RESP_TIMEOUT_MS   3000
#define MT7921U_MCU_RESP_MAX_BYTES    4096
#define MT7921U_MCU_TX_MAX_BYTES      4096
#define MT7921U_TICK_MS               50
#define MT7921U_SCAN_TIMEOUT_MS       15000
#define MT7921U_MAX_RECOVERY_FAILURES 3
#define MT7921U_IND_BUF_BYTES         32768
#define MT7921U_MGMT_RING_SLOTS       16
#define MT7921U_MGMT_FRAME_MAX        2304
#define MT7921U_TX_ENTRIES            128
#define MT7921U_MAX_TX_QUEUES         8
#define MT7921U_COMMAND_SLOTS         32
#define MT7921U_WDI_VERSION           WDI_VERSION_1_1_10 /* the first one with SAE parameters */

/* Values of BusHung */
#define MT7921U_BUS_OK                0
#define MT7921U_BUS_HUNG              1   /* recovery requested; firmware commands fail at once */
#define MT7921U_BUS_RESTARTING        2


/* A received management frame on its way from the USB completion to the worker */
typedef struct _MT7921U_MGMT_FRAME {
    uint16_t Len;
    BOOLEAN Decrypted;
    uint8_t Data[MT7921U_MGMT_FRAME_MAX];
} MT7921U_MGMT_FRAME;

/* A WDI task between its M3 completion and its M4 indication */
typedef struct _MT7921U_TASK {
    BOOLEAN Active;
    uint32_t MessageId;
    mt_wdi_msg_hdr_t Header;
} MT7921U_TASK, *PMT7921U_TASK;

/* Station state that is too large for the WDF context. One allocation, zeroed. */
typedef struct _MT7921U_STATION {
    /* StateLock */
    mt7921u_sta_mlme_t Mlme;
    mt7921u_connect_params_t ConnectParams;
    uint32_t ConnectIndex;             /* candidate being tried */
    uint32_t LastAssocStatus;
    uint8_t OldBssid[6];               /* left for a roam or reconnect */
    BOOLEAN HasOldBssid;
    BOOLEAN StaRecActive;              /* the firmware holds a record for Mlme.bssid */
    BOOLEAN LinkUp;
    mt7921u_mlme_event_out_t Event;
    mt7921u_scan_req_params_t ScanReq;
    uint8_t ScanSeqNum;
    uint64_t ScanDeadlineMs;
    MT7921U_TASK ScanTask;
    MT7921U_TASK ConnectTask;
    MT7921U_MGMT_FRAME RxFrame;        /* the worker's copy */
    uint8_t MgmtTxBuf[MT_USB_HDR_SIZE + MT_USB_TXD_SIZE + MT_MLME_MAX_MGMT_FRAME + 16u];
    uint8_t IndBuf[MT7921U_IND_BUF_BYTES];

    /* EventLock */
    MT7921U_MGMT_FRAME MgmtRing[MT7921U_MGMT_RING_SLOTS];
    uint32_t MgmtHead;
    uint32_t MgmtCount;

    /* ScanLock */
    mt7921u_bss_cache_t BssCache;
    mt7921u_parsed_bss_t ParsedBss;    /* scratch of the receive path */
} MT7921U_STATION, *PMT7921U_STATION;

/* One preallocated USB transmit buffer */
typedef struct _MT7921U_TX_ENTRY {
    SINGLE_LIST_ENTRY Link;
    struct _MT7921U_DEVICE_CONTEXT *DeviceCtx;
    WDFREQUEST Request;
    WDFMEMORY Memory;
    uint8_t *Buffer;
} MT7921U_TX_ENTRY, *PMT7921U_TX_ENTRY;

typedef struct _MT7921U_DEVICE_CONTEXT {
    WDFDEVICE WdfDevice;
    WDFUSBDEVICE UsbDevice;
    WDFUSBINTERFACE UsbInterface;
    WDFUSBPIPE InPipes[MT_EP_IN_MAX];
    WDFUSBPIPE OutPipes[MT_EP_OUT_MAX];

    WDFWAITLOCK StateLock;
    WDFWAITLOCK McuLock;
    WDFWAITLOCK UsbCtrlLock;

    /* Firmware command being built or sent (McuLock) */
    mt7921u_mcu_seq_t McuSeq;
    uint8_t McuTxBuf[MT7921U_MCU_TX_MAX_BYTES];
    size_t McuTxLen;
    uint8_t McuTxSeq;

    /* Response the sender waits for (McuRespLock) */
    KEVENT McuRespEvent;
    KSPIN_LOCK McuRespLock;
    BOOLEAN McuWaitActive;
    uint32_t McuWaitCmd;
    uint8_t McuExpectedSeq;
    uint8_t McuRespBuf[MT7921U_MCU_RESP_MAX_BYTES];
    size_t McuRespLen;

    /* Hardware identity and capabilities (written during bring-up only) */
    uint16_t UsbVid;
    uint16_t UsbPid;
    uint32_t ChipId;
    uint32_t ChipRev;
    uint8_t CountryCode[2];
    char FirmwareVersion[32];
    const mt7921u_usb_device_info_t *DeviceInfo;
    mt7921u_nic_capab_t NicCap;
    mt7921u_radio_profile_t RadioProfile;

    /* StateLock */
    BOOLEAN FwLoaded;
    BOOLEAN PipesStarted;
    BOOLEAN InD0;
    BOOLEAN SoftwareRadioOn;
    ULONG RecoveryFailures;
    uint8_t MacAddr[6];
    BOOLEAN BandDisallowed[MT_MAX_BANDS]; /* indexed by mt_band_id_t */
    NETADAPTER StationAdapter;
    uint16_t StationPortId;
    PMT7921U_STATION Sta;

    /* Worker input (EventLock) */
    KSPIN_LOCK EventLock;
    WIFIREQUEST Commands[MT7921U_COMMAND_SLOTS];
    ULONG CommandHead;
    ULONG CommandCount;
    BOOLEAN ScanDonePending;
    uint8_t ScanDoneSeq;
    BOOLEAN BeaconLossPending;
    WDFWORKITEM WorkerItem;
    WDFTIMER TickTimer;
    LONG TickArmed;
    LONG WorkerNeedsTick;
    KSPIN_LOCK ScanLock;

    /* Receive path (RxLock) */
    KSPIN_LOCK RxLock;
    mt7921u_rx_pool_t *RxPool;
    NETPACKETQUEUE RxQueue;
    BOOLEAN RxNotificationEnabled;
    BOOLEAN RxLinkUp;                  /* accept data frames */
    BOOLEAN RxDeliver;                 /* hand them to the stack, once it knows about the link */
    BOOLEAN RxPairwiseKey;
    BOOLEAN RxGroupKey;
    BOOLEAN RxNeedKey;                 /* the network is encrypted */
    BOOLEAN RxDropAmsdu;               /* skip the rest of a forged A-MSDU */
    uint8_t RxOwnMac[6];
    uint8_t RxBssid[6];
    mt_wdi_privacy_exemption_list_t PrivacyExemptions;
    uint32_t PacketFilterMask;
    mt_wdi_multicast_list_t MulticastList;
    LONG RxFilterPending;              /* the worker has to tell the firmware about the filter */

    /* Transmit path (TxLock, except for the policy flags, which are single bytes) */
    KSPIN_LOCK TxLock;
    SINGLE_LIST_ENTRY TxFree;
    ULONG TxFreeCount;
    MT7921U_TX_ENTRY TxEntries[MT7921U_TX_ENTRIES];
    NETPACKETQUEUE TxQueues[MT7921U_MAX_TX_QUEUES];
    volatile BOOLEAN TxLinkUp;
    volatile BOOLEAN TxProtect;        /* the pairwise key is installed */
    volatile BOOLEAN TxNeedKey;        /* the network is encrypted */
    volatile BOOLEAN TxQos;
    volatile BOOLEAN TxHwAmsdu;
    uint8_t TxBssid[6];                /* these two only change while TxLinkUp is FALSE */
    uint16_t TxMinRate;

    mt7921u_datapath_stats_t Stats;    /* interlocked */
    LONG BusHung;
    WDFWORKITEM RecoveryWorkItem;
} MT7921U_DEVICE_CONTEXT, *PMT7921U_DEVICE_CONTEXT;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(MT7921U_DEVICE_CONTEXT, Mt7921uGetDeviceContext)

typedef struct _MT7921U_ADAPTER_CONTEXT {
    PMT7921U_DEVICE_CONTEXT DeviceCtx;
} MT7921U_ADAPTER_CONTEXT, *PMT7921U_ADAPTER_CONTEXT;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(MT7921U_ADAPTER_CONTEXT, Mt7921uGetAdapterContext)

FORCEINLINE uint64_t
Mt7921uNowMs(VOID)
{
    return KeQueryInterruptTime() / 10000ull;
}

FORCEINLINE VOID
Mt7921uStatAdd(_Inout_ uint64_t *Counter, _In_ uint64_t Value)
{
    (void)InterlockedAdd64((volatile LONG64 *)Counter, (LONG64)Value);
}

/* driver.c */
DRIVER_INITIALIZE DriverEntry;
EVT_WDF_DRIVER_DEVICE_ADD Mt7921uEvtDriverDeviceAdd;
EVT_WDF_DRIVER_UNLOAD Mt7921uEvtDriverUnload;
EVT_WDF_OBJECT_CONTEXT_CLEANUP Mt7921uEvtDeviceContextCleanup;

/* device.c */
EVT_WDF_DEVICE_PREPARE_HARDWARE Mt7921uEvtDevicePrepareHardware;
EVT_WDF_DEVICE_RELEASE_HARDWARE Mt7921uEvtDeviceReleaseHardware;
EVT_WDF_DEVICE_D0_ENTRY Mt7921uEvtDeviceD0Entry;
EVT_WDF_DEVICE_D0_EXIT Mt7921uEvtDeviceD0Exit;
NTSTATUS Mt7921uReportWifiCapabilities(_In_ PMT7921U_DEVICE_CONTEXT DevCtx);

/* trace.c. Levels are DPFLTR_xxx_LEVEL: errors, warnings, info for each step, trace for each command. */
_IRQL_requires_(PASSIVE_LEVEL) VOID Mt7921uTraceStart(VOID);
_IRQL_requires_(PASSIVE_LEVEL) VOID Mt7921uTraceStop(VOID);
_IRQL_requires_max_(DISPATCH_LEVEL) VOID Mt7921uTrace(_In_ ULONG Level, _In_z_ _Printf_format_string_ PCSTR Format, ...);

/* usb_transport.c */
NTSTATUS Mt7921uUsbInit(_In_ PMT7921U_DEVICE_CONTEXT DevCtx);
NTSTATUS Mt7921uUsbStartPipes(_In_ PMT7921U_DEVICE_CONTEXT DevCtx);
VOID Mt7921uUsbStopPipes(_In_ PMT7921U_DEVICE_CONTEXT DevCtx);
NTSTATUS Mt7921uUsbReadReg32(_In_ PMT7921U_DEVICE_CONTEXT DevCtx, _In_ uint32_t Addr, _Out_ uint32_t *Value);
NTSTATUS Mt7921uUsbWriteReg32(_In_ PMT7921U_DEVICE_CONTEXT DevCtx, _In_ uint32_t Addr, _In_ uint32_t Value);
NTSTATUS Mt7921uUsbRmwReg32(_In_ PMT7921U_DEVICE_CONTEXT DevCtx, _In_ uint32_t Addr, _In_ uint32_t ClearMask, _In_ uint32_t SetBits);
NTSTATUS Mt7921uUsbUhwReadReg32(_In_ PMT7921U_DEVICE_CONTEXT DevCtx, _In_ uint32_t Addr, _Out_ uint32_t *Value);
NTSTATUS Mt7921uUsbUhwWriteReg32(_In_ PMT7921U_DEVICE_CONTEXT DevCtx, _In_ uint32_t Addr, _In_ uint32_t Value);
NTSTATUS Mt7921uUsbPowerOn(_In_ PMT7921U_DEVICE_CONTEXT DevCtx);
NTSTATUS Mt7921uUsbSendBulkSync(_In_ PMT7921U_DEVICE_CONTEXT DevCtx, _In_ mt_usb_out_ep_t Ep, _In_reads_bytes_(Len) const uint8_t *Data, _In_ size_t Len);
VOID Mt7921uTriggerRecovery(_In_ PMT7921U_DEVICE_CONTEXT DevCtx, _In_ PCSTR Reason);

/*
 * Send a firmware command. The builder and the send must not be separated, or two callers could
 * use the same sequence number:
 *
 *     Mt7921uMcuLock(DevCtx);
 *     st = mt7921u_mcu_build_..._cmd(&DevCtx->McuSeq, ..., MT7921U_MCU_OUT(DevCtx));
 *     status = Mt7921uMcuSubmit(DevCtx, command, st, WaitResp, ...);   // releases the lock
 */
#define MT7921U_MCU_OUT(DevCtx) \
    (DevCtx)->McuTxBuf, sizeof((DevCtx)->McuTxBuf), &(DevCtx)->McuTxLen, &(DevCtx)->McuTxSeq

_Acquires_lock_(DevCtx->McuLock)
VOID Mt7921uMcuLock(_In_ PMT7921U_DEVICE_CONTEXT DevCtx);

_Releases_lock_(DevCtx->McuLock)
NTSTATUS Mt7921uMcuSubmit(
    _In_ PMT7921U_DEVICE_CONTEXT DevCtx,
    _In_ uint32_t Cmd,
    _In_ mt_status_t BuildStatus,
    _In_ BOOLEAN WaitResp,
    _Out_writes_bytes_to_opt_(RespCap, *OutRespLen) uint8_t *RespBuf,
    _In_ size_t RespCap,
    _Out_opt_ size_t *OutRespLen
);

/* Build from a plain body and send. */
NTSTATUS Mt7921uUsbSendMcuCmdSync(
    _In_ PMT7921U_DEVICE_CONTEXT DevCtx,
    _In_ uint32_t Cmd,
    _In_reads_bytes_opt_(BodyLen) const uint8_t *Body,
    _In_ size_t BodyLen,
    _In_ BOOLEAN WaitResp,
    _Out_writes_bytes_to_opt_(RespCap, *OutRespLen) uint8_t *RespBuf,
    _In_ size_t RespCap,
    _Out_opt_ size_t *OutRespLen
);

/* firmware_load.c */
NTSTATUS Mt7921uHardwareBringUp(_In_ PMT7921U_DEVICE_CONTEXT DevCtx);
NTSTATUS Mt7921uHardwareRestart(_In_ PMT7921U_DEVICE_CONTEXT DevCtx);
NTSTATUS Mt7921uWfsysReset(_In_ PMT7921U_DEVICE_CONTEXT DevCtx);
NTSTATUS Mt7921uDmaInit(_In_ PMT7921U_DEVICE_CONTEXT DevCtx, _In_ BOOLEAN Resume);
NTSTATUS Mt7921uSetMacEnable(_In_ PMT7921U_DEVICE_CONTEXT DevCtx, _In_ BOOLEAN Enable);
NTSTATUS Mt7921uSetDevInfo(_In_ PMT7921U_DEVICE_CONTEXT DevCtx, _In_ BOOLEAN Enable);
VOID Mt7921uSetTiming(_In_ PMT7921U_DEVICE_CONTEXT DevCtx, _In_ BOOLEAN Is2Ghz, _In_ BOOLEAN ShortSlot);
EVT_WDF_WORKITEM Mt7921uEvtRecoveryWorkItem;

/* datapath_cx.c */
EVT_NET_ADAPTER_CREATE_TXQUEUE Mt7921uEvtAdapterCreateTxQueue;
EVT_NET_ADAPTER_CREATE_RXQUEUE Mt7921uEvtAdapterCreateRxQueue;
NTSTATUS Mt7921uTxEntriesCreate(_In_ PMT7921U_DEVICE_CONTEXT DevCtx);
VOID Mt7921uOnRxPacket(_In_ PMT7921U_DEVICE_CONTEXT DevCtx, _In_reads_bytes_(Len) const uint8_t *Raw, _In_ size_t Len);
VOID Mt7921uRxTick(_In_ PMT7921U_DEVICE_CONTEXT DevCtx);
VOID Mt7921uDatapathRxOpen(_In_ PMT7921U_DEVICE_CONTEXT DevCtx, _In_ BOOLEAN NeedKey);
VOID Mt7921uDatapathTxOpen(_In_ PMT7921U_DEVICE_CONTEXT DevCtx, _In_ BOOLEAN NeedKey, _In_ BOOLEAN Qos, _In_ BOOLEAN HwAmsdu);
VOID Mt7921uDatapathDeliver(_In_ PMT7921U_DEVICE_CONTEXT DevCtx);
VOID Mt7921uDatapathLinkDown(_In_ PMT7921U_DEVICE_CONTEXT DevCtx);
VOID Mt7921uDatapathSetKey(_In_ PMT7921U_DEVICE_CONTEXT DevCtx, _In_ const mt7921u_cipher_key_params_t *Key);

/* wdi_commands.c: commands from the OS and messages to it. StateLock held, PASSIVE_LEVEL. */
EVT_WIFI_DEVICE_CREATE_ADAPTER Mt7921uEvtWifiDeviceCreateAdapter;
EVT_WIFI_DEVICE_CREATE_WIFIDIRECTDEVICE Mt7921uEvtWifiDeviceCreateWifiDirectDevice;
NTSTATUS Mt7921uSendRxFilter(_In_ PMT7921U_DEVICE_CONTEXT DevCtx);
VOID Mt7921uProcessCommand(_In_ PMT7921U_DEVICE_CONTEXT DevCtx, _In_ WIFIREQUEST Request);
VOID Mt7921uIndicate(_In_ PMT7921U_DEVICE_CONTEXT DevCtx, _In_ uint32_t MessageId, _In_ mt_status_t BuildStatus, _In_ size_t Len);
VOID Mt7921uCompleteTask(_In_ PMT7921U_DEVICE_CONTEXT DevCtx, _Inout_ PMT7921U_TASK Task, _In_ NTSTATUS Status);

/* station.c: scanning and the connection. StateLock held, PASSIVE_LEVEL. */
VOID Mt7921uScanStart(_In_ PMT7921U_DEVICE_CONTEXT DevCtx);
VOID Mt7921uScanFinish(_In_ PMT7921U_DEVICE_CONTEXT DevCtx, _In_ NTSTATUS Status, _In_ BOOLEAN CancelFirmware);
VOID Mt7921uIndicateBssList(_In_ PMT7921U_DEVICE_CONTEXT DevCtx);
VOID Mt7921uConnectStart(_In_ PMT7921U_DEVICE_CONTEXT DevCtx);
VOID Mt7921uConnectAbort(_In_ PMT7921U_DEVICE_CONTEXT DevCtx, _In_ NTSTATUS Status, _In_ uint32_t AssocStatus);
VOID Mt7921uStationDisconnect(_In_ PMT7921U_DEVICE_CONTEXT DevCtx, _In_ uint16_t Reason, _In_ uint32_t AssocStatus);
VOID Mt7921uStationLost(_In_ PMT7921U_DEVICE_CONTEXT DevCtx, _In_ uint32_t AssocStatus);
VOID Mt7921uStationReset(_In_ PMT7921U_DEVICE_CONTEXT DevCtx);
NTSTATUS Mt7921uSetMacAddress(_In_ PMT7921U_DEVICE_CONTEXT DevCtx, _In_reads_bytes_(6) const uint8_t *Mac);
NTSTATUS Mt7921uInstallKey(_In_ PMT7921U_DEVICE_CONTEXT DevCtx, _In_ const mt7921u_cipher_key_params_t *Key);
NTSTATUS Mt7921uSaeParams(_In_ PMT7921U_DEVICE_CONTEXT DevCtx, _In_ const mt_wdi_sae_params_req_t *Params);
VOID Mt7921uRunMlmeEvent(_In_ PMT7921U_DEVICE_CONTEXT DevCtx);
BOOLEAN Mt7921uStationNeedsTick(_In_ PMT7921U_DEVICE_CONTEXT DevCtx);
VOID Mt7921uStationTick(_In_ PMT7921U_DEVICE_CONTEXT DevCtx);
VOID Mt7921uHandleMgmtFrame(_In_ PMT7921U_DEVICE_CONTEXT DevCtx);
VOID Mt7921uHandleBeaconLoss(_In_ PMT7921U_DEVICE_CONTEXT DevCtx);
VOID Mt7921uFillLinkState(_In_ PMT7921U_DEVICE_CONTEXT DevCtx, _Out_ mt_wdi_link_state_t *Link);

/* worker.c: hands work from DISPATCH_LEVEL to the functions above */
EVT_WIFI_DEVICE_SEND_COMMAND Mt7921uEvtWifiDeviceSendCommand;
EVT_WDF_WORKITEM Mt7921uEvtWorker;
EVT_WDF_TIMER Mt7921uEvtTickTimer;
VOID Mt7921uQueueMgmtFrame(_In_ PMT7921U_DEVICE_CONTEXT DevCtx, _In_reads_bytes_(Len) const uint8_t *Frame, _In_ size_t Len, _In_ BOOLEAN Decrypted);
VOID Mt7921uOnMcuEvent(_In_ PMT7921U_DEVICE_CONTEXT DevCtx, _In_ const mt7921u_mcu_resp_view_t *View);
VOID Mt7921uArmTick(_In_ PMT7921U_DEVICE_CONTEXT DevCtx);
VOID Mt7921uWorkerFailCommands(_In_ PMT7921U_DEVICE_CONTEXT DevCtx);

#endif /* MT7921U_WIFICX_DRIVER_H */
