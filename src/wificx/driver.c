/*
 * SPDX-License-Identifier: BSD-3-Clause
 * DriverEntry and EvtDriverDeviceAdd for the MT7921U Windows ARM64 WiFiCx driver.
 */

#include "driver.h"

#ifdef ALLOC_PRAGMA
#pragma alloc_text(INIT, DriverEntry)
#pragma alloc_text(PAGE, Mt7921uEvtDriverDeviceAdd)
#pragma alloc_text(PAGE, Mt7921uEvtDriverContextCleanup)
#endif

_Use_decl_annotations_
NTSTATUS
DriverEntry(
    PDRIVER_OBJECT DriverObject,
    PUNICODE_STRING RegistryPath
)
{
    WDF_DRIVER_CONFIG config;
    WDF_OBJECT_ATTRIBUTES attributes;
    NTSTATUS status;

    WDF_OBJECT_ATTRIBUTES_INIT(&attributes);
    attributes.EvtCleanupCallback = Mt7921uEvtDriverContextCleanup;

    WDF_DRIVER_CONFIG_INIT(&config, Mt7921uEvtDriverDeviceAdd);
    config.DriverPoolTag = MT7921U_POOL_TAG;

    status = WdfDriverCreate(
        DriverObject,
        RegistryPath,
        &attributes,
        &config,
        WDF_NO_HANDLE
    );

    if (!NT_SUCCESS(status)) {
        KdPrintEx((DPFLTR_IHVNETWORK_ID, DPFLTR_ERROR_LEVEL,
            "mt7921u: WdfDriverCreate failed: 0x%08X\n", status));
    }

    return status;
}

_Use_decl_annotations_
VOID
Mt7921uEvtDriverContextCleanup(
    WDFOBJECT DriverObject
)
{
    UNREFERENCED_PARAMETER(DriverObject);
    PAGED_CODE();
}

_Use_decl_annotations_
NTSTATUS
Mt7921uEvtDriverDeviceAdd(
    WDFDRIVER Driver,
    PWDFDEVICE_INIT DeviceInit
)
{
    WDF_PNPPOWER_EVENT_CALLBACKS pnpCallbacks;
    WDF_OBJECT_ATTRIBUTES deviceAttributes;
    WIFI_DEVICE_CONFIG wifiConfig;
    WDFDEVICE wdfDevice = NULL;
    PMT7921U_DEVICE_CONTEXT devCtx;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(Driver);
    PAGED_CODE();

    /* Step 1: Initialize NetAdapterCx on WDFDEVICE_INIT */
    status = NetDeviceInitConfig(DeviceInit);
    if (!NT_SUCCESS(status)) {
        KdPrintEx((DPFLTR_IHVNETWORK_ID, DPFLTR_ERROR_LEVEL,
            "mt7921u: NetDeviceInitConfig failed: 0x%08X\n", status));
        return status;
    }

    /* Step 2: Initialize WiFiCx on the same WDFDEVICE_INIT */
    status = WifiDeviceInitConfig(DeviceInit);
    if (!NT_SUCCESS(status)) {
        KdPrintEx((DPFLTR_IHVNETWORK_ID, DPFLTR_ERROR_LEVEL,
            "mt7921u: WifiDeviceInitConfig failed: 0x%08X\n", status));
        return status;
    }

    /* Step 3: Register KMDF PnP/Power callbacks */
    WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&pnpCallbacks);
    pnpCallbacks.EvtDevicePrepareHardware = Mt7921uEvtDevicePrepareHardware;
    pnpCallbacks.EvtDeviceReleaseHardware = Mt7921uEvtDeviceReleaseHardware;
    pnpCallbacks.EvtDeviceD0Entry = Mt7921uEvtDeviceD0Entry;
    pnpCallbacks.EvtDeviceD0Exit = Mt7921uEvtDeviceD0Exit;
    WdfDeviceInitSetPnpPowerEventCallbacks(DeviceInit, &pnpCallbacks);

    /* Step 4: Create WDFDEVICE with our device context */
    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&deviceAttributes, MT7921U_DEVICE_CONTEXT);
    status = WdfDeviceCreate(&DeviceInit, &deviceAttributes, &wdfDevice);
    if (!NT_SUCCESS(status)) {
        KdPrintEx((DPFLTR_IHVNETWORK_ID, DPFLTR_ERROR_LEVEL,
            "mt7921u: WdfDeviceCreate failed: 0x%08X\n", status));
        return status;
    }

    devCtx = Mt7921uGetDeviceContext(wdfDevice);
    RtlZeroMemory(devCtx, sizeof(*devCtx));
    devCtx->WdfDevice = wdfDevice;

    KeInitializeEvent(&devCtx->McuRespEvent, SynchronizationEvent, FALSE);
    KeInitializeSpinLock(&devCtx->McuRespLock);
    KeInitializeSpinLock(&devCtx->ScanLock);
    KeInitializeSpinLock(&devCtx->MlmeLock);
    KeInitializeSpinLock(&devCtx->RxRingLock);
    mt7921u_bss_cache_init(&devCtx->BssCache);
    mt7921u_mlme_init(&devCtx->Mlme, NULL);
    mt7921u_rx_ring_init(&devCtx->RxStagingRing);

    WDF_OBJECT_ATTRIBUTES lockAttrs;
    WDF_OBJECT_ATTRIBUTES_INIT(&lockAttrs);
    lockAttrs.ParentObject = wdfDevice;

    status = WdfWaitLockCreate(&lockAttrs, &devCtx->CtrlLock);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    status = WdfWaitLockCreate(&lockAttrs, &devCtx->McuLock);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    WDF_WORKITEM_CONFIG workCfg;
    WDF_WORKITEM_CONFIG_INIT(&workCfg, Mt7921uEvtScanCompleteWorkItem);
    status = WdfWorkItemCreate(&workCfg, &lockAttrs, &devCtx->ScanCompleteWorkItem);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    WDF_WORKITEM_CONFIG mlmeWorkCfg;
    WDF_WORKITEM_CONFIG_INIT(&mlmeWorkCfg, Mt7921uEvtMlmeWorkItem);
    status = WdfWorkItemCreate(&mlmeWorkCfg, &lockAttrs, &devCtx->MlmeWorkItem);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    WDF_WORKITEM_CONFIG recWorkCfg;
    WDF_WORKITEM_CONFIG_INIT(&recWorkCfg, Mt7921uEvtRecoveryWorkItem);
    status = WdfWorkItemCreate(&recWorkCfg, &lockAttrs, &devCtx->RecoveryWorkItem);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    /* Step 5: Initialize WiFiCx device callbacks (Station adapter only in Phase 1) */
    WIFI_DEVICE_CONFIG_INIT(
        &wifiConfig,
        WDI_VERSION_LATEST,
        Mt7921uEvtWifiDeviceSendCommand,
        Mt7921uEvtWifiDeviceCreateAdapter,
        NULL /* Wi-Fi Direct deferred to post-Phase 5 */
    );

    status = WifiDeviceInitialize(wdfDevice, &wifiConfig);
    if (!NT_SUCCESS(status)) {
        KdPrintEx((DPFLTR_IHVNETWORK_ID, DPFLTR_ERROR_LEVEL,
            "mt7921u: WifiDeviceInitialize failed: 0x%08X\n", status));
        return status;
    }

    return STATUS_SUCCESS;
}
