/*
 * SPDX-License-Identifier: BSD-3-Clause
 * DriverEntry and EvtDriverDeviceAdd for the MT7921U Windows ARM64 WiFiCx driver.
 */

#include "driver.h"

#ifdef ALLOC_PRAGMA
#pragma alloc_text(INIT, DriverEntry)
#pragma alloc_text(PAGE, Mt7921uEvtDriverDeviceAdd)
#pragma alloc_text(PAGE, Mt7921uEvtDriverUnload)
#endif

_Use_decl_annotations_
NTSTATUS
DriverEntry(
    PDRIVER_OBJECT DriverObject,
    PUNICODE_STRING RegistryPath
)
{
    WDF_DRIVER_CONFIG config;
    NTSTATUS status;

    Mt7921uTraceStart();

    WDF_DRIVER_CONFIG_INIT(&config, Mt7921uEvtDriverDeviceAdd);
    config.EvtDriverUnload = Mt7921uEvtDriverUnload;
    config.DriverPoolTag = MT7921U_POOL_TAG;

    status = WdfDriverCreate(
        DriverObject,
        RegistryPath,
        WDF_NO_OBJECT_ATTRIBUTES,
        &config,
        WDF_NO_HANDLE
    );

    if (!NT_SUCCESS(status)) {
        Mt7921uTrace(DPFLTR_ERROR_LEVEL, "WdfDriverCreate failed: 0x%08X\n", status);
        Mt7921uTraceStop(); /* no unload callback follows */
    }

    return status;
}

_Use_decl_annotations_
VOID
Mt7921uEvtDriverUnload(
    WDFDRIVER Driver
)
{
    UNREFERENCED_PARAMETER(Driver);
    PAGED_CODE();
    Mt7921uTraceStop();
}

_Use_decl_annotations_
VOID
Mt7921uEvtDeviceContextCleanup(
    WDFOBJECT Object
)
{
    PMT7921U_DEVICE_CONTEXT devCtx = Mt7921uGetDeviceContext(Object);

    if (devCtx->Sta != NULL) {
        RtlSecureZeroMemory(&devCtx->Sta->Mlme, sizeof(devCtx->Sta->Mlme)); /* holds a key */
        ExFreePoolWithTag(devCtx->Sta, MT7921U_POOL_TAG);
        devCtx->Sta = NULL;
    }
    if (devCtx->RxPool != NULL) {
        ExFreePoolWithTag(devCtx->RxPool, MT7921U_POOL_TAG);
        devCtx->RxPool = NULL;
    }
}

/* The country is an INF setting, because the adapter cannot tell where it is used. */
static VOID
Mt7921uReadCountryCode(
    _In_ PMT7921U_DEVICE_CONTEXT DevCtx
)
{
    DECLARE_CONST_UNICODE_STRING(valueName, L"CountryCode");
    DECLARE_UNICODE_STRING_SIZE(value, 8);
    WDFKEY key = NULL;

    DevCtx->CountryCode[0] = '0';
    DevCtx->CountryCode[1] = '0';

    if (!NT_SUCCESS(WdfDeviceOpenRegistryKey(DevCtx->WdfDevice, PLUGPLAY_REGKEY_DRIVER, KEY_READ,
                                             WDF_NO_OBJECT_ATTRIBUTES, &key))) {
        return;
    }
    if (NT_SUCCESS(WdfRegistryQueryUnicodeString(key, &valueName, NULL, &value)) &&
        value.Length >= 2 * sizeof(WCHAR) && value.Buffer[0] < 0x80 && value.Buffer[1] < 0x80) {
        DevCtx->CountryCode[0] = (uint8_t)RtlUpcaseUnicodeChar(value.Buffer[0]);
        DevCtx->CountryCode[1] = (uint8_t)RtlUpcaseUnicodeChar(value.Buffer[1]);
    }
    WdfRegistryClose(key);
}

static NTSTATUS
Mt7921uCreateDeviceObjects(
    _In_ PMT7921U_DEVICE_CONTEXT DevCtx
)
{
    WDF_OBJECT_ATTRIBUTES attrs;
    WDF_WORKITEM_CONFIG workCfg;
    WDF_TIMER_CONFIG timerCfg;
    NTSTATUS status;

    KeInitializeEvent(&DevCtx->McuRespEvent, SynchronizationEvent, FALSE);
    KeInitializeSpinLock(&DevCtx->McuRespLock);
    KeInitializeSpinLock(&DevCtx->EventLock);
    KeInitializeSpinLock(&DevCtx->ScanLock);
    KeInitializeSpinLock(&DevCtx->RxLock);
    KeInitializeSpinLock(&DevCtx->TxLock);

    DevCtx->Sta = (PMT7921U_STATION)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*DevCtx->Sta), MT7921U_POOL_TAG);
    DevCtx->RxPool = (mt7921u_rx_pool_t *)ExAllocatePool2(
        POOL_FLAG_NON_PAGED, sizeof(*DevCtx->RxPool), MT7921U_POOL_TAG);
    if (DevCtx->Sta == NULL || DevCtx->RxPool == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    mt7921u_bss_cache_init(&DevCtx->Sta->BssCache);
    mt7921u_rx_pool_init(DevCtx->RxPool);

    WDF_OBJECT_ATTRIBUTES_INIT(&attrs);
    attrs.ParentObject = DevCtx->WdfDevice;

    status = WdfWaitLockCreate(&attrs, &DevCtx->StateLock);
    if (NT_SUCCESS(status)) {
        status = WdfWaitLockCreate(&attrs, &DevCtx->McuLock);
    }
    if (NT_SUCCESS(status)) {
        status = WdfWaitLockCreate(&attrs, &DevCtx->UsbCtrlLock);
    }
    if (NT_SUCCESS(status)) {
        WDF_WORKITEM_CONFIG_INIT(&workCfg, Mt7921uEvtWorker);
        workCfg.AutomaticSerialization = FALSE;
        status = WdfWorkItemCreate(&workCfg, &attrs, &DevCtx->WorkerItem);
    }
    if (NT_SUCCESS(status)) {
        WDF_WORKITEM_CONFIG_INIT(&workCfg, Mt7921uEvtRecoveryWorkItem);
        workCfg.AutomaticSerialization = FALSE;
        status = WdfWorkItemCreate(&workCfg, &attrs, &DevCtx->RecoveryWorkItem);
    }
    if (NT_SUCCESS(status)) {
        WDF_TIMER_CONFIG_INIT(&timerCfg, Mt7921uEvtTickTimer);
        timerCfg.AutomaticSerialization = FALSE;
        status = WdfTimerCreate(&timerCfg, &attrs, &DevCtx->TickTimer);
    }
    return status;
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
        Mt7921uTrace(DPFLTR_ERROR_LEVEL, "NetDeviceInitConfig failed: 0x%08X\n", status);
        return status;
    }

    /* Step 2: Initialize WiFiCx on the same WDFDEVICE_INIT */
    status = WifiDeviceInitConfig(DeviceInit);
    if (!NT_SUCCESS(status)) {
        Mt7921uTrace(DPFLTR_ERROR_LEVEL, "WifiDeviceInitConfig failed: 0x%08X\n", status);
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
    deviceAttributes.EvtCleanupCallback = Mt7921uEvtDeviceContextCleanup;
    status = WdfDeviceCreate(&DeviceInit, &deviceAttributes, &wdfDevice);
    if (!NT_SUCCESS(status)) {
        Mt7921uTrace(DPFLTR_ERROR_LEVEL, "WdfDeviceCreate failed: 0x%08X\n", status);
        return status;
    }

    devCtx = Mt7921uGetDeviceContext(wdfDevice); /* WDF zeroes the context */
    devCtx->WdfDevice = wdfDevice;
    devCtx->SoftwareRadioOn = TRUE;
    Mt7921uReadCountryCode(devCtx);

    status = Mt7921uCreateDeviceObjects(devCtx);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    /*
     * Step 5: Initialize WiFiCx device callbacks (station adapter only). The version names the WDI
     * messages this driver was written for, not the newest one the headers know.
     */
    WIFI_DEVICE_CONFIG_INIT(
        &wifiConfig,
        MT7921U_WDI_VERSION,
        Mt7921uEvtWifiDeviceSendCommand,
        Mt7921uEvtWifiDeviceCreateAdapter,
        Mt7921uEvtWifiDeviceCreateWifiDirectDevice
    );

    status = WifiDeviceInitialize(wdfDevice, &wifiConfig);
    if (!NT_SUCCESS(status)) {
        Mt7921uTrace(DPFLTR_ERROR_LEVEL, "WifiDeviceInitialize failed: 0x%08X\n", status);
        return status;
    }

    return STATUS_SUCCESS;
}
