/*
 * SPDX-License-Identifier: BSD-3-Clause
 * Just enough of the WDK, KMDF, NetAdapterCx and WiFiCx surface to run src/wificx on the build
 * machine (tests/test_driver_sim.c). Names and shapes follow the WDK; behaviour is a simple
 * single-threaded model with a virtual clock that checks IRQL and lock rules. It proves nothing
 * about the real ABI: that is what the WDK build is for.
 */

#ifndef WDK_SHIM_H
#define WDK_SHIM_H

#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>

/* ---- SAL and calling conventions ---- */
#define _In_
#define _In_opt_
#define _In_z_
#define _Printf_format_string_
#define _IRQL_requires_(x)
#define _IRQL_requires_max_(x)
#define _Out_
#define _Out_opt_
#define _Inout_
#define _In_reads_bytes_(x)
#define _In_reads_bytes_opt_(x)
#define _Out_writes_bytes_(x)
#define _Out_writes_bytes_to_opt_(x, y)
#define _Outptr_result_bytebuffer_(x)
#define _Acquires_lock_(x)
#define _Releases_lock_(x)
#define _Use_decl_annotations_
#define FORCEINLINE static inline
#define UNREFERENCED_PARAMETER(x) ((void)(x))
#define C_ASSERT(x) _Static_assert(x, #x)
#define CONTAINING_RECORD(p, t, f) ((t *)(void *)((char *)(p) - offsetof(t, f)))
#ifndef min
#define min(a, b) (((a) < (b)) ? (a) : (b))
#define max(a, b) (((a) > (b)) ? (a) : (b))
#endif

/* ---- Types ---- */
#define VOID void
typedef int32_t NTSTATUS, LONG;
typedef int64_t LONG64;
typedef long long LONGLONG;
typedef uint32_t ULONG, UINT, UINT32, ACCESS_MASK;
typedef unsigned long long ULONG64;
typedef uint16_t UINT16, USHORT;
typedef uint8_t UINT8, UCHAR, BYTE, BOOLEAN, KIRQL;
typedef size_t SIZE_T;
typedef void *PVOID, *HANDLE;
typedef const char *PCSTR;
typedef wchar_t WCHAR;
typedef const wchar_t *PCWSTR;
typedef union { int64_t QuadPart; } LARGE_INTEGER;
typedef struct { USHORT Length, MaximumLength; WCHAR *Buffer; } UNICODE_STRING, *PUNICODE_STRING;
typedef const UNICODE_STRING *PCUNICODE_STRING;
#define TRUE ((BOOLEAN)1)
#define FALSE ((BOOLEAN)0)

#define NT_SUCCESS(s) ((NTSTATUS)(s) >= 0)
#define NTS(x) ((NTSTATUS)(x))
#define STATUS_SUCCESS                    NTS(0)
#define STATUS_UNSUCCESSFUL               NTS(0xC0000001u)
#define STATUS_INVALID_PARAMETER          NTS(0xC000000Du)
#define STATUS_NO_SUCH_DEVICE             NTS(0xC000000Eu)
#define STATUS_END_OF_FILE                NTS(0xC0000011u)
#define STATUS_BUFFER_TOO_SMALL           NTS(0xC0000023u)
#define STATUS_OBJECT_NAME_NOT_FOUND      NTS(0xC0000034u)
#define STATUS_OBJECT_PATH_NOT_FOUND      NTS(0xC000003Au)
#define STATUS_INVALID_IMAGE_FORMAT       NTS(0xC000007Bu)
#define STATUS_INSUFFICIENT_RESOURCES     NTS(0xC000009Au)
#define STATUS_DEVICE_NOT_CONNECTED       NTS(0xC000009Du)
#define STATUS_DEVICE_POWER_FAILURE       NTS(0xC000009Eu)
#define STATUS_DEVICE_NOT_READY           NTS(0xC00000A3u)
#define STATUS_IO_TIMEOUT                 NTS(0xC00000B5u)
#define STATUS_NOT_SUPPORTED              NTS(0xC00000BBu)
#define STATUS_CANCELLED                  NTS(0xC0000120u)
#define STATUS_DEVICE_CONFIGURATION_ERROR NTS(0xC0000182u)
#define STATUS_INVALID_DEVICE_REQUEST     NTS(0xC0000010u)
#define STATUS_INVALID_DEVICE_STATE       NTS(0xC0000184u)
#define STATUS_IO_DEVICE_ERROR            NTS(0xC0000185u)
#define STATUS_DEVICE_PROTOCOL_ERROR      NTS(0xC0000186u)
#define STATUS_DEVICE_BUSY                NTS(0x80000011u)
#define STATUS_BUFFER_OVERFLOW            NTS(0x80000005u)
#define STATUS_TIMEOUT                    NTS(0x102)

/* ---- Debug output ---- */
#define DPFLTR_IHVNETWORK_ID 0
#define DPFLTR_ERROR_LEVEL 0
#define DPFLTR_WARNING_LEVEL 1
#define DPFLTR_TRACE_LEVEL 2
#define DPFLTR_INFO_LEVEL 3
typedef struct { uint32_t Data1; uint16_t Data2, Data3; uint8_t Data4[8]; } GUID;
typedef uint64_t REGHANDLE;
NTSTATUS EtwRegister(const GUID *provider, PVOID callback, PVOID context, REGHANDLE *h);
NTSTATUS EtwUnregister(REGHANDLE h);
BOOLEAN EtwProviderEnabled(REGHANDLE h, UCHAR level, uint64_t keyword);
NTSTATUS EtwWriteString(REGHANDLE h, UCHAR level, uint64_t keyword, const GUID *activity, const WCHAR *text);
NTSTATUS RtlStringCbVPrintfA(char *d, size_t n, const char *fmt, va_list ap);
#define DBG 0

/* ---- Kernel ---- */
typedef struct { int held; } KSPIN_LOCK;
typedef struct { int signalled; } KEVENT;
typedef struct SLE { struct SLE *Next; } SINGLE_LIST_ENTRY, *PSINGLE_LIST_ENTRY;
enum { SynchronizationEvent, Executive, KernelMode = 0 };
#define IO_NO_INCREMENT 0
void KeInitializeSpinLock(KSPIN_LOCK *l);
void KeAcquireSpinLock(KSPIN_LOCK *l, KIRQL *old);
void KeReleaseSpinLock(KSPIN_LOCK *l, KIRQL old);
void KeInitializeEvent(KEVENT *e, int type, BOOLEAN state);
void KeClearEvent(KEVENT *e);
LONG KeSetEvent(KEVENT *e, LONG increment, BOOLEAN wait);
NTSTATUS KeWaitForSingleObject(PVOID object, int reason, int mode, BOOLEAN alertable, LARGE_INTEGER *timeout);
NTSTATUS KeDelayExecutionThread(int mode, BOOLEAN alertable, LARGE_INTEGER *interval);
uint64_t KeQueryInterruptTime(void);
void KeQuerySystemTime(LARGE_INTEGER *t);
#define KeMemoryBarrier() ((void)0)
void sim_paged_code(void);
#define PAGED_CODE() sim_paged_code()
static inline LONG InterlockedExchange(LONG *p, LONG v) { LONG o = *p; *p = v; return o; }
static inline LONG InterlockedCompareExchange(LONG *p, LONG v, LONG c) { LONG o = *p; if (o == c) { *p = v; } return o; }
static inline LONG64 InterlockedAdd64(volatile LONG64 *p, LONG64 v) { return *p += v; }
static inline PVOID InterlockedCompareExchangePointer(PVOID volatile *p, PVOID v, PVOID c)
{
    PVOID o = *p;
    if (o == c) {
        *p = v;
    }
    return o;
}
static inline void PushEntryList(SINGLE_LIST_ENTRY *h, SINGLE_LIST_ENTRY *e) { e->Next = h->Next; h->Next = e; }
static inline SINGLE_LIST_ENTRY *PopEntryList(SINGLE_LIST_ENTRY *h)
{
    SINGLE_LIST_ENTRY *e = h->Next;
    if (e != NULL) {
        h->Next = e->Next;
    }
    return e;
}

enum { NonPagedPoolNx };
#define POOL_FLAG_NON_PAGED 0x40u
#define POOL_FLAG_PAGED 0x100u
PVOID ExAllocatePool2(uint64_t flags, SIZE_T size, ULONG tag);
void ExFreePoolWithTag(PVOID p, ULONG tag);

#define RtlCopyMemory(d, s, n) memcpy((d), (s), (n))
#define RtlMoveMemory(d, s, n) memmove((d), (s), (n))
#define RtlZeroMemory(d, n) memset((d), 0, (n))
#define RtlSecureZeroMemory(d, n) memset((d), 0, (n))
WCHAR RtlUpcaseUnicodeChar(WCHAR c);
void RtlInitUnicodeString(UNICODE_STRING *s, PCWSTR v);
NTSTATUS RtlStringCchPrintfW(WCHAR *d, size_t n, const WCHAR *fmt, PCSTR name);
NTSTATUS RtlStringCchPrintfA(char *d, size_t n, const char *fmt, ...);
NTSTATUS RtlStringCbCopyA(char *d, size_t n, const char *s);
#define DECLARE_CONST_UNICODE_STRING(n, v) const UNICODE_STRING n = { sizeof(v) - sizeof(WCHAR), sizeof(v), (WCHAR *)v }
#define DECLARE_UNICODE_STRING_SIZE(n, c) WCHAR n##_buffer[c]; UNICODE_STRING n = { 0, (c) * sizeof(WCHAR), n##_buffer }

typedef struct { const UNICODE_STRING *ObjectName; HANDLE RootDirectory; } OBJECT_ATTRIBUTES;
typedef struct { NTSTATUS Status; size_t Information; } IO_STATUS_BLOCK;
typedef struct { LARGE_INTEGER EndOfFile; } FILE_STANDARD_INFORMATION;
enum { FileStandardInformation };
enum { GENERIC_READ = 1, SYNCHRONIZE = 2, OBJ_CASE_INSENSITIVE = 1, OBJ_KERNEL_HANDLE = 2, FILE_ATTRIBUTE_NORMAL = 0,
       FILE_SHARE_READ = 1, FILE_OPEN = 1, FILE_SYNCHRONOUS_IO_NONALERT = 1, FILE_NON_DIRECTORY_FILE = 2 };
#define InitializeObjectAttributes(o, n, a, r, s) ((o)->ObjectName = (n), (o)->RootDirectory = (r))
NTSTATUS ZwCreateFile(HANDLE *h, ULONG access, OBJECT_ATTRIBUTES *o, IO_STATUS_BLOCK *io, LARGE_INTEGER *alloc, ULONG attr,
                      ULONG share, ULONG disposition, ULONG options, PVOID ea, ULONG ea_len);
NTSTATUS ZwQueryInformationFile(HANDLE h, IO_STATUS_BLOCK *io, PVOID info, ULONG len, int cls);
NTSTATUS ZwReadFile(HANDLE h, HANDLE ev, PVOID apc, PVOID apc_ctx, IO_STATUS_BLOCK *io, PVOID buf, ULONG len,
                    LARGE_INTEGER *off, ULONG *key);
NTSTATUS ZwClose(HANDLE h);

/* ---- KMDF: every handle is the same kind of object ---- */
typedef struct sim_obj *WDFOBJECT, *WDFDEVICE, *WDFDRIVER, *WDFUSBDEVICE, *WDFUSBINTERFACE, *WDFUSBPIPE, *WDFIOTARGET,
    *WDFWAITLOCK, *WDFMEMORY, *WDFREQUEST, *WDFTIMER, *WDFWORKITEM, *WDFKEY, *NETADAPTER, *NETPACKETQUEUE, *WIFIREQUEST,
    *WDFCMRESLIST;
typedef PVOID WDFCONTEXT;
typedef struct WDFDEVICE_INIT WDFDEVICE_INIT, *PWDFDEVICE_INIT;
#define WDF_NO_HANDLE NULL
#define WDF_NO_OBJECT_ATTRIBUTES NULL
#define WDF_NO_SEND_OPTIONS NULL
typedef void EVT_WDF_OBJECT_CONTEXT_CLEANUP(WDFOBJECT);
typedef struct {
    WDFOBJECT ParentObject;
    EVT_WDF_OBJECT_CONTEXT_CLEANUP *EvtCleanupCallback;
    size_t ContextSize;
} WDF_OBJECT_ATTRIBUTES, *PWDF_OBJECT_ATTRIBUTES;
#define WDF_OBJECT_ATTRIBUTES_INIT(a) memset((a), 0, sizeof(*(a)))
#define WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(a, t) (memset((a), 0, sizeof(*(a))), (a)->ContextSize = sizeof(t))
PVOID sim_context(WDFOBJECT o);
#define WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(t, f) static inline t *f(WDFOBJECT o) { return (t *)sim_context(o); }
#define WDF_REL_TIMEOUT_IN_MS(ms) (-(int64_t)(ms) * 10000)
void WdfObjectDelete(WDFOBJECT o);

typedef enum { WdfPowerDeviceInvalid, WdfPowerDeviceD0, WdfPowerDeviceD1, WdfPowerDeviceD2, WdfPowerDeviceD3,
               WdfPowerDeviceD3Final } WDF_POWER_DEVICE_STATE;
typedef struct { int unused; } DRIVER_OBJECT, *PDRIVER_OBJECT;
enum { DriverDirectoryImage };
NTSTATUS IoGetDriverDirectory(PDRIVER_OBJECT d, int type, ULONG flags, HANDLE *h);
WDFDRIVER WdfGetDriver(void);
PDRIVER_OBJECT WdfDriverWdmGetDriverObject(WDFDRIVER d);
typedef NTSTATUS DRIVER_INITIALIZE(PDRIVER_OBJECT, PUNICODE_STRING);
typedef NTSTATUS EVT_WDF_DRIVER_DEVICE_ADD(WDFDRIVER, PWDFDEVICE_INIT);
typedef NTSTATUS EVT_WDF_DEVICE_PREPARE_HARDWARE(WDFDEVICE, WDFCMRESLIST, WDFCMRESLIST);
typedef NTSTATUS EVT_WDF_DEVICE_RELEASE_HARDWARE(WDFDEVICE, WDFCMRESLIST);
typedef NTSTATUS EVT_WDF_DEVICE_D0_ENTRY(WDFDEVICE, WDF_POWER_DEVICE_STATE);
typedef NTSTATUS EVT_WDF_DEVICE_D0_EXIT(WDFDEVICE, WDF_POWER_DEVICE_STATE);
typedef struct {
    EVT_WDF_DEVICE_PREPARE_HARDWARE *EvtDevicePrepareHardware;
    EVT_WDF_DEVICE_RELEASE_HARDWARE *EvtDeviceReleaseHardware;
    EVT_WDF_DEVICE_D0_ENTRY *EvtDeviceD0Entry;
    EVT_WDF_DEVICE_D0_EXIT *EvtDeviceD0Exit;
} WDF_PNPPOWER_EVENT_CALLBACKS;
#define WDF_PNPPOWER_EVENT_CALLBACKS_INIT(c) memset((c), 0, sizeof(*(c)))
typedef void EVT_WDF_DRIVER_UNLOAD(WDFDRIVER);
typedef struct {
    EVT_WDF_DRIVER_DEVICE_ADD *EvtDriverDeviceAdd;
    EVT_WDF_DRIVER_UNLOAD *EvtDriverUnload;
    ULONG DriverPoolTag;
} WDF_DRIVER_CONFIG;
#define WDF_DRIVER_CONFIG_INIT(c, f) (memset((c), 0, sizeof(*(c))), (c)->EvtDriverDeviceAdd = (f))
NTSTATUS WdfDriverCreate(PDRIVER_OBJECT d, PCUNICODE_STRING p, PWDF_OBJECT_ATTRIBUTES a, WDF_DRIVER_CONFIG *c, WDFDRIVER *o);
void WdfDeviceInitSetPnpPowerEventCallbacks(PWDFDEVICE_INIT i, WDF_PNPPOWER_EVENT_CALLBACKS *c);
NTSTATUS WdfDeviceCreate(PWDFDEVICE_INIT *i, PWDF_OBJECT_ATTRIBUTES a, WDFDEVICE *d);
enum { WdfDeviceFailedAttemptRestart = 1, WdfDeviceFailedNoRestart = 2, PLUGPLAY_REGKEY_DRIVER = 2, KEY_READ = 1 };
void WdfDeviceSetFailed(WDFDEVICE d, int action);
NTSTATUS WdfDeviceOpenRegistryKey(WDFDEVICE d, ULONG type, ACCESS_MASK m, PWDF_OBJECT_ATTRIBUTES a, WDFKEY *k);
NTSTATUS WdfRegistryQueryUnicodeString(WDFKEY k, PCUNICODE_STRING n, USHORT *len, PUNICODE_STRING v);
void WdfRegistryClose(WDFKEY k);

NTSTATUS WdfWaitLockCreate(PWDF_OBJECT_ATTRIBUTES a, WDFWAITLOCK *l);
NTSTATUS WdfWaitLockAcquire(WDFWAITLOCK l, int64_t *timeout);
void WdfWaitLockRelease(WDFWAITLOCK l);
typedef void EVT_WDF_WORKITEM(WDFWORKITEM);
typedef struct { EVT_WDF_WORKITEM *EvtWorkItemFunc; BOOLEAN AutomaticSerialization; } WDF_WORKITEM_CONFIG;
#define WDF_WORKITEM_CONFIG_INIT(c, f) ((c)->EvtWorkItemFunc = (f), (c)->AutomaticSerialization = TRUE)
NTSTATUS WdfWorkItemCreate(WDF_WORKITEM_CONFIG *c, PWDF_OBJECT_ATTRIBUTES a, WDFWORKITEM *w);
void WdfWorkItemEnqueue(WDFWORKITEM w);
void WdfWorkItemFlush(WDFWORKITEM w);
WDFOBJECT WdfWorkItemGetParentObject(WDFWORKITEM w);
typedef void EVT_WDF_TIMER(WDFTIMER);
typedef struct { EVT_WDF_TIMER *EvtTimerFunc; BOOLEAN AutomaticSerialization; } WDF_TIMER_CONFIG;
#define WDF_TIMER_CONFIG_INIT(c, f) ((c)->EvtTimerFunc = (f), (c)->AutomaticSerialization = TRUE)
NTSTATUS WdfTimerCreate(WDF_TIMER_CONFIG *c, PWDF_OBJECT_ATTRIBUTES a, WDFTIMER *t);
BOOLEAN WdfTimerStart(WDFTIMER t, int64_t due);
BOOLEAN WdfTimerStop(WDFTIMER t, BOOLEAN wait);
WDFOBJECT WdfTimerGetParentObject(WDFTIMER t);
NTSTATUS WdfMemoryCreate(PWDF_OBJECT_ATTRIBUTES a, int pool, ULONG tag, size_t len, WDFMEMORY *m, PVOID *buf);
PVOID WdfMemoryGetBuffer(WDFMEMORY m, size_t *len);

/* ---- USB ---- */
typedef LONG USBD_STATUS;
typedef struct { USHORT idVendor, idProduct; } USB_DEVICE_DESCRIPTOR;
#define USBD_CLIENT_CONTRACT_VERSION_602 0x602u
typedef struct { ULONG v; } WDF_USB_DEVICE_CREATE_CONFIG;
#define WDF_USB_DEVICE_CREATE_CONFIG_INIT(c, x) ((c)->v = (x))
typedef struct { BYTE bInterfaceNumber, bInterfaceClass, bInterfaceSubClass, bInterfaceProtocol; } USB_INTERFACE_DESCRIPTOR;
typedef struct { BOOLEAN Multiple; } WDF_USB_DEVICE_SELECT_CONFIG_PARAMS;
#define WDF_USB_DEVICE_SELECT_CONFIG_PARAMS_INIT_SINGLE_INTERFACE(p) ((p)->Multiple = FALSE)
#define WDF_USB_DEVICE_SELECT_CONFIG_PARAMS_INIT_MULTIPLE_INTERFACES(p, n, pairs) ((void)(n), (void)(pairs), (p)->Multiple = TRUE)
enum { WdfUsbPipeTypeBulk = 3, WdfUsbPipeTypeInterrupt = 4 };
typedef struct { int PipeType; } WDF_USB_PIPE_INFORMATION;
#define WDF_USB_PIPE_INFORMATION_INIT(p) memset((p), 0, sizeof(*(p)))
typedef void EVT_WDF_USB_READER_COMPLETION_ROUTINE(WDFUSBPIPE, WDFMEMORY, size_t, WDFCONTEXT);
typedef BOOLEAN EVT_WDF_USB_READERS_FAILED(WDFUSBPIPE, NTSTATUS, USBD_STATUS);
typedef struct {
    EVT_WDF_USB_READER_COMPLETION_ROUTINE *EvtUsbTargetPipeReadComplete;
    WDFCONTEXT EvtUsbTargetPipeReadCompleteContext;
    size_t TransferLength;
    UCHAR NumPendingReads;
    EVT_WDF_USB_READERS_FAILED *EvtUsbTargetPipeReadersFailed;
} WDF_USB_CONTINUOUS_READER_CONFIG;
#define WDF_USB_CONTINUOUS_READER_CONFIG_INIT(c, f, x, n) (memset((c), 0, sizeof(*(c))), \
    (c)->EvtUsbTargetPipeReadComplete = (f), (c)->EvtUsbTargetPipeReadCompleteContext = (x), (c)->TransferLength = (n))
typedef struct { PVOID Buffer; ULONG Length; } WDF_MEMORY_DESCRIPTOR, *PWDF_MEMORY_DESCRIPTOR;
#define WDF_MEMORY_DESCRIPTOR_INIT_BUFFER(d, b, n) ((d)->Buffer = (b), (d)->Length = (n))
typedef struct { int64_t Timeout; } WDF_REQUEST_SEND_OPTIONS;
#define WDF_REQUEST_SEND_OPTION_TIMEOUT 1
#define WDF_REQUEST_SEND_OPTIONS_INIT(o, f) memset((o), 0, sizeof(*(o)))
#define WDF_REQUEST_SEND_OPTIONS_SET_TIMEOUT(o, t) ((o)->Timeout = (t))
typedef struct {
    struct {
        struct { BYTE Byte; } bm;
        BYTE bRequest;
        struct { USHORT Value; } wValue, wIndex;
        USHORT wLength;
    } Packet;
} WDF_USB_CONTROL_SETUP_PACKET;
NTSTATUS WdfUsbTargetDeviceCreateWithParameters(WDFDEVICE d, WDF_USB_DEVICE_CREATE_CONFIG *c, PWDF_OBJECT_ATTRIBUTES a,
                                                WDFUSBDEVICE *u);
void WdfUsbTargetDeviceGetDeviceDescriptor(WDFUSBDEVICE u, USB_DEVICE_DESCRIPTOR *d);
NTSTATUS WdfUsbTargetDeviceSelectConfig(WDFUSBDEVICE u, PWDF_OBJECT_ATTRIBUTES a, WDF_USB_DEVICE_SELECT_CONFIG_PARAMS *p);
BYTE WdfUsbTargetDeviceGetNumInterfaces(WDFUSBDEVICE u);
WDFUSBINTERFACE WdfUsbTargetDeviceGetInterface(WDFUSBDEVICE u, BYTE index);
void WdfUsbInterfaceGetDescriptor(WDFUSBINTERFACE i, BYTE setting, USB_INTERFACE_DESCRIPTOR *d);
BYTE WdfUsbInterfaceGetNumConfiguredPipes(WDFUSBINTERFACE i);
WDFUSBPIPE WdfUsbInterfaceGetConfiguredPipe(WDFUSBINTERFACE i, BYTE n, WDF_USB_PIPE_INFORMATION *p);
void WdfUsbTargetPipeSetNoMaximumPacketSizeCheck(WDFUSBPIPE p);
BOOLEAN WdfUsbTargetPipeIsInEndpoint(WDFUSBPIPE p);
BOOLEAN WdfUsbTargetPipeIsOutEndpoint(WDFUSBPIPE p);
NTSTATUS WdfUsbTargetPipeConfigContinuousReader(WDFUSBPIPE p, WDF_USB_CONTINUOUS_READER_CONFIG *c);
WDFIOTARGET WdfUsbTargetPipeGetIoTarget(WDFUSBPIPE p);
enum { WdfIoTargetCancelSentIo = 1 };
NTSTATUS WdfIoTargetStart(WDFIOTARGET t);
void WdfIoTargetStop(WDFIOTARGET t, int action);
NTSTATUS WdfUsbTargetDeviceSendControlTransferSynchronously(WDFUSBDEVICE u, WDFREQUEST r, WDF_REQUEST_SEND_OPTIONS *o,
                                                            WDF_USB_CONTROL_SETUP_PACKET *s, WDF_MEMORY_DESCRIPTOR *m, ULONG *n);
NTSTATUS WdfUsbTargetPipeWriteSynchronously(WDFUSBPIPE p, WDFREQUEST r, WDF_REQUEST_SEND_OPTIONS *o, WDF_MEMORY_DESCRIPTOR *m,
                                            ULONG *n);
typedef struct { size_t BufferOffset, BufferLength; } WDFMEMORY_OFFSET;
typedef struct { struct { NTSTATUS Status; } IoStatus; } WDF_REQUEST_COMPLETION_PARAMS, *PWDF_REQUEST_COMPLETION_PARAMS;
typedef void EVT_WDF_REQUEST_COMPLETION_ROUTINE(WDFREQUEST, WDFIOTARGET, PWDF_REQUEST_COMPLETION_PARAMS, WDFCONTEXT);
typedef struct { NTSTATUS Status; } WDF_REQUEST_REUSE_PARAMS;
#define WDF_REQUEST_REUSE_NO_FLAGS 0
#define WDF_REQUEST_REUSE_PARAMS_INIT(p, f, s) ((p)->Status = (s))
NTSTATUS WdfRequestCreate(PWDF_OBJECT_ATTRIBUTES a, WDFIOTARGET t, WDFREQUEST *r);
NTSTATUS WdfRequestReuse(WDFREQUEST r, WDF_REQUEST_REUSE_PARAMS *p);
NTSTATUS WdfUsbTargetPipeFormatRequestForWrite(WDFUSBPIPE p, WDFREQUEST r, WDFMEMORY m, WDFMEMORY_OFFSET *o);
void WdfRequestSetCompletionRoutine(WDFREQUEST r, EVT_WDF_REQUEST_COMPLETION_ROUTINE *f, WDFCONTEXT c);
BOOLEAN WdfRequestSend(WDFREQUEST r, WDFIOTARGET t, WDF_REQUEST_SEND_OPTIONS *o);
NTSTATUS WdfRequestGetStatus(WDFREQUEST r);

/* ---- NetAdapterCx ---- */
typedef struct NETADAPTER_INIT NETADAPTER_INIT;
typedef struct NETTXQUEUE_INIT NETTXQUEUE_INIT;
typedef struct NETRXQUEUE_INIT NETRXQUEUE_INIT;
typedef struct { UCHAR Layer2Type, Layer2HeaderLength; } NET_PACKET_LAYOUT;
typedef struct { UINT32 FragmentIndex; UINT16 FragmentCount; NET_PACKET_LAYOUT Layout; UCHAR Ignore; } NET_PACKET;
typedef struct { uint64_t ValidLength, Offset, Capacity; } NET_FRAGMENT;
typedef struct { PVOID VirtualAddress; } NET_FRAGMENT_VIRTUAL_ADDRESS;
typedef struct { UINT8 ExemptionAction; } NET_PACKET_WIFI_EXEMPTION_ACTION;
typedef struct { UINT32 BeginIndex, EndIndex, ElementIndexMask; PVOID Elements; } NET_RING;
enum { NetRingTypePacket, NetRingTypeFragment, NetPacketLayer2TypeEthernet = 3 };
typedef struct { NET_RING *Rings[2]; } NET_RING_COLLECTION;
typedef struct { PVOID Data; BOOLEAN Enabled; } NET_EXTENSION;
typedef struct { const WCHAR *Name; ULONG Version; int Type; } NET_EXTENSION_QUERY;
enum { NetExtensionTypePacket, NetExtensionTypeFragment };
#define NET_FRAGMENT_EXTENSION_VIRTUAL_ADDRESS_NAME L"va"
#define NET_FRAGMENT_EXTENSION_VIRTUAL_ADDRESS_VERSION_1 1u
#define NET_PACKET_EXTENSION_WIFI_EXEMPTION_ACTION_NAME L"exempt"
#define NET_PACKET_EXTENSION_WIFI_EXEMPTION_ACTION_VERSION_1 1u
#define NET_EXTENSION_QUERY_INIT(q, n, v, t) ((q)->Name = (n), (q)->Version = (v), (q)->Type = (t))
static inline UINT32 NetRingIncrementIndex(const NET_RING *r, UINT32 i) { return (i + 1u) & r->ElementIndexMask; }
static inline NET_PACKET *NetRingGetPacketAtIndex(const NET_RING *r, UINT32 i) { return (NET_PACKET *)r->Elements + i; }
static inline NET_FRAGMENT *NetRingGetFragmentAtIndex(const NET_RING *r, UINT32 i) { return (NET_FRAGMENT *)r->Elements + i; }
static inline NET_FRAGMENT_VIRTUAL_ADDRESS *NetExtensionGetFragmentVirtualAddress(const NET_EXTENSION *e, UINT32 i)
{
    return (NET_FRAGMENT_VIRTUAL_ADDRESS *)e->Data + i;
}
static inline NET_PACKET_WIFI_EXEMPTION_ACTION *WifiExtensionGetExemptionAction(const NET_EXTENSION *e, UINT32 i)
{
    return (NET_PACKET_WIFI_EXEMPTION_ACTION *)e->Data + i;
}
typedef void EVT_PACKET_QUEUE_START(NETPACKETQUEUE);
typedef void EVT_PACKET_QUEUE_ADVANCE(NETPACKETQUEUE);
typedef void EVT_PACKET_QUEUE_SET_NOTIFICATION_ENABLED(NETPACKETQUEUE, BOOLEAN);
typedef void EVT_PACKET_QUEUE_CANCEL(NETPACKETQUEUE);
typedef struct {
    EVT_PACKET_QUEUE_ADVANCE *EvtAdvance;
    EVT_PACKET_QUEUE_SET_NOTIFICATION_ENABLED *EvtSetNotificationEnabled;
    EVT_PACKET_QUEUE_CANCEL *EvtCancel;
    EVT_PACKET_QUEUE_START *EvtStart;
} NET_PACKET_QUEUE_CONFIG;
#define NET_PACKET_QUEUE_CONFIG_INIT(c, a, n, x) ((c)->EvtAdvance = (a), (c)->EvtSetNotificationEnabled = (n), (c)->EvtCancel = (x), (c)->EvtStart = NULL)
NTSTATUS NetTxQueueCreate(NETTXQUEUE_INIT *i, PWDF_OBJECT_ATTRIBUTES a, NET_PACKET_QUEUE_CONFIG *c, NETPACKETQUEUE *q);
NTSTATUS NetRxQueueCreate(NETRXQUEUE_INIT *i, PWDF_OBJECT_ATTRIBUTES a, NET_PACKET_QUEUE_CONFIG *c, NETPACKETQUEUE *q);
void NetTxQueueGetExtension(NETPACKETQUEUE q, const NET_EXTENSION_QUERY *y, NET_EXTENSION *e);
void NetRxQueueGetExtension(NETPACKETQUEUE q, const NET_EXTENSION_QUERY *y, NET_EXTENSION *e);
NET_RING_COLLECTION const *NetTxQueueGetRingCollection(NETPACKETQUEUE q);
NET_RING_COLLECTION const *NetRxQueueGetRingCollection(NETPACKETQUEUE q);
void NetTxQueueNotifyMoreCompletedPacketsAvailable(NETPACKETQUEUE q);
void NetRxQueueNotifyMoreReceivedPacketsAvailable(NETPACKETQUEUE q);
typedef NTSTATUS EVT_NET_ADAPTER_CREATE_TXQUEUE(NETADAPTER, NETTXQUEUE_INIT *);
typedef NTSTATUS EVT_NET_ADAPTER_CREATE_RXQUEUE(NETADAPTER, NETRXQUEUE_INIT *);
typedef struct { EVT_NET_ADAPTER_CREATE_TXQUEUE *Tx; EVT_NET_ADAPTER_CREATE_RXQUEUE *Rx; } NET_ADAPTER_DATAPATH_CALLBACKS;
#define NET_ADAPTER_DATAPATH_CALLBACKS_INIT(c, t, r) ((c)->Tx = (t), (c)->Rx = (r))
typedef struct { ULONG64 tx, rx; } NET_ADAPTER_LINK_LAYER_CAPABILITIES;
#define NET_ADAPTER_LINK_LAYER_CAPABILITIES_INIT(c, t, r) ((c)->tx = (t), (c)->rx = (r))
typedef struct { USHORT Length; UCHAR Address[32]; } NET_ADAPTER_LINK_LAYER_ADDRESS;
#define NET_ADAPTER_LINK_LAYER_ADDRESS_INIT(a, n, p) ((a)->Length = (n), (void)memcpy((a)->Address, (p), (n)))
typedef struct { size_t queues; } NET_ADAPTER_TX_CAPABILITIES;
typedef struct { size_t frame, queues; } NET_ADAPTER_RX_CAPABILITIES;
#define NET_ADAPTER_TX_CAPABILITIES_INIT(c, n) ((c)->queues = (n))
#define NET_ADAPTER_RX_CAPABILITIES_INIT_SYSTEM_MANAGED(c, f, n) ((c)->frame = (f), (c)->queues = (n))
enum { MediaConnectStateConnected = 1, MediaDuplexStateFull = 2, NetAdapterPauseFunctionTypeUnsupported = 1,
       NetAdapterAutoNegotiationFlagNone = 0 };
typedef struct { ULONG64 speed; BOOLEAN connected; } NET_ADAPTER_LINK_STATE;
#define NET_ADAPTER_LINK_STATE_INIT(s, v, m, d, p, n) ((s)->speed = (v), (s)->connected = TRUE)
#define NET_ADAPTER_LINK_STATE_INIT_DISCONNECTED(s) ((s)->speed = 0, (s)->connected = FALSE)
NTSTATUS NetDeviceInitConfig(PWDFDEVICE_INIT i);
void NetAdapterInitSetDatapathCallbacks(NETADAPTER_INIT *i, NET_ADAPTER_DATAPATH_CALLBACKS *c);
NTSTATUS NetAdapterCreate(NETADAPTER_INIT *i, PWDF_OBJECT_ATTRIBUTES a, NETADAPTER *n);
void NetAdapterSetPermanentLinkLayerAddress(NETADAPTER n, NET_ADAPTER_LINK_LAYER_ADDRESS *a);
void NetAdapterSetCurrentLinkLayerAddress(NETADAPTER n, NET_ADAPTER_LINK_LAYER_ADDRESS *a);
void NetAdapterSetLinkLayerCapabilities(NETADAPTER n, NET_ADAPTER_LINK_LAYER_CAPABILITIES *c);
void NetAdapterSetLinkLayerMtuSize(NETADAPTER n, ULONG mtu);
void NetAdapterSetDataPathCapabilities(NETADAPTER n, NET_ADAPTER_TX_CAPABILITIES *t, NET_ADAPTER_RX_CAPABILITIES *r);
void NetAdapterSetLinkState(NETADAPTER n, NET_ADAPTER_LINK_STATE *s);
typedef struct { ULONG flags; SIZE_T count; NET_ADAPTER_LINK_LAYER_ADDRESS list[40]; } *NETRECEIVEFILTER;
typedef enum {
    NetPacketFilterFlagDirected = 1, NetPacketFilterFlagMulticast = 2, NetPacketFilterFlagAllMulticast = 4,
    NetPacketFilterFlagBroadcast = 8, NetPacketFilterFlagPromiscuous = 0x20
} NET_PACKET_FILTER_FLAGS;
typedef void EVT_NET_ADAPTER_SET_RECEIVE_FILTER(NETADAPTER, NETRECEIVEFILTER);
typedef struct {
    ULONG SupportedPacketFilters; SIZE_T MaximumMulticastAddresses; EVT_NET_ADAPTER_SET_RECEIVE_FILTER *Evt;
} NET_ADAPTER_RECEIVE_FILTER_CAPABILITIES;
#define NET_ADAPTER_RECEIVE_FILTER_CAPABILITIES_INIT(c, e) \
    ((c)->SupportedPacketFilters = 0, (c)->MaximumMulticastAddresses = 0, (c)->Evt = (e))
void NetAdapterSetReceiveFilterCapabilities(NETADAPTER n, NET_ADAPTER_RECEIVE_FILTER_CAPABILITIES *c);
static inline NET_PACKET_FILTER_FLAGS NetReceiveFilterGetPacketFilter(NETRECEIVEFILTER f) { return (NET_PACKET_FILTER_FLAGS)f->flags; }
static inline SIZE_T NetReceiveFilterGetMulticastAddressCount(NETRECEIVEFILTER f) { return f->count; }
static inline NET_ADAPTER_LINK_LAYER_ADDRESS const *NetReceiveFilterGetMulticastAddressList(NETRECEIVEFILTER f) { return f->list; }
NTSTATUS NetAdapterStart(NETADAPTER n);

/* ---- WiFiCx ---- */
enum { WDI_TASK_SCAN = 4, WDI_TASK_CONNECT = 6, WDI_TASK_DOT11_RESET = 7, WDI_TASK_DISCONNECT = 8,
       WDI_TASK_SET_RADIO_STATE = 11, WDI_GET_STATISTICS = 34, WDI_GET_BSS_ENTRY_LIST = 47, WDI_ABORT_TASK = 75,
       WDI_SET_ADAPTER_CONFIGURATION = 85, WDI_TASK_CHANGE_OPERATION_MODE = 90, WDI_TASK_ROAM = 100,
       WDI_SET_SAE_AUTH_PARAMS = 135,
       WDI_INDICATION_DISCONNECT_COMPLETE = 21, WDI_INDICATION_SET_RADIO_STATE_COMPLETE = 22,
       WDI_INDICATION_DISASSOCIATION = 51, WDI_INDICATION_LINK_STATE_CHANGE = 53, WDI_INDICATION_SCAN_COMPLETE = 60,
       WDI_INDICATION_BSS_ENTRY_LIST = 62, WDI_INDICATION_DOT11_RESET_COMPLETE = 63, WDI_INDICATION_CONNECT_COMPLETE = 64,
       WDI_INDICATION_ASSOCIATION_RESULT = 76, WDI_INDICATION_ROAM_COMPLETE = 101, WDI_INDICATION_SAE_AUTH_PARAMS_NEEDED = 134,
       WDI_VERSION_1_1_7 = 0x00010107, WDI_VERSION_1_1_10 = 0x0001010a };
typedef enum { WDI_BAND_ID_2400 = 1, WDI_BAND_ID_5000 = 2, WDI_BAND_ID_6000 = 4 } WDI_BAND_ID;
typedef enum { WDI_PHY_TYPE_OFDM = 4, WDI_PHY_TYPE_HRDSSS, WDI_PHY_TYPE_ERP, WDI_PHY_TYPE_HT, WDI_PHY_TYPE_VHT,
               WDI_PHY_TYPE_HE = 10 } WDI_PHY_TYPE;
typedef struct { UINT32 ChannelNumber, ChannelCenterFrequency; } WDI_CHANNEL_MAPPING_ENTRY;
typedef struct { UINT8 DataRateFlag; UINT16 DataRateValue; } WDI_DATA_RATE_ENTRY;
enum { WDI_DATA_RATE_RX_RATE = 2, WDI_DATA_RATE_TX_RATE = 4 };
typedef struct {
    WDI_BAND_ID BandID; BOOLEAN BandState;
    ULONG NumValidPhyTypes; WDI_PHY_TYPE *ValidPhyTypeList;
    ULONG NumValidChannelTypes; WDI_CHANNEL_MAPPING_ENTRY *ValidChannelTypes;
    ULONG NumChannelWidths; UINT32 *ChannelWidthList;
} WIFI_BAND_INFO;
typedef struct { ULONG Size, NumBands; WIFI_BAND_INFO *BandInfoList; } WIFI_BAND_CAPABILITIES;
typedef struct { WDI_PHY_TYPE PhyType; SIZE_T NumberDataRateEntries; WDI_DATA_RATE_ENTRY DataRateList[126]; } WIFI_PHY_INFO;
typedef struct { ULONG Size, NumPhyTypes; WIFI_PHY_INFO *PhyInfoList; } WIFI_PHY_CAPABILITIES;
typedef struct {
    BOOLEAN HardwareRadioState, SoftwareRadioState, ActionFramesSupported, SAEAuthenticationSupported;
    UCHAR FirmwareVersion[255];
    UINT8 NumRxStreams, NumTxStreams;
} WIFI_DEVICE_CAPABILITIES;
enum { DOT11_AUTH_ALGO_80211_OPEN = 1, DOT11_AUTH_ALGO_RSNA = 6, DOT11_AUTH_ALGO_RSNA_PSK = 7, DOT11_AUTH_ALGO_WPA3_SAE = 9,
       DOT11_AUTH_ALGO_WPA3_ENT = 11, DOT11_CIPHER_ALGO_NONE = 0, DOT11_CIPHER_ALGO_CCMP = 4, DOT11_CIPHER_ALGO_BIP = 6,
       DOT11_EXEMPT_NO_EXEMPTION = 0, DOT11_EXEMPT_ALWAYS = 1 };
typedef struct { int auth, cipher; } DOT11_AUTH_CIPHER_PAIR, *PDOT11_AUTH_CIPHER_PAIR;
typedef struct {
    UINT32 ScanSSIDListSize, DesiredSSIDListSize, PrivacyExemptionListSize, KeyMappingTableSize, DefaultKeyTableSize,
        WEPKeyValueMaxLength, MaxNumPerSTA;
    UINT8 SupportedQOSFlags, MFPCapable;
    ULONG NumSupportedUnicastAlgorithms, NumSupportedMulticastDataAlgorithms, NumSupportedMulticastMgmtAlgorithms;
    PDOT11_AUTH_CIPHER_PAIR UnicastAlgorithmsList, MulticastDataAlgorithmsList, MulticastMgmtAlgorithmsList;
} WIFI_STATION_CAPABILITIES;
#define WIFI_DEVICE_CAPABILITIES_INIT(c) memset((c), 0, sizeof(*(c)))
#define WIFI_STATION_CAPABILITIES_INIT(c) memset((c), 0, sizeof(*(c)))
NTSTATUS WifiDeviceSetDeviceCapabilities(WDFDEVICE d, WIFI_DEVICE_CAPABILITIES *c);
NTSTATUS WifiDeviceSetBandCapabilities(WDFDEVICE d, WIFI_BAND_CAPABILITIES *c);
NTSTATUS WifiDeviceSetPhyCapabilities(WDFDEVICE d, WIFI_PHY_CAPABILITIES *c);
NTSTATUS WifiDeviceSetStationCapabilities(WDFDEVICE d, WIFI_STATION_CAPABILITIES *c);
typedef void EVT_WIFI_DEVICE_SEND_COMMAND(WDFDEVICE, WIFIREQUEST);
typedef NTSTATUS EVT_WIFI_DEVICE_CREATE_ADAPTER(WDFDEVICE, NETADAPTER_INIT *);
typedef struct WIFIDIRECT_DEVICE_INIT WIFIDIRECT_DEVICE_INIT;
typedef NTSTATUS EVT_WIFI_DEVICE_CREATE_WIFIDIRECTDEVICE(WDFDEVICE, WIFIDIRECT_DEVICE_INIT *);
typedef struct {
    ULONG version; EVT_WIFI_DEVICE_SEND_COMMAND *send; EVT_WIFI_DEVICE_CREATE_ADAPTER *create;
    EVT_WIFI_DEVICE_CREATE_WIFIDIRECTDEVICE *direct;
} WIFI_DEVICE_CONFIG;
#define WIFI_DEVICE_CONFIG_INIT(c, v, s, a, w) ((c)->version = (v), (c)->send = (s), (c)->create = (a), (c)->direct = (w))
NTSTATUS WifiDeviceInitConfig(PWDFDEVICE_INIT i);
NTSTATUS WifiDeviceInitialize(WDFDEVICE d, WIFI_DEVICE_CONFIG *c);
ULONG WifiDeviceGetOsWdiVersion(WDFDEVICE d);
void WifiDeviceReceiveIndication(WDFDEVICE d, UINT16 id, WDFMEMORY m);
UINT16 WifiRequestGetMessageId(WIFIREQUEST r);
PVOID WifiRequestGetInOutBuffer(WIFIREQUEST r, UINT *in_len, UINT *out_len);
void WifiRequestSetBytesNeeded(WIFIREQUEST r, UINT n);
void WifiRequestComplete(WIFIREQUEST r, NTSTATUS s, UINT n);
enum { WIFI_ADAPTER_EXTENSIBLE_STATION = 1 };
typedef struct { int type; } WIFI_ADAPTER_TX_DEMUX;
#define WIFI_ADAPTER_TX_WMMINFO_DEMUX_INIT(d) ((d)->type = 1)
int WifiAdapterInitGetType(NETADAPTER_INIT *i);
void WifiAdapterInitAddTxDemux(NETADAPTER_INIT *i, WIFI_ADAPTER_TX_DEMUX *d);
NTSTATUS WifiAdapterInitialize(NETADAPTER n);
UINT16 WifiAdapterGetPortId(NETADAPTER n);
UINT8 WifiTxQueueGetDemuxWmmInfo(NETPACKETQUEUE q);

#endif /* WDK_SHIM_H */
