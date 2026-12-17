/*
 * SPDX-License-Identifier: BSD-3-Clause
 * Shared Windows ARM64 KMDF + NetAdapterCx + WiFiCx driver declarations.
 */

#ifndef MT7921U_WIFICX_DRIVER_H
#define MT7921U_WIFICX_DRIVER_H

#include <ntddk.h>
#include <wdf.h>
#include <usb.h>
#include <wdfusb.h>
#include <netadaptercx.h>
#include <wificx.h>
#include <ntstrsafe.h>

#include "mt7921u/types.h"
#include "mt7921u/regs.h"
#include "mt7921u/usb_proto.h"
#include "mt7921u/fw_format.h"
#include "mt7921u/mcu.h"
#include "mt7921u/mac_desc.h"
#include "mt7921u/datapath.h"
#include "mt7921u/mlme.h"
#include "mt7921u/radio_caps.h"
#include "mt7921u/scan.h"
#include "mt7921u/wdi_tlv.h"

#define MT7921U_POOL_TAG              '79TM'
#define MT7921U_FW_DIR_PREFIX         L"\\SystemRoot\\System32\\drivers\\mt7921u\\"
#define MT7921U_USB_CTRL_TIMEOUT_MS   300
#define MT7921U_USB_BULK_TIMEOUT_MS   1000
#define MT7921U_MCU_RESP_TIMEOUT_MS   3000
#define MT7921U_MCU_RESP_MAX_BYTES    4096

typedef struct _MT7921U_DEVICE_CONTEXT {
    WDFDEVICE WdfDevice;
    WDFUSBDEVICE UsbDevice;
    WDFUSBINTERFACE UsbInterface;

    WDFUSBPIPE InPipes[MT_EP_IN_MAX];
    WDFUSBPIPE OutPipes[MT_EP_OUT_MAX];

    WDFWAITLOCK CtrlLock;
    WDFWAITLOCK McuLock;

    /* Synchronous MCU response wait state (completed by EP_IN_CMD_RESP reader) */
    KEVENT McuRespEvent;
    KSPIN_LOCK McuRespLock;
    BOOLEAN McuWaitActive;
    uint8_t McuExpectedSeq;
    uint8_t McuRespBuf[MT7921U_MCU_RESP_MAX_BYTES];
    size_t McuRespLen;

    /* Hardware identity and capabilities */
    uint16_t UsbVid;
    uint16_t UsbPid;
    uint32_t ChipId;
    uint32_t ChipRev;
    const mt7921u_usb_device_info_t *DeviceInfo;
    mt7921u_mcu_seq_t McuSeq;
    mt7921u_nic_capab_t NicCap;
    mt7921u_radio_profile_t RadioProfile;

    /* Phase 2 runtime WDI control state */
    BOOLEAN FwLoaded;
    BOOLEAN ReadersActive;
    BOOLEAN DeviceOpened;
    BOOLEAN SoftwareRadioOn;
    uint32_t CurrentPowerState;
    uint32_t PacketFilterMask;
    mt_wdi_privacy_exemption_list_t PrivacyExemptions;
    mt_wdi_multicast_list_t MulticastList;

    /* Phase 3 HW scan & BSS cache state */
    KSPIN_LOCK ScanLock;
    BOOLEAN ScanInProgress;
    uint8_t ScanSeqNum;
    uint16_t ScanPortId;
    WDFWORKITEM ScanCompleteWorkItem;
    mt7921u_bss_cache_t BssCache;

    /* Phase 4 Station MLME & security state */
    KSPIN_LOCK MlmeLock;
    mt7921u_sta_mlme_t Mlme;
    uint16_t ConnectPortId;
    WDFWORKITEM MlmeWorkItem;
    mt7921u_mlme_event_out_t PendingMlmeEvent;
    BOOLEAN HasPendingMlmeEvent;

    /* Phase 5 NetAdapterCx datapath, Modern Standby & bus-recovery state */
    KSPIN_LOCK RxRingLock;
    NETPACKETQUEUE RxQueue;
    BOOLEAN RxNotificationEnabled;
    mt7921u_rx_staging_ring_t RxStagingRing;
    mt7921u_datapath_stats_t Stats;
    LONG BusHung;
    WDFWORKITEM RecoveryWorkItem;
} MT7921U_DEVICE_CONTEXT, *PMT7921U_DEVICE_CONTEXT;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(MT7921U_DEVICE_CONTEXT, Mt7921uGetDeviceContext)

typedef struct _MT7921U_ADAPTER_CONTEXT {
    NETADAPTER NetAdapter;
    PMT7921U_DEVICE_CONTEXT DeviceCtx;
    BOOLEAN AdapterStarted;
} MT7921U_ADAPTER_CONTEXT, *PMT7921U_ADAPTER_CONTEXT;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(MT7921U_ADAPTER_CONTEXT, Mt7921uGetAdapterContext)

/* driver.c */
DRIVER_INITIALIZE DriverEntry;
EVT_WDF_DRIVER_DEVICE_ADD Mt7921uEvtDriverDeviceAdd;
EVT_WDF_OBJECT_CONTEXT_CLEANUP Mt7921uEvtDriverContextCleanup;

/* device.c */
EVT_WDF_DEVICE_PREPARE_HARDWARE Mt7921uEvtDevicePrepareHardware;
EVT_WDF_DEVICE_RELEASE_HARDWARE Mt7921uEvtDeviceReleaseHardware;
EVT_WDF_DEVICE_D0_ENTRY Mt7921uEvtDeviceD0Entry;
EVT_WDF_DEVICE_D0_EXIT Mt7921uEvtDeviceD0Exit;
NTSTATUS Mt7921uReportWifiCapabilities(_In_ PMT7921U_DEVICE_CONTEXT DevCtx);

/* usb_transport.c */
NTSTATUS Mt7921uUsbInit(_In_ PMT7921U_DEVICE_CONTEXT DevCtx);
NTSTATUS Mt7921uUsbStartReaders(_In_ PMT7921U_DEVICE_CONTEXT DevCtx);
VOID Mt7921uUsbStopReaders(_In_ PMT7921U_DEVICE_CONTEXT DevCtx);
NTSTATUS Mt7921uUsbReadReg32(_In_ PMT7921U_DEVICE_CONTEXT DevCtx, _In_ uint32_t Addr, _Out_ uint32_t *Value);
NTSTATUS Mt7921uUsbWriteReg32(_In_ PMT7921U_DEVICE_CONTEXT DevCtx, _In_ uint32_t Addr, _In_ uint32_t Value);
NTSTATUS Mt7921uUsbRmwReg32(_In_ PMT7921U_DEVICE_CONTEXT DevCtx, _In_ uint32_t Addr, _In_ uint32_t ClearMask, _In_ uint32_t SetBits);
NTSTATUS Mt7921uUsbUhwReadReg32(_In_ PMT7921U_DEVICE_CONTEXT DevCtx, _In_ uint32_t Addr, _Out_ uint32_t *Value);
NTSTATUS Mt7921uUsbUhwWriteReg32(_In_ PMT7921U_DEVICE_CONTEXT DevCtx, _In_ uint32_t Addr, _In_ uint32_t Value);
NTSTATUS Mt7921uUsbPowerOn(_In_ PMT7921U_DEVICE_CONTEXT DevCtx);
NTSTATUS Mt7921uUsbSendBulkSync(_In_ PMT7921U_DEVICE_CONTEXT DevCtx, _In_ mt_usb_out_ep_t Ep, _In_reads_bytes_(Len) const uint8_t *Data, _In_ size_t Len);
NTSTATUS Mt7921uUsbSendMcuCmdSync(
    _In_ PMT7921U_DEVICE_CONTEXT DevCtx,
    _In_ uint32_t Cmd,
    _In_reads_bytes_opt_(BodyLen) const uint8_t *Body,
    _In_ size_t BodyLen,
    _In_ BOOLEAN WaitResp,
    _Out_writes_bytes_opt_(RespCap) uint8_t *RespBuf,
    _In_ size_t RespCap,
    _Out_opt_ size_t *OutRespLen
);
NTSTATUS Mt7921uUsbSendPrebuiltMcuCmdSync(
    _In_ PMT7921U_DEVICE_CONTEXT DevCtx,
    _In_reads_bytes_(TxLen) const uint8_t *TxBuf,
    _In_ size_t TxLen,
    _In_ uint8_t ExpectedSeq,
    _In_ BOOLEAN WaitResp
);

/* firmware_load.c */
NTSTATUS Mt7921uHardwareBringUp(_In_ PMT7921U_DEVICE_CONTEXT DevCtx);
NTSTATUS Mt7921uWfsysReset(_In_ PMT7921U_DEVICE_CONTEXT DevCtx);
NTSTATUS Mt7921uDmaInit(_In_ PMT7921U_DEVICE_CONTEXT DevCtx, _In_ BOOLEAN Resume);
NTSTATUS Mt7921uLoadFirmwareAndBoot(_In_ PMT7921U_DEVICE_CONTEXT DevCtx);
NTSTATUS Mt7921uMacInit(_In_ PMT7921U_DEVICE_CONTEXT DevCtx);
EVT_WDF_WORKITEM Mt7921uEvtRecoveryWorkItem;

/* datapath_cx.c */
EVT_NET_ADAPTER_CREATE_TXQUEUE Mt7921uEvtAdapterCreateTxQueue;
EVT_NET_ADAPTER_CREATE_RXQUEUE Mt7921uEvtAdapterCreateRxQueue;
VOID Mt7921uOnRxDataFrame8023(
    _In_ PMT7921U_DEVICE_CONTEXT DevCtx,
    _In_reads_bytes_(FrameLen) const uint8_t *Frame,
    _In_ size_t FrameLen
);

/* wdi_commands.c */
EVT_WIFI_DEVICE_SEND_COMMAND Mt7921uEvtWifiDeviceSendCommand;
EVT_WIFI_DEVICE_CREATE_ADAPTER Mt7921uEvtWifiDeviceCreateAdapter;
EVT_WDF_WORKITEM Mt7921uEvtScanCompleteWorkItem;
EVT_WDF_WORKITEM Mt7921uEvtMlmeWorkItem;
NTSTATUS Mt7921uSendRawMgmtFrame(
    _In_ PMT7921U_DEVICE_CONTEXT DevCtx,
    _In_reads_bytes_(FrameLen) const uint8_t *Frame,
    _In_ size_t FrameLen
);
VOID Mt7921uOnRxMgmtFrame(
    _In_ PMT7921U_DEVICE_CONTEXT DevCtx,
    _In_ const mt7921u_rxd_info_t *RxdInfo,
    _In_reads_bytes_(FrameLen) const uint8_t *Frame,
    _In_ size_t FrameLen
);
VOID Mt7921uOnScanDoneEvent(
    _In_ PMT7921U_DEVICE_CONTEXT DevCtx,
    _In_ const mt7921u_scan_done_info_t *ScanDone
);

#endif /* MT7921U_WIFICX_DRIVER_H */
