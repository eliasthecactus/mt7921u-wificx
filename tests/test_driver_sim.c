/*
 * SPDX-License-Identifier: BSD-3-Clause
 * Runs the complete Windows driver (src/wificx) against a model of Windows, of the adapter's
 * registers and firmware, and of an access point. See wdk_shim/wdk_shim.h for what this can and
 * cannot prove.
 */

#include <assert.h>
#include <stdarg.h>
#include <stdlib.h>

#include "../src/wificx/driver.h"

/* ------------------------------------------------------------------ */
/* Windows model                                                       */
/* ------------------------------------------------------------------ */

#define RING 256u

typedef struct sim_obj {
    struct sim_obj *parent, *next;
    EVT_WDF_OBJECT_CONTEXT_CLEANUP *cleanup;
    void *ctx;
    void *data;                /* WDFMEMORY */
    size_t len;
    /* work item, timer */
    EVT_WDF_WORKITEM *work;
    EVT_WDF_TIMER *timer;
    bool queued;
    uint64_t due;
    int held;                  /* wait lock */
    /* pipe */
    int ep;
    bool in, started;
    WDF_USB_CONTINUOUS_READER_CONFIG reader;
    /* request */
    struct sim_obj *pipe, *mem;
    size_t tx_len;
    EVT_WDF_REQUEST_COMPLETION_ROUTINE *done;
    void *done_ctx;
    bool sent;
    NTSTATUS status;
    /* packet queue */
    NET_PACKET_QUEUE_CONFIG q;
    NET_RING ring[2];
    NET_RING_COLLECTION coll;
    NET_PACKET pkts[RING];
    NET_FRAGMENT frags[RING];
    NET_FRAGMENT_VIRTUAL_ADDRESS va[RING];
    NET_PACKET_WIFI_EXEMPTION_ACTION exempt[RING];
    bool notified;
    /* WIFIREQUEST */
    uint16_t msg;
    uint8_t buf[4096];
    uint32_t in_len, out_cap;
    bool completed;
    uint32_t written, needed;
} obj_t;

static obj_t *g_objs;
static int g_allocs;
static int g_spin;                       /* spin locks held: > 0 means DISPATCH_LEVEL */
static uint64_t g_now = 10000000;        /* 100 ns */
static WDF_PNPPOWER_EVENT_CALLBACKS g_pnp;
static WIFI_DEVICE_CONFIG g_wifi;
static NET_ADAPTER_DATAPATH_CALLBACKS g_datapath;
static obj_t *g_dev, *g_adapter, *g_usb, *g_ifs[4], *g_pipes[8], *g_rxq, *g_txq;
static PMT7921U_DEVICE_CONTEXT D;
static bool g_connected;
static int g_failed_action;
static bool g_fw_files_missing;
static uint8_t g_cur_mac[6];
static bool g_verbose;

/* Every message gets formatted, so that the sanitizers see its arguments. */
static bool g_etw_open;
static char g_last_error[256];

NTSTATUS EtwRegister(const GUID *provider, PVOID callback, PVOID context, REGHANDLE *h)
{
    (void)callback; (void)context;
    assert(provider->Data1 != 0u && !g_etw_open);
    g_etw_open = true;
    *h = 7u;
    return STATUS_SUCCESS;
}
NTSTATUS EtwUnregister(REGHANDLE h) { assert(h == 7u && g_etw_open); g_etw_open = false; return STATUS_SUCCESS; }
BOOLEAN EtwProviderEnabled(REGHANDLE h, UCHAR level, uint64_t keyword) { (void)level; (void)keyword; return h == 7u && g_etw_open; }
NTSTATUS EtwWriteString(REGHANDLE h, UCHAR level, uint64_t keyword, const GUID *activity, const WCHAR *text)
{
    (void)keyword; (void)activity;
    assert(h == 7u && g_etw_open && level >= 2u && level <= 5u && text[0] != L'\0');
    if (level == 2u) {
        (void)snprintf(g_last_error, sizeof(g_last_error), "%ls", text);
    }
    if (g_verbose) {
        printf("[%u] %ls\n", level, text);
    }
    return STATUS_SUCCESS;
}
NTSTATUS RtlStringCbVPrintfA(char *d, size_t n, const char *fmt, va_list ap)
{
    return vsnprintf(d, n, fmt, ap) < (int)n ? STATUS_SUCCESS : STATUS_BUFFER_TOO_SMALL;
}

static obj_t *obj_new(WDF_OBJECT_ATTRIBUTES *a, obj_t *parent)
{
    obj_t *o = calloc(1u, sizeof(*o));
    assert(o != NULL);
    g_allocs++;
    o->parent = (a != NULL && a->ParentObject != NULL) ? a->ParentObject : parent;
    if (a != NULL && a->ContextSize != 0u) {
        o->ctx = calloc(1u, a->ContextSize);
    }
    if (a != NULL) {
        o->cleanup = a->EvtCleanupCallback;
    }
    o->next = g_objs;
    g_objs = o;
    return o;
}

void WdfObjectDelete(WDFOBJECT o)
{
    bool again = true;
    while (again) {
        again = false;
        for (obj_t *c = g_objs; c != NULL; c = c->next) {
            if (c->parent == o) {
                WdfObjectDelete(c);
                again = true;
                break;
            }
        }
    }
    if (o->cleanup != NULL) {
        o->cleanup(o);
    }
    for (obj_t **p = &g_objs; *p != NULL; p = &(*p)->next) {
        if (*p == o) {
            *p = o->next;
            break;
        }
    }
    free(o->ctx);
    free(o->data);
    free(o);
    g_allocs--;
}

PVOID sim_context(WDFOBJECT o) { assert(o != NULL && o->ctx != NULL); return o->ctx; }
static void passive(void) { assert(g_spin == 0); }
void sim_paged_code(void) { passive(); }

void KeInitializeSpinLock(KSPIN_LOCK *l) { l->held = 0; }
void KeAcquireSpinLock(KSPIN_LOCK *l, KIRQL *old)
{
    assert(l->held == 0 && g_spin == 0); /* no recursion, and the driver promises never to nest */
    *old = 0;
    l->held = 1;
    g_spin++;
}
void KeReleaseSpinLock(KSPIN_LOCK *l, KIRQL old) { (void)old; assert(l->held == 1); l->held = 0; g_spin--; }
void KeInitializeEvent(KEVENT *e, int type, BOOLEAN state) { (void)type; e->signalled = state; }
void KeClearEvent(KEVENT *e) { e->signalled = 0; }
LONG KeSetEvent(KEVENT *e, LONG i, BOOLEAN w) { (void)i; (void)w; e->signalled = 1; return 0; }
NTSTATUS KeWaitForSingleObject(PVOID object, int reason, int mode, BOOLEAN alertable, LARGE_INTEGER *timeout)
{
    KEVENT *e = object;
    (void)reason; (void)mode; (void)alertable;
    passive();
    if (e->signalled) {
        e->signalled = 0;
        return STATUS_SUCCESS;
    }
    g_now += (uint64_t)-timeout->QuadPart; /* the firmware model answers at once or never */
    return STATUS_TIMEOUT;
}
NTSTATUS KeDelayExecutionThread(int mode, BOOLEAN alertable, LARGE_INTEGER *interval)
{
    (void)mode; (void)alertable;
    passive();
    g_now += (uint64_t)-interval->QuadPart;
    return STATUS_SUCCESS;
}
uint64_t KeQueryInterruptTime(void) { return g_now; }
void KeQuerySystemTime(LARGE_INTEGER *t) { t->QuadPart = (int64_t)(g_now + 133000000000000000ull); }

PVOID ExAllocatePool2(uint64_t flags, SIZE_T size, ULONG tag) { (void)flags; (void)tag; g_allocs++; return calloc(1u, size); }
void ExFreePoolWithTag(PVOID p, ULONG tag) { (void)tag; assert(p != NULL); g_allocs--; free(p); }
WCHAR RtlUpcaseUnicodeChar(WCHAR c) { return (c >= L'a' && c <= L'z') ? (WCHAR)(c - 32) : c; }
void RtlInitUnicodeString(UNICODE_STRING *s, PCWSTR v)
{
    s->Length = (USHORT)(wcslen(v) * sizeof(WCHAR));
    s->MaximumLength = (USHORT)(s->Length + sizeof(WCHAR));
    s->Buffer = (WCHAR *)(uintptr_t)v;
}
NTSTATUS RtlStringCchPrintfW(WCHAR *d, size_t n, const WCHAR *fmt, PCSTR name)
{
    size_t len = strlen(name);
    assert(wcscmp(fmt, L"%hs") == 0 && len < n);
    for (size_t i = 0; i <= len; i++) {
        d[i] = (WCHAR)name[i];
    }
    return STATUS_SUCCESS;
}
NTSTATUS RtlStringCchPrintfA(char *d, size_t n, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    (void)vsnprintf(d, n, fmt, ap);
    va_end(ap);
    return STATUS_SUCCESS;
}
NTSTATUS RtlStringCbCopyA(char *d, size_t n, const char *s) { (void)snprintf(d, n, "%s", s); return STATUS_SUCCESS; }

/* ---- Firmware files ---- */
static uint8_t g_patch[192], g_ram[228];
static void put_be32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; }
static void build_firmware(void)
{
    mt7921u_patch_hdr_raw_t *ph = (mt7921u_patch_hdr_raw_t *)g_patch;
    mt7921u_patch_sec_raw_t *ps = (mt7921u_patch_sec_raw_t *)(g_patch + 96);
    put_be32(ph->desc.n_region_be, 1u);
    put_be32(ps->type_be, MT_PATCH_SEC_TYPE_INFO);
    put_be32(ps->offs_be, 160u);
    put_be32(ps->size_be, 32u);
    put_be32(ps->addr_be, MT_CONNAC2_PATCH_ADDR_2);
    put_be32(ps->len_be, 32u);
    mt7921u_fw_region_raw_t *r = (mt7921u_fw_region_raw_t *)(g_ram + 112);
    mt7921u_fw_trailer_raw_t *t = (mt7921u_fw_trailer_raw_t *)(g_ram + 192);
    mt_put_le32(r[0].addr_le, 0x80000u);
    mt_put_le32(r[0].len_le, 64u);
    r[0].feature_set = MT_FW_FEATURE_OVERRIDE_ADDR;
    mt_put_le32(r[1].addr_le, 0x100000u);
    mt_put_le32(r[1].len_le, 48u);
    t->n_region = 2u;
    memcpy(t->fw_ver, "0001020304", 10u);
    memcpy(t->build_date, "20261216213000a", 15u);
}
static int g_driver_dir; /* open handles */
WDFDRIVER WdfGetDriver(void) { return NULL; }
PDRIVER_OBJECT WdfDriverWdmGetDriverObject(WDFDRIVER d) { (void)d; return NULL; }
NTSTATUS IoGetDriverDirectory(PDRIVER_OBJECT d, int type, ULONG flags, HANDLE *h)
{
    (void)d;
    passive();
    assert(type == DriverDirectoryImage && flags == 0);
    g_driver_dir++;
    *h = &g_driver_dir;
    return STATUS_SUCCESS;
}
NTSTATUS ZwCreateFile(HANDLE *h, ULONG access, OBJECT_ATTRIBUTES *o, IO_STATUS_BLOCK *io, LARGE_INTEGER *alloc, ULONG attr,
                      ULONG share, ULONG disposition, ULONG options, PVOID ea, ULONG ea_len)
{
    (void)access; (void)io; (void)alloc; (void)attr; (void)share; (void)disposition; (void)options; (void)ea; (void)ea_len;
    passive();
    if (g_fw_files_missing) {
        return STATUS_OBJECT_NAME_NOT_FOUND;
    }
    assert(o->RootDirectory == &g_driver_dir && g_driver_dir == 1);
    assert(wcschr(o->ObjectName->Buffer, L'\\') == NULL);
    *h = (wcsstr(o->ObjectName->Buffer, L"patch") != NULL) ? g_patch : g_ram;
    return STATUS_SUCCESS;
}
NTSTATUS ZwQueryInformationFile(HANDLE h, IO_STATUS_BLOCK *io, PVOID info, ULONG len, int cls)
{
    (void)io; (void)len; (void)cls;
    ((FILE_STANDARD_INFORMATION *)info)->EndOfFile.QuadPart = (h == g_patch) ? (int64_t)sizeof(g_patch) : (int64_t)sizeof(g_ram);
    return STATUS_SUCCESS;
}
NTSTATUS ZwReadFile(HANDLE h, HANDLE ev, PVOID apc, PVOID apc_ctx, IO_STATUS_BLOCK *io, PVOID buf, ULONG len,
                    LARGE_INTEGER *off, ULONG *key)
{
    (void)ev; (void)apc; (void)apc_ctx; (void)off; (void)key;
    memcpy(buf, h, len);
    io->Information = len;
    return STATUS_SUCCESS;
}
NTSTATUS ZwClose(HANDLE h)
{
    if (h == &g_driver_dir) {
        g_driver_dir--;
        assert(g_driver_dir == 0);
    }
    return STATUS_SUCCESS;
}

/* ---- KMDF ---- */
NTSTATUS WdfDriverCreate(PDRIVER_OBJECT d, PCUNICODE_STRING p, PWDF_OBJECT_ATTRIBUTES a, WDF_DRIVER_CONFIG *c, WDFDRIVER *o)
{
    (void)d; (void)p; (void)a; (void)o;
    assert(c->EvtDriverDeviceAdd == Mt7921uEvtDriverDeviceAdd && c->EvtDriverUnload == Mt7921uEvtDriverUnload);
    return STATUS_SUCCESS;
}
void WdfDeviceInitSetPnpPowerEventCallbacks(PWDFDEVICE_INIT i, WDF_PNPPOWER_EVENT_CALLBACKS *c) { (void)i; g_pnp = *c; }
NTSTATUS WdfDeviceCreate(PWDFDEVICE_INIT *i, PWDF_OBJECT_ATTRIBUTES a, WDFDEVICE *d) { (void)i; *d = g_dev = obj_new(a, NULL); return STATUS_SUCCESS; }
void WdfDeviceSetFailed(WDFDEVICE d, int action) { (void)d; passive(); g_failed_action = action; }
NTSTATUS WdfDeviceOpenRegistryKey(WDFDEVICE d, ULONG type, ACCESS_MASK m, PWDF_OBJECT_ATTRIBUTES a, WDFKEY *k)
{
    (void)type; (void)m;
    *k = obj_new(a, d);
    return STATUS_SUCCESS;
}
NTSTATUS WdfRegistryQueryUnicodeString(WDFKEY k, PCUNICODE_STRING n, USHORT *len, PUNICODE_STRING v)
{
    (void)k; (void)len;
    assert(wcscmp(n->Buffer, L"CountryCode") == 0);
    v->Buffer[0] = L'c';
    v->Buffer[1] = L'h';
    v->Length = 2 * sizeof(WCHAR);
    return STATUS_SUCCESS;
}
void WdfRegistryClose(WDFKEY k) { WdfObjectDelete(k); }
NTSTATUS WdfWaitLockCreate(PWDF_OBJECT_ATTRIBUTES a, WDFWAITLOCK *l) { *l = obj_new(a, NULL); return STATUS_SUCCESS; }
NTSTATUS WdfWaitLockAcquire(WDFWAITLOCK l, int64_t *timeout) { (void)timeout; passive(); assert(l->held == 0); l->held = 1; return STATUS_SUCCESS; }
void WdfWaitLockRelease(WDFWAITLOCK l) { passive(); assert(l->held == 1); l->held = 0; }
NTSTATUS WdfWorkItemCreate(WDF_WORKITEM_CONFIG *c, PWDF_OBJECT_ATTRIBUTES a, WDFWORKITEM *w)
{
    *w = obj_new(a, NULL);
    (*w)->work = c->EvtWorkItemFunc;
    return STATUS_SUCCESS;
}
void WdfWorkItemEnqueue(WDFWORKITEM w) { w->queued = true; }
void WdfWorkItemFlush(WDFWORKITEM w)
{
    passive();
    if (w->queued) {
        w->queued = false;
        w->work(w);
    }
}
WDFOBJECT WdfWorkItemGetParentObject(WDFWORKITEM w) { return w->parent; }
NTSTATUS WdfTimerCreate(WDF_TIMER_CONFIG *c, PWDF_OBJECT_ATTRIBUTES a, WDFTIMER *t)
{
    *t = obj_new(a, NULL);
    (*t)->timer = c->EvtTimerFunc;
    return STATUS_SUCCESS;
}
BOOLEAN WdfTimerStart(WDFTIMER t, int64_t due) { t->due = g_now + (uint64_t)-due; return FALSE; }
BOOLEAN WdfTimerStop(WDFTIMER t, BOOLEAN wait) { (void)wait; passive(); t->due = 0; return FALSE; }
WDFOBJECT WdfTimerGetParentObject(WDFTIMER t) { return t->parent; }
NTSTATUS WdfMemoryCreate(PWDF_OBJECT_ATTRIBUTES a, int pool, ULONG tag, size_t len, WDFMEMORY *m, PVOID *buf)
{
    (void)pool; (void)tag;
    *m = obj_new(a, NULL);
    (*m)->data = calloc(1u, len);
    (*m)->len = len;
    *buf = (*m)->data;
    return STATUS_SUCCESS;
}
PVOID WdfMemoryGetBuffer(WDFMEMORY m, size_t *len)
{
    if (len != NULL) {
        *len = m->len;
    }
    return m->data;
}

/* Run everything that is due now; `ms` lets virtual time pass. */
static void run(uint32_t ms)
{
    const uint64_t end = g_now + (uint64_t)ms * 10000u;
    for (;;) {
        bool worked = false;
        for (obj_t *o = g_objs; o != NULL; o = o->next) {
            if (o->work != NULL && o->queued) {
                o->queued = false;
                o->work(o);
                worked = true;
                break;
            }
            if (o->timer != NULL && o->due != 0u && o->due <= g_now) {
                o->due = 0;
                o->timer(o);
                worked = true;
                break;
            }
        }
        if (!worked) {
            uint64_t next = end;
            for (obj_t *o = g_objs; o != NULL; o = o->next) {
                if (o->timer != NULL && o->due > g_now && o->due < next) {
                    next = o->due;
                }
            }
            if (g_now >= end) {
                return;
            }
            g_now = next;
        }
    }
}

/* ------------------------------------------------------------------ */
/* Adapter model: registers, firmware                                  */
/* ------------------------------------------------------------------ */

#define MAX_REGS 512
static struct { uint32_t addr, val; } g_regs[MAX_REGS];
static int g_num_regs;
static uint32_t *reg(uint32_t addr)
{
    for (int i = 0; i < g_num_regs; i++) {
        if (g_regs[i].addr == addr) {
            return &g_regs[i].val;
        }
    }
    assert(g_num_regs < MAX_REGS);
    g_regs[g_num_regs].addr = addr;
    g_regs[g_num_regs].val = 0;
    return &g_regs[g_num_regs++].val;
}

typedef struct { bool uni, ce; uint8_t cid, ext, seq; uint8_t body[1600]; size_t len; } fwcmd_t;
static fwcmd_t g_cmds[512];
static int g_num_cmds;
static struct {
    bool hang;                  /* no command is answered */
    bool no_scan_done;
    bool hold_tx;               /* data transfers do not complete */
    bool scan_finds_ap;
    int reject_uni;             /* unified command ID that is refused, 0 = none */
    int power_last;             /* transmit power tables whose last message has arrived */
    uint8_t scan_seq;
    int boots;
    int resets;
    uint32_t fwdl_bytes;
    bool stale_first;           /* send a response with an old sequence number first */
} FW;

static uint8_t g_ap_mac[6] = { 0x60, 0x38, 0xe0, 0xaa, 0xbb, 0xcc };
static const uint8_t g_ap2_mac[6] = { 0x60, 0x38, 0xe0, 0xaa, 0xbb, 0xdd };
static const uint8_t g_sta_mac[6] = { 0x00, 0x0c, 0x43, 0x79, 0x21, 0x01 };

static void pipe_in(int which, const uint8_t *data, size_t len)
{
    obj_t *p = D->InPipes[which];
    assert(g_spin == 0);
    if (!p->started) {
        return;
    }
    assert(len <= p->reader.TransferLength);
    obj_t m;
    memset(&m, 0, sizeof(m));
    m.data = malloc(len); /* exact size, so that ASan sees every over-read */
    memcpy(m.data, data, len);
    p->reader.EvtUsbTargetPipeReadComplete(p, &m, len, p->reader.EvtUsbTargetPipeReadCompleteContext);
    free(m.data);
}

static void mcu_event(uint8_t eid, uint8_t seq, uint8_t option, const uint8_t *payload, size_t len, bool short_hdr)
{
    uint8_t b[2048];
    memset(b, 0, sizeof(b));
    const size_t hdr = sizeof(mt7921u_mcu_rxd_t) - (short_hdr ? 4u : 0u);
    mt7921u_mcu_rxd_t *r = (mt7921u_mcu_rxd_t *)b;
    r->eid = eid;
    r->seq = seq;
    r->option = option;
    memcpy(b + hdr, payload, len);
    mt_put_le32(b, mt_field_prep(MT_RXD0_LENGTH, (uint32_t)(hdr + len)) | mt_field_prep(MT_RXD0_PKT_TYPE, MT_RX_PKT_RX_EVENT));
    pipe_in(MT_EP_IN_CMD_RESP, b, hdr + len);
}

static size_t ap_beacon_body(uint8_t *b, uint8_t akm);
static void ap_rx(const uint8_t *frame, size_t len, bool protect);
static void rx_mgmt(uint8_t stype, const uint8_t *from, const uint8_t *body, size_t len, bool decrypted);

static void fw_beacon(const uint8_t *bssid)
{
    uint8_t saved[6];
    uint8_t body[512];
    memcpy(saved, g_ap_mac, 6u);
    const size_t n = ap_beacon_body(body, 2u);
    rx_mgmt(8u, bssid, body, n, false);
    memcpy(g_ap_mac, saved, 6u);
}

static void fw_command(const uint8_t *d, size_t len)
{
    const uint8_t *pkt = d + MT_USB_HDR_SIZE;
    const size_t plen = mt_get_le32(d) & 0xffffu;
    assert(plen + MT_USB_HDR_SIZE <= len && g_num_cmds < 512);
    fwcmd_t *c = &g_cmds[g_num_cmds++];
    memset(c, 0, sizeof(*c));
    /* The unified header has the packet type at offset 37, the other one at 37 too, but the CID differs. */
    const mt7921u_mcu_uni_txd_t *u = (const mt7921u_mcu_uni_txd_t *)pkt;
    const mt7921u_mcu_txd_t *t = (const mt7921u_mcu_txd_t *)pkt;
    c->uni = mt_get_le16(t->pq_id_le) != MT_MCU_PQ_ID(MT_TX_PORT_IDX_MCU, MT_TX_MCU_PORT_RX_Q0);
    const size_t hdr = c->uni ? sizeof(*u) : sizeof(*t);
    if (c->uni) {
        c->cid = u->cid_le[0];
        c->seq = u->seq;
    } else {
        c->cid = t->cid;
        c->ext = t->ext_cid;
        c->seq = t->seq;
        c->ce = t->ext_cid == 0u && t->set_query != MT_MCU_Q_NA;
    }
    c->len = plen - hdr;
    assert(c->seq >= 1u && c->seq <= 15u && c->len <= sizeof(c->body));
    memcpy(c->body, pkt + hdr, c->len);

    if (FW.hang) {
        return;
    }
    if (FW.stale_first) {
        const uint8_t junk[8] = { 0 };
        mcu_event(1u, (uint8_t)((c->seq % 15u) + 1u), 0u, junk, 8u, false);
    }
    if (c->uni) {
        uint8_t st[8] = { c->cid };
        mt_put_le32(st + 4u, (FW.reject_uni == c->cid) ? 1u : 0u);
        mcu_event(1u, c->seq, MT_MCU_OPTION_UNI_EVENT, st, sizeof(st), false);
        return;
    }
    if (c->ce) {
        if (c->cid == (MT_MCU_CE_CMD_GET_NIC_CAPAB & 0xffu)) {
            uint8_t cap[4u + 8u + 6u + 8u + 12u + 8u + 1u] = { 3u };
            size_t p = 4u;
            mt_put_le32(cap + p, MT_NIC_CAP_MAC_ADDR);
            mt_put_le32(cap + p + 4u, 6u);
            memcpy(cap + p + 8u, g_sta_mac, 6u);
            p += 14u;
            const uint8_t phy[12] = { 1u, 1u, 0u, MT_CMD_CBW_80MHZ, 2u, 0u, 1u, 1u, 1u, 1u, 3u, 1u };
            mt_put_le32(cap + p, MT_NIC_CAP_PHY);
            mt_put_le32(cap + p + 4u, 12u);
            memcpy(cap + p + 8u, phy, 12u);
            p += 20u;
            mt_put_le32(cap + p, MT_NIC_CAP_6G);
            mt_put_le32(cap + p + 4u, 1u);
            mcu_event(1u, c->seq, 0u, cap, sizeof(cap), false);
        } else if (c->cid == (MT_MCU_CE_CMD_START_HW_SCAN & 0xffu)) {
            FW.scan_seq = c->body[0];
            if (FW.scan_finds_ap) {
                fw_beacon(g_ap_mac);
                fw_beacon(g_ap2_mac);
            }
            if (!FW.no_scan_done) {
                uint8_t done[12] = { FW.scan_seq };
                mcu_event(MT_MCU_EVENT_SCAN_DONE, 0u, 0u, done, sizeof(done), false);
            }
        } else if (c->cid == MT_MCU_CE_CMD_REG_READ) {
            uint8_t r[8] = { 0 };
            memcpy(r, c->body, 4u);
            mcu_event(1u, c->seq, 0u, r, sizeof(r), false);
        } else if (c->cid == MT_MCU_CE_CMD_SET_RATE_TX_POWER) {
            assert(c->len == 44u + (162u * c->body[4]) && memcmp(c->body + 8u, "CH", 2u) == 0);
            FW.power_last += c->body[6];
        }
        return; /* CE set commands are not answered */
    }
    if (c->cid == (MT_MCU_CMD_PATCH_SEM_CONTROL & 0xffu)) {
        const uint8_t r = (mt_get_le32(c->body) == MT_PATCH_SEM_GET) ? MT_PATCH_NOT_DL_SEM_SUCCESS : MT_PATCH_REL_SEM_SUCCESS;
        mcu_event(MT_MCU_EVENT_MT_PATCH_SEM, c->seq, 0u, &r, 1u, true);
    } else if (c->cid == (MT_MCU_CMD_PATCH_FINISH_REQ & 0xffu)) {
        const uint8_t r = 0;
        mcu_event(1u, c->seq, 0u, &r, 1u, true);
    } else {
        const uint8_t r[4] = { 0 };
        if (c->cid == (MT_MCU_CMD_FW_START_REQ & 0xffu)) {
            *reg(MT_CONN_ON_MISC) |= MT_TOP_MISC2_FW_N9_RDY;
            FW.boots++;
        }
        mcu_event(1u, c->seq, 0u, r, 4u, false);
    }
}

typedef struct { uint8_t wcid; bool protect, is_80211; uint8_t ep; uint8_t data[1700]; size_t len; } txframe_t;
static txframe_t g_tx[512];
static int g_num_tx;

static void usb_out(int ep, const uint8_t *d, size_t len)
{
    assert((len & 3u) == 0u);
    if (ep == MT_EP_OUT_INBAND_CMD) {
        fw_command(d, len);
        return;
    }
    if ((*reg(MT_CONN_ON_MISC) & MT_TOP_MISC2_FW_N9_RDY) != MT_TOP_MISC2_FW_N9_RDY) {
        FW.fwdl_bytes += mt_get_le32(d) & 0xffffu; /* firmware download */
        return;
    }
    const uint32_t txd1 = mt_get_le32(d + 8u);
    const uint32_t txd3 = mt_get_le32(d + 16u);
    const size_t total = mt_get_le32(d) & 0xffffu;
    assert(g_num_tx < 512 && total + 4u <= len);
    txframe_t *t = &g_tx[g_num_tx++];
    memset(t, 0, sizeof(*t));
    t->ep = (uint8_t)ep;
    t->wcid = (uint8_t)mt_field_get(MT_TXD1_WLAN_IDX, txd1);
    t->is_80211 = mt_field_get(MT_TXD1_HDR_FORMAT, txd1) == MT_HDR_FORMAT_802_11;
    t->protect = (txd3 & MT_TXD3_PROTECT_FRAME) != 0u;
    t->len = total - MT_USB_TXD_SIZE;
    memcpy(t->data, d + MT_USB_HDR_SIZE + MT_USB_TXD_SIZE, t->len);
    if (t->is_80211 && (t->data[0] & 0x0cu) == 0u) {
        assert(ep == MT_EP_OUT_HCCA);
        ap_rx(t->data, t->len, t->protect);
    }
}

/* Two layouts exist: Wi-Fi alone, or Bluetooth on interfaces 0 to 2 and Wi-Fi on 3 */
static bool g_composite;
static bool g_configured;
static int num_interfaces(void) { return g_composite ? 4 : 1; }

NTSTATUS WdfUsbTargetDeviceCreateWithParameters(WDFDEVICE d, WDF_USB_DEVICE_CREATE_CONFIG *c, PWDF_OBJECT_ATTRIBUTES a, WDFUSBDEVICE *u)
{
    (void)c;
    assert(g_usb == NULL);
    *u = g_usb = obj_new(a, d);
    for (int i = 0; i < num_interfaces(); i++) {
        g_ifs[i] = obj_new(NULL, g_usb);
    }
    for (int i = 0; i < 8; i++) {
        g_pipes[i] = obj_new(NULL, g_usb);
        g_pipes[i]->in = i < 2;
        g_pipes[i]->ep = (i < 2) ? i : i - 2;
        g_pipes[i]->started = i >= 2; /* KMDF starts pipes without a reader at D0 */
    }
    return STATUS_SUCCESS;
}
void WdfUsbTargetDeviceGetDeviceDescriptor(WDFUSBDEVICE u, USB_DEVICE_DESCRIPTOR *d) { (void)u; d->idVendor = 0x0e8du; d->idProduct = 0x7961u; }
BYTE WdfUsbTargetDeviceGetNumInterfaces(WDFUSBDEVICE u) { (void)u; return (BYTE)num_interfaces(); }
WDFUSBINTERFACE WdfUsbTargetDeviceGetInterface(WDFUSBDEVICE u, BYTE index) { (void)u; assert(index < num_interfaces()); return g_ifs[index]; }
void WdfUsbInterfaceGetDescriptor(WDFUSBINTERFACE i, BYTE setting, USB_INTERFACE_DESCRIPTOR *d)
{
    static const USB_INTERFACE_DESCRIPTOR wifi = { 0u, 0xffu, 0xffu, 0xffu };
    static const USB_INTERFACE_DESCRIPTOR bluetooth = { 0u, 0xe0u, 0x01u, 0x01u };
    int n = 0;
    assert(setting == 0u);
    while (g_ifs[n] != i) {
        n++;
    }
    *d = (n == num_interfaces() - 1) ? wifi : bluetooth;
    d->bInterfaceNumber = (BYTE)n;
}
NTSTATUS WdfUsbTargetDeviceSelectConfig(WDFUSBDEVICE u, PWDF_OBJECT_ATTRIBUTES a, WDF_USB_DEVICE_SELECT_CONFIG_PARAMS *p)
{
    (void)u; (void)a;
    if (!p->Multiple && num_interfaces() != 1) {
        return STATUS_INVALID_DEVICE_REQUEST;
    }
    g_configured = true;
    return STATUS_SUCCESS;
}
BYTE WdfUsbInterfaceGetNumConfiguredPipes(WDFUSBINTERFACE i)
{
    assert(g_configured);
    return (i == g_ifs[num_interfaces() - 1]) ? 9 : 3;
}
WDFUSBPIPE WdfUsbInterfaceGetConfiguredPipe(WDFUSBINTERFACE i, BYTE n, WDF_USB_PIPE_INFORMATION *p)
{
    assert(i == g_ifs[num_interfaces() - 1]);
    p->PipeType = (n < 8) ? WdfUsbPipeTypeBulk : WdfUsbPipeTypeInterrupt; /* endpoint 0x86, not used */
    return g_pipes[(n < 8) ? n : 0];
}
void WdfUsbTargetPipeSetNoMaximumPacketSizeCheck(WDFUSBPIPE p) { (void)p; }
BOOLEAN WdfUsbTargetPipeIsInEndpoint(WDFUSBPIPE p) { return p->in; }
BOOLEAN WdfUsbTargetPipeIsOutEndpoint(WDFUSBPIPE p) { return !p->in; }
NTSTATUS WdfUsbTargetPipeConfigContinuousReader(WDFUSBPIPE p, WDF_USB_CONTINUOUS_READER_CONFIG *c) { p->reader = *c; return STATUS_SUCCESS; }
WDFIOTARGET WdfUsbTargetPipeGetIoTarget(WDFUSBPIPE p) { return p; }
NTSTATUS WdfIoTargetStart(WDFIOTARGET t) { t->started = true; return STATUS_SUCCESS; }

static void complete_tx(obj_t *r, NTSTATUS st)
{
    WDF_REQUEST_COMPLETION_PARAMS p = { { st } };
    r->sent = false;
    r->status = st;
    r->done(r, r->pipe, &p, r->done_ctx);
}
void WdfIoTargetStop(WDFIOTARGET t, int action)
{
    (void)action;
    passive();
    t->started = false;
    for (obj_t *o = g_objs; o != NULL; o = o->next) {
        if (o->sent && o->pipe == t) {
            complete_tx(o, STATUS_CANCELLED);
        }
    }
}
NTSTATUS WdfUsbTargetDeviceSendControlTransferSynchronously(WDFUSBDEVICE u, WDFREQUEST r, WDF_REQUEST_SEND_OPTIONS *o,
                                                            WDF_USB_CONTROL_SETUP_PACKET *s, WDF_MEMORY_DESCRIPTOR *m, ULONG *n)
{
    (void)u; (void)r;
    passive();
    assert(o->Timeout < 0);
    const uint32_t addr = ((uint32_t)s->Packet.wValue.Value << 16) | s->Packet.wIndex.Value;
    if (s->Packet.wLength == 0u) {
        assert(s->Packet.bRequest == MT_VEND_POWER_ON);
        *reg(MT_CONN_ON_MISC) |= MT_TOP_MISC2_FW_PWR_ON;
        return STATUS_SUCCESS;
    }
    if ((s->Packet.bm.Byte & 0x80u) != 0u) {
        mt_put_le32(m->Buffer, *reg(addr));
        *n = 4;
        return STATUS_SUCCESS;
    }
    const uint32_t v = mt_get_le32(m->Buffer);
    if (addr == MT_CBTOP_RGU_WF_SUBSYS_RST) {
        if ((*reg(addr) & MT_CBTOP_RGU_WF_SUBSYS_RST_WF_WHOLE_PATH) != 0u && (v & MT_CBTOP_RGU_WF_SUBSYS_RST_WF_WHOLE_PATH) == 0u) {
            *reg(MT_CONN_ON_MISC) = 0u; /* the firmware is gone */
            *reg(MT_UDMA_CONN_INFRA_STATUS) = MT_UDMA_CONN_WFSYS_INIT_DONE;
            FW.resets++;
            FW.hang = false;
        }
    }
    *reg(addr) = v;
    return STATUS_SUCCESS;
}
NTSTATUS WdfUsbTargetPipeWriteSynchronously(WDFUSBPIPE p, WDFREQUEST r, WDF_REQUEST_SEND_OPTIONS *o, WDF_MEMORY_DESCRIPTOR *m, ULONG *n)
{
    (void)r; (void)o;
    passive();
    if (!p->started) {
        return STATUS_INVALID_DEVICE_STATE;
    }
    *n = m->Length;
    usb_out(p->ep, m->Buffer, m->Length);
    return STATUS_SUCCESS;
}
NTSTATUS WdfRequestCreate(PWDF_OBJECT_ATTRIBUTES a, WDFIOTARGET t, WDFREQUEST *r) { (void)t; *r = obj_new(a, NULL); return STATUS_SUCCESS; }
NTSTATUS WdfRequestReuse(WDFREQUEST r, WDF_REQUEST_REUSE_PARAMS *p) { assert(!r->sent); r->status = p->Status; return STATUS_SUCCESS; }
NTSTATUS WdfUsbTargetPipeFormatRequestForWrite(WDFUSBPIPE p, WDFREQUEST r, WDFMEMORY m, WDFMEMORY_OFFSET *o)
{
    assert(o->BufferOffset == 0u && o->BufferLength <= m->len);
    r->pipe = p;
    r->mem = m;
    r->tx_len = o->BufferLength;
    return STATUS_SUCCESS;
}
void WdfRequestSetCompletionRoutine(WDFREQUEST r, EVT_WDF_REQUEST_COMPLETION_ROUTINE *f, WDFCONTEXT c) { r->done = f; r->done_ctx = c; }
BOOLEAN WdfRequestSend(WDFREQUEST r, WDFIOTARGET t, WDF_REQUEST_SEND_OPTIONS *o)
{
    (void)o;
    assert(!r->sent && g_spin == 0);
    if (!t->started) {
        r->status = STATUS_INVALID_DEVICE_STATE;
        return FALSE;
    }
    usb_out(t->ep, r->mem->data, r->tx_len);
    r->sent = true;
    if (!FW.hold_tx) {
        complete_tx(r, STATUS_SUCCESS);
    }
    return TRUE;
}
NTSTATUS WdfRequestGetStatus(WDFREQUEST r) { return r->status; }

/* ---- NetAdapterCx and WiFiCx ---- */
NTSTATUS NetDeviceInitConfig(PWDFDEVICE_INIT i) { (void)i; return STATUS_SUCCESS; }
NTSTATUS WifiDeviceInitConfig(PWDFDEVICE_INIT i) { (void)i; return STATUS_SUCCESS; }
NTSTATUS WifiDeviceInitialize(WDFDEVICE d, WIFI_DEVICE_CONFIG *c) { (void)d; g_wifi = *c; return STATUS_SUCCESS; }
ULONG WifiDeviceGetOsWdiVersion(WDFDEVICE d) { (void)d; passive(); return 0x0002000bu; } /* newer than the driver */
void NetAdapterInitSetDatapathCallbacks(NETADAPTER_INIT *i, NET_ADAPTER_DATAPATH_CALLBACKS *c) { (void)i; g_datapath = *c; }
NTSTATUS NetAdapterCreate(NETADAPTER_INIT *i, PWDF_OBJECT_ATTRIBUTES a, NETADAPTER *n) { (void)i; *n = g_adapter = obj_new(a, g_dev); return STATUS_SUCCESS; }
void NetAdapterSetPermanentLinkLayerAddress(NETADAPTER n, NET_ADAPTER_LINK_LAYER_ADDRESS *a) { (void)n; assert(memcmp(a->Address, g_sta_mac, 6u) == 0); }
void NetAdapterSetCurrentLinkLayerAddress(NETADAPTER n, NET_ADAPTER_LINK_LAYER_ADDRESS *a) { (void)n; memcpy(g_cur_mac, a->Address, 6u); }
void NetAdapterSetLinkLayerCapabilities(NETADAPTER n, NET_ADAPTER_LINK_LAYER_CAPABILITIES *c) { (void)n; assert(c->tx > 0u); }
void NetAdapterSetLinkLayerMtuSize(NETADAPTER n, ULONG mtu) { (void)n; assert(mtu == 1500u); }
void NetAdapterSetDataPathCapabilities(NETADAPTER n, NET_ADAPTER_TX_CAPABILITIES *t, NET_ADAPTER_RX_CAPABILITIES *r) { (void)n; assert(t->queues == 8u && r->queues == 1u); }
void NetAdapterSetLinkState(NETADAPTER n, NET_ADAPTER_LINK_STATE *s) { assert(n == g_adapter); passive(); g_connected = s->connected; }
static bool g_started;
static NET_ADAPTER_RECEIVE_FILTER_CAPABILITIES g_filter;
void NetAdapterSetReceiveFilterCapabilities(NETADAPTER n, NET_ADAPTER_RECEIVE_FILTER_CAPABILITIES *c) { (void)n; assert(!g_started); g_filter = *c; }
NTSTATUS NetAdapterStart(NETADAPTER n) { (void)n; passive(); assert(D->StateLock->held == 0); g_started = true; return STATUS_SUCCESS; }
int WifiAdapterInitGetType(NETADAPTER_INIT *i) { (void)i; return WIFI_ADAPTER_EXTENSIBLE_STATION; }
void WifiAdapterInitAddTxDemux(NETADAPTER_INIT *i, WIFI_ADAPTER_TX_DEMUX *d) { (void)i; (void)d; }
NTSTATUS WifiAdapterInitialize(NETADAPTER n) { (void)n; return STATUS_SUCCESS; }
UINT16 WifiAdapterGetPortId(NETADAPTER n) { (void)n; passive(); return 0; }
UINT8 WifiTxQueueGetDemuxWmmInfo(NETPACKETQUEUE q) { (void)q; return 0; }

static obj_t *queue_new(PWDF_OBJECT_ATTRIBUTES a, NET_PACKET_QUEUE_CONFIG *c, NETPACKETQUEUE *q)
{
    obj_t *o = obj_new(a, g_adapter);
    o->q = *c;
    for (int i = 0; i < 2; i++) {
        o->ring[i].ElementIndexMask = RING - 1u;
        o->coll.Rings[i] = &o->ring[i];
    }
    o->ring[0].Elements = o->pkts;
    o->ring[1].Elements = o->frags;
    *q = o;
    return o;
}
NTSTATUS NetTxQueueCreate(NETTXQUEUE_INIT *i, PWDF_OBJECT_ATTRIBUTES a, NET_PACKET_QUEUE_CONFIG *c, NETPACKETQUEUE *q) { (void)i; g_txq = queue_new(a, c, q); return STATUS_SUCCESS; }
NTSTATUS NetRxQueueCreate(NETRXQUEUE_INIT *i, PWDF_OBJECT_ATTRIBUTES a, NET_PACKET_QUEUE_CONFIG *c, NETPACKETQUEUE *q) { (void)i; g_rxq = queue_new(a, c, q); return STATUS_SUCCESS; }
void NetTxQueueGetExtension(NETPACKETQUEUE q, const NET_EXTENSION_QUERY *y, NET_EXTENSION *e) { e->Data = (y->Type == NetExtensionTypePacket) ? (void *)q->exempt : (void *)q->va; e->Enabled = TRUE; }
void NetRxQueueGetExtension(NETPACKETQUEUE q, const NET_EXTENSION_QUERY *y, NET_EXTENSION *e) { (void)y; e->Data = q->va; e->Enabled = TRUE; }
NET_RING_COLLECTION const *NetTxQueueGetRingCollection(NETPACKETQUEUE q) { return &q->coll; }
NET_RING_COLLECTION const *NetRxQueueGetRingCollection(NETPACKETQUEUE q) { return &q->coll; }
void NetTxQueueNotifyMoreCompletedPacketsAvailable(NETPACKETQUEUE q) { q->notified = true; }
void NetRxQueueNotifyMoreReceivedPacketsAvailable(NETPACKETQUEUE q) { q->notified = true; }

static WIFI_STATION_CAPABILITIES g_sta_caps;
NTSTATUS WifiDeviceSetDeviceCapabilities(WDFDEVICE d, WIFI_DEVICE_CAPABILITIES *c)
{
    (void)d;
    assert(strcmp((const char *)c->FirmwareVersion, "0001020304-20261216213000a") == 0 && c->NumRxStreams == 2u);
    return STATUS_SUCCESS;
}
NTSTATUS WifiDeviceSetBandCapabilities(WDFDEVICE d, WIFI_BAND_CAPABILITIES *c)
{
    (void)d;
    assert(c->NumBands == 2u);
    for (ULONG b = 0; b < c->NumBands; b++) {
        assert(c->BandInfoList[b].NumValidChannelTypes > 0u && c->BandInfoList[b].ChannelWidthList[0] == 20u);
    }
    return STATUS_SUCCESS;
}
NTSTATUS WifiDeviceSetPhyCapabilities(WDFDEVICE d, WIFI_PHY_CAPABILITIES *c) { (void)d; assert(c->NumPhyTypes >= 5u); return STATUS_SUCCESS; }
NTSTATUS WifiDeviceSetStationCapabilities(WDFDEVICE d, WIFI_STATION_CAPABILITIES *c) { (void)d; g_sta_caps = *c; return STATUS_SUCCESS; }

/* Messages from the driver, in order */
typedef struct { bool m3; uint16_t id; NTSTATUS status; uint32_t trans; uint8_t data[2048]; size_t len; } msg_t;
static msg_t g_msgs[256];
static int g_num_msgs;

void WifiDeviceReceiveIndication(WDFDEVICE d, UINT16 id, WDFMEMORY m)
{
    assert(d == g_dev && m->len >= 16u && g_num_msgs < 256 && g_spin == 0);
    msg_t *g = &g_msgs[g_num_msgs++];
    memset(g, 0, sizeof(*g));
    g->id = id;
    g->status = (NTSTATUS)mt_get_le32((const uint8_t *)m->data + 4u);
    g->trans = mt_get_le32((const uint8_t *)m->data + 8u);
    g->len = min(m->len, sizeof(g->data));
    memcpy(g->data, m->data, g->len);
}
UINT16 WifiRequestGetMessageId(WIFIREQUEST r) { return r->msg; }
PVOID WifiRequestGetInOutBuffer(WIFIREQUEST r, UINT *in_len, UINT *out_len)
{
    assert(!r->completed && in_len != NULL && out_len != NULL);
    *in_len = r->in_len;
    *out_len = r->out_cap;
    return r->buf;
}
void WifiRequestSetBytesNeeded(WIFIREQUEST r, UINT n) { r->needed = n; }
void WifiRequestComplete(WIFIREQUEST r, NTSTATUS s, UINT n)
{
    assert(!r->completed && n <= r->out_cap && g_num_msgs < 256);
    assert(!NT_SUCCESS(s) || n >= 16u);
    r->completed = true;
    r->status = s;
    r->written = n;
    msg_t *g = &g_msgs[g_num_msgs++];
    memset(g, 0, sizeof(*g));
    g->m3 = true;
    g->id = r->msg;
    g->status = s;
    g->trans = mt_get_le32(r->buf + 8u);
    g->len = min(n, sizeof(g->data));
    memcpy(g->data, r->buf, g->len);
}

/* ------------------------------------------------------------------ */
/* Access point                                                        */
/* ------------------------------------------------------------------ */

static struct {
    bool silent;
    bool refuse_assoc;
    bool eapol_at_once;
    int auths, assocs, reassocs, deauths, addba_req, addba_resp;
    bool deauth_protected;
    uint16_t addba_resp_status;
} AP;

static size_t put_ie(uint8_t *b, size_t pos, uint8_t id, const void *d, size_t len)
{
    b[pos] = id;
    b[pos + 1u] = (uint8_t)len;
    memcpy(b + pos + 2u, d, len);
    return pos + 2u + len;
}

static uint8_t g_akm = 2u; /* 2 = WPA2-PSK, 8 = SAE */

static size_t ap_beacon_body(uint8_t *b, uint8_t akm)
{
    memset(b, 0, 12u);
    mt_put_le16(b + 8u, 100u);
    mt_put_le16(b + 10u, 0x0011u);
    size_t pos = put_ie(b, 12u, 0u, "HomeWiFi", 8u);
    const uint8_t rates[8] = { 0x8cu, 0x12u, 0x98u, 0x24u, 0xb0u, 0x48u, 0x60u, 0x6cu };
    const uint8_t tim[4] = { 0u, 3u, 0u, 0u };
    pos = put_ie(b, pos, 1u, rates, 8u);
    pos = put_ie(b, pos, 5u, tim, 4u);
    uint8_t rsn[26] = { 1u, 0u, 0x00, 0x0f, 0xac, 4u, 1u, 0u, 0x00, 0x0f, 0xac, 4u, 1u, 0u, 0x00, 0x0f, 0xac, akm,
                        0u, 0u, 0u, 0u, 0x00, 0x0f, 0xac, 6u };
    mt_put_le16(rsn + 18u, (akm == 8u) ? 0x00c0u : 0x0080u);
    pos = put_ie(b, pos, 48u, rsn, sizeof(rsn));
    const uint8_t ht[26] = { 0xefu, 0x09u, 0x17u, 0xffu, 0xffu };
    const uint8_t hto[22] = { 36u, 0x05u };
    pos = put_ie(b, pos, 45u, ht, sizeof(ht));
    pos = put_ie(b, pos, 61u, hto, sizeof(hto));
    const uint8_t vht[12] = { 0xb2u, 0x79u, 0x8bu, 0x0fu, 0xfau, 0xffu, 0u, 0u, 0xfau, 0xffu, 0u, 0u };
    const uint8_t vhto[5] = { 1u, 42u, 0u, 0xfcu, 0xffu };
    pos = put_ie(b, pos, 191u, vht, sizeof(vht));
    pos = put_ie(b, pos, 192u, vhto, sizeof(vhto));
    const uint8_t wmm[24] = { 0x00, 0x50, 0xf2, 2u, 1u, 1u, 0u, 0u, 0x03u, 0xa4u, 0u, 0u, 0x27u, 0xa4u, 0u, 0u,
                              0x42u, 0x43u, 94u, 0u, 0x62u, 0x32u, 47u, 0u };
    return put_ie(b, pos, 221u, wmm, sizeof(wmm));
}

static void rx_mgmt(uint8_t stype, const uint8_t *from, const uint8_t *body, size_t len, bool decrypted)
{
    uint8_t b[2048];
    memset(b, 0, sizeof(b));
    const size_t total = 24u + 24u + len;
    mt_put_le32(b, (uint32_t)total | mt_field_prep(MT_RXD0_PKT_TYPE, MT_RX_PKT_NORMAL));
    mt_put_le32(b + 4u, decrypted ? mt_field_prep(MT_RXD1_NORMAL_SEC_MODE, 4u) : 0u);
    mt_put_le32(b + 12u, mt_field_prep(MT_RXD3_NORMAL_CH_FREQ, 36u));
    uint8_t *f = b + 24u;
    mt_put_le16(f, (uint16_t)(stype << 4u));
    if (stype == 8u) {
        memset(f + 4u, 0xff, 6u);
    } else {
        memcpy(f + 4u, g_cur_mac, 6u);
    }
    memcpy(f + 10u, from, 6u);
    memcpy(f + 16u, from, 6u);
    memcpy(f + 24u, body, len);
    pipe_in(MT_EP_IN_PKT_RX, b, total);
}

/* A data frame whose header the hardware has translated */
static void rx_data(uint16_t ethertype, uint16_t seq, uint64_t pn, bool decrypted, const char *text)
{
    uint8_t b[2048];
    memset(b, 0, sizeof(b));
    const size_t plen = 14u + 60u;
    const size_t total = 24u + 16u + 16u + plen;
    mt_put_le32(b, (uint32_t)total | mt_field_prep(MT_RXD0_PKT_TYPE, MT_RX_PKT_NORMAL));
    mt_put_le32(b + 4u, MT_RXD1_NORMAL_GROUP_4 | MT_RXD1_NORMAL_GROUP_1 | mt_field_prep(MT_RXD1_NORMAL_WLAN_IDX, 1u) |
                        (decrypted ? mt_field_prep(MT_RXD1_NORMAL_SEC_MODE, 4u) : 0u));
    mt_put_le32(b + 8u, MT_RXD2_NORMAL_HDR_TRANS);
    mt_put_le32(b + 12u, mt_field_prep(MT_RXD3_NORMAL_CH_FREQ, 36u));
    mt_put_le16(b + 24u, 0x0288u);            /* QoS data from the DS */
    mt_put_le16(b + 32u, (uint16_t)(seq << 4u));
    mt_put_le32(b + 40u, (uint32_t)pn);
    uint8_t *e = b + 56u;
    memcpy(e, g_cur_mac, 6u);
    memcpy(e + 6u, g_ap_mac, 6u);
    mt_put_be16(e + 12u, ethertype);
    (void)snprintf((char *)e + 14u, 60u, "%s", text);
    pipe_in(MT_EP_IN_PKT_RX, b, total);
}

/* A block-ack request, which starts with an 802.11 header of 16 bytes */
static void rx_bar(uint8_t tid, uint16_t ssn)
{
    uint8_t b[24u + 20u];
    memset(b, 0, sizeof(b));
    mt_put_le32(b, (uint32_t)sizeof(b) | mt_field_prep(MT_RXD0_PKT_TYPE, MT_RX_PKT_NORMAL));
    mt_put_le32(b + 12u, mt_field_prep(MT_RXD3_NORMAL_CH_FREQ, 36u));
    mt_put_le16(b + 24u, 0x0084u);
    memcpy(b + 28u, g_cur_mac, 6u);
    memcpy(b + 34u, g_ap_mac, 6u);
    mt_put_le16(b + 40u, (uint16_t)((uint32_t)tid << 12u));
    mt_put_le16(b + 42u, (uint16_t)(ssn << 4u));
    pipe_in(MT_EP_IN_PKT_RX, b, sizeof(b));
}

static void ap_rx(const uint8_t *f, size_t len, bool protect)
{
    const uint8_t stype = f[0] >> 4u;
    uint8_t r[256];
    memset(r, 0, sizeof(r));
    assert((f[0] & 0x0cu) == 0u && memcmp(f + 10u, g_cur_mac, 6u) == 0);
    const uint8_t *to = f + 4u;
    if (stype == 12u) {
        AP.deauths++;
        AP.deauth_protected = protect;
        return;
    }
    if (AP.silent) {
        return;
    }
    if (stype == 11u) {
        AP.auths++;
        if (mt_get_le16(f + 24u) == 3u) { /* SAE: echo the values */
            memcpy(r, f + 24u, len - 24u);
            mt_put_le16(r + 4u, 0u);
            rx_mgmt(11u, to, r, len - 24u, false);
        } else {
            mt_put_le16(r + 2u, 2u);
            rx_mgmt(11u, to, r, 6u, false);
        }
    } else if (stype == 0u || stype == 2u) {
        AP.assocs++;
        AP.reassocs += stype == 2u;
        mt_put_le16(r, 0x0011u);
        mt_put_le16(r + 2u, AP.refuse_assoc ? 17u : 0u);
        mt_put_le16(r + 4u, 0xc001u);
        rx_mgmt((uint8_t)(stype + 1u), to, r, 6u, false);
        if (AP.eapol_at_once) {
            rx_data(0x888eu, 0u, 0u, false, "M1");
        }
    } else if (stype == 13u && f[24] == 3u && f[25] == 0u) {
        AP.addba_req++;
        r[0] = 3u;
        r[1] = 1u;
        r[2] = f[26];
        mt_put_le16(r + 5u, mt_get_le16(f + 27u));
        rx_mgmt(13u, to, r, 9u, protect); /* unprotected would be ignored with MFP */
    } else if (stype == 13u && f[24] == 3u && f[25] == 1u) {
        AP.addba_resp++;
        AP.addba_resp_status = mt_get_le16(f + 27u);
    }
}

/* ------------------------------------------------------------------ */
/* Test helpers                                                        */
/* ------------------------------------------------------------------ */

static uint32_t g_trans = 100;

static obj_t *send_cmd(uint16_t id, const uint8_t *tlvs, size_t len)
{
    obj_t *r = obj_new(NULL, NULL);
    r->msg = id;
    mt_put_le32(r->buf + 8u, ++g_trans);
    if (len > 0u) {
        memcpy(r->buf + 16u, tlvs, len);
    }
    r->in_len = (uint32_t)(16u + len);
    r->out_cap = sizeof(r->buf);
    g_wifi.send(g_dev, r);
    return r;
}

static NTSTATUS command(uint16_t id, const uint8_t *tlvs, size_t len)
{
    obj_t *r = send_cmd(id, tlvs, len);
    run(0);
    assert(r->completed);
    const NTSTATUS st = r->status;
    WdfObjectDelete(r);
    return st;
}

/* Index of the n-th command (from 0) with this ID, or -1 */
static int find_cmd(bool uni, uint8_t cid, int n)
{
    for (int i = 0; i < g_num_cmds; i++) {
        if (g_cmds[i].uni == uni && g_cmds[i].cid == cid && n-- == 0) {
            return i;
        }
    }
    return -1;
}

static int find_ext_cmd(uint8_t ext)
{
    for (int i = 0; i < g_num_cmds; i++) {
        if (!g_cmds[i].uni && !g_cmds[i].ce && g_cmds[i].ext == ext) {
            return i;
        }
    }
    return -1;
}

static void clear_logs(void) { g_num_msgs = 0; g_num_cmds = 0; g_num_tx = 0; memset(&AP, 0, sizeof(AP)); }

static int find_msg(bool m3, uint16_t id)
{
    for (int i = 0; i < g_num_msgs; i++) {
        if (g_msgs[i].m3 == m3 && g_msgs[i].id == id) {
            return i;
        }
    }
    return -1;
}

static int count_cmd(bool uni, uint8_t cid)
{
    int n = 0;
    for (int i = 0; i < g_num_cmds; i++) {
        n += g_cmds[i].uni == uni && g_cmds[i].cid == cid;
    }
    return n;
}

/* Exactly one M4, after its M3, with the same transaction ID */
static NTSTATUS task_result(uint16_t cmd, uint16_t complete)
{
    const int m3 = find_msg(true, cmd);
    const int m4 = find_msg(false, complete);
    assert(m3 >= 0 && m4 > m3 && g_msgs[m3].trans == g_msgs[m4].trans && g_msgs[m4].trans != 0u);
    for (int i = m4 + 1; i < g_num_msgs; i++) {
        assert(g_msgs[i].m3 || g_msgs[i].id != complete);
    }
    return g_msgs[m4].status;
}

static size_t scan_tlvs(uint8_t *b, size_t cap)
{
    mt_wdi_tlv_writer_t w;
    const uint8_t mode[10] = { 0u, 1u };
    mt_wdi_tlv_writer_init(&w, b, cap);
    assert(mt_wdi_tlv_put(&w, MT_WDI_TLV_SCAN_MODE, mode, sizeof(mode)) == MT_OK);
    assert(mt_wdi_tlv_put(&w, MT_WDI_TLV_SSID, NULL, 0u) == MT_OK);
    return w.pos;
}

static void add_candidate(mt_wdi_tlv_writer_t *w, const uint8_t *bssid)
{
    uint8_t beacon[512];
    uint8_t info[8];
    size_t c = 0u;
    const size_t blen = ap_beacon_body(beacon, g_akm);
    assert(mt_wdi_tlv_begin_container(w, MT_WDI_TLV_CONNECT_BSS_ENTRY, &c) == MT_OK);
    assert(mt_wdi_tlv_put(w, MT_WDI_TLV_BSSID, bssid, 6u) == MT_OK);
    assert(mt_wdi_tlv_put(w, MT_WDI_TLV_BEACON_FRAME, beacon, (uint16_t)blen) == MT_OK);
    mt_put_le32(info, (uint32_t)-50);
    mt_put_le32(info + 4u, 90u);
    assert(mt_wdi_tlv_put(w, MT_WDI_TLV_BSS_ENTRY_SIGNAL_INFO, info, 8u) == MT_OK);
    mt_put_le32(info, 36u);
    mt_put_le32(info + 4u, MT_WDI_BAND_ID_5000);
    assert(mt_wdi_tlv_put(w, MT_WDI_TLV_BSS_ENTRY_CHANNEL_INFO, info, 8u) == MT_OK);
    assert(mt_wdi_tlv_end_container(w, c) == MT_OK);
}

static size_t connect_tlvs(uint8_t *b, size_t cap, uint32_t auth, const uint8_t *bssid1, const uint8_t *bssid2)
{
    mt_wdi_tlv_writer_t w;
    size_t c = 0u;
    const uint8_t settings[12] = { 0u, 0u, 1u, 1u };
    mt_wdi_tlv_writer_init(&w, b, cap);
    assert(mt_wdi_tlv_begin_container(&w, MT_WDI_TLV_CONNECT_PARAMETERS, &c) == MT_OK);
    assert(mt_wdi_tlv_put(&w, MT_WDI_TLV_CONNECTION_SETTINGS, settings, sizeof(settings)) == MT_OK);
    assert(mt_wdi_tlv_put(&w, MT_WDI_TLV_SSID, (const uint8_t *)"HomeWiFi", 8u) == MT_OK);
    assert(mt_wdi_tlv_put_u32(&w, MT_WDI_TLV_AUTH_ALGO_LIST, auth) == MT_OK);
    assert(mt_wdi_tlv_put_u32(&w, MT_WDI_TLV_MULTICAST_CIPHER_ALGO_LIST, MT_DOT11_CIPHER_CCMP) == MT_OK);
    assert(mt_wdi_tlv_put_u32(&w, MT_WDI_TLV_UNICAST_CIPHER_ALGO_LIST, MT_DOT11_CIPHER_CCMP) == MT_OK);
    assert(mt_wdi_tlv_end_container(&w, c) == MT_OK);
    add_candidate(&w, bssid1);
    if (bssid2 != NULL) {
        add_candidate(&w, bssid2);
    }
    return w.pos;
}

static void add_key(mt_wdi_tlv_writer_t *w, uint32_t type, uint32_t id)
{
    uint8_t info[13] = { 0u };
    uint8_t key[16];
    size_t c = 0u;
    memset(key, (int)(0xa0u + type), sizeof(key));
    mt_put_le32(info, (type == MT_KEY_IGTK) ? MT_DOT11_CIPHER_BIP : MT_DOT11_CIPHER_CCMP);
    mt_put_le32(info + 9u, type);
    assert(mt_wdi_tlv_begin_container(w, MT_WDI_TLV_SET_CIPHER_KEY_INFO, &c) == MT_OK);
    if (type == MT_KEY_PAIRWISE) {
        assert(mt_wdi_tlv_put(w, MT_WDI_TLV_PEER_MAC_ADDRESS, g_ap_mac, 6u) == MT_OK);
    }
    assert(mt_wdi_tlv_put_u32(w, MT_WDI_TLV_CIPHER_KEY_ID, id) == MT_OK);
    assert(mt_wdi_tlv_put(w, MT_WDI_TLV_CIPHER_KEY_TYPE_INFO, info, sizeof(info)) == MT_OK);
    assert(mt_wdi_tlv_put(w, (type == MT_KEY_IGTK) ? MT_WDI_TLV_CIPHER_KEY_BIP_KEY : MT_WDI_TLV_CIPHER_KEY_CCMP_KEY,
                          key, sizeof(key)) == MT_OK);
    assert(mt_wdi_tlv_end_container(w, c) == MT_OK);
}

static void install_keys(void)
{
    uint8_t b[512];
    mt_wdi_tlv_writer_t w;
    mt_wdi_tlv_writer_init(&w, b, sizeof(b));
    add_key(&w, MT_KEY_IGTK, 4u);   /* on purpose before the group key it depends on */
    add_key(&w, MT_KEY_PAIRWISE, 0u);
    add_key(&w, MT_KEY_GROUP, 1u);
    assert(command(MT_WDI_MSG_SET_ADD_CIPHER_KEYS, b, w.pos) == STATUS_SUCCESS);
}

static uint8_t g_rx_bufs[RING][1532];
static char g_rx_text[RING][64];
static int g_num_rx;

/* The network stack: give empty buffers, take frames, as long as the driver has some. */
static void poll_rx(void)
{
    obj_t *q = g_rxq;
    do {
        q->notified = false;
        while (NetRingIncrementIndex(&q->ring[0], q->ring[0].EndIndex) != q->ring[0].BeginIndex) {
            const UINT32 i = q->ring[0].EndIndex;
            assert(i == q->ring[1].EndIndex);
            memset(&q->pkts[i], 0, sizeof(q->pkts[i]));
            q->frags[i] = (NET_FRAGMENT){ 0u, 0u, sizeof(g_rx_bufs[i]) };
            q->va[i].VirtualAddress = g_rx_bufs[i];
            q->ring[0].EndIndex = q->ring[1].EndIndex = NetRingIncrementIndex(&q->ring[0], i);
        }
        const UINT32 first = q->ring[0].BeginIndex;
        q->q.EvtAdvance(q);
        for (UINT32 i = first; i != q->ring[0].BeginIndex; i = NetRingIncrementIndex(&q->ring[0], i)) {
            /* An 802.11 data frame from the access point, without QoS and unencrypted */
            const uint8_t *f = g_rx_bufs[i];
            assert(q->pkts[i].FragmentCount == 1u && q->frags[i].ValidLength >= 32u && g_num_rx < (int)RING);
            assert(mt_get_le16(f) == 0x0208u && memcmp(f + 4u, g_cur_mac, 6u) == 0 && memcmp(f + 10u, D->Sta->Mlme.bssid, 6u) == 0);
            assert(memcmp(f + 16u, g_ap_mac, 6u) == 0 && memcmp(f + 24u, "\xaa\xaa\x03\0\0\0", 6u) == 0);
            (void)snprintf(g_rx_text[g_num_rx++], 64u, "%s", (const char *)f + 32u);
        }
        q->q.EvtSetNotificationEnabled(q, TRUE);
    } while (q->notified);
}

static void expect_rx(const char *a, const char *b, const char *c)
{
    const char *want[3] = { a, b, c };
    int n = 0;
    poll_rx();
    for (int i = 0; i < 3 && want[i] != NULL; i++) {
        assert(n < g_num_rx && strcmp(g_rx_text[n], want[i]) == 0);
        n++;
    }
    assert(g_num_rx == n);
    g_num_rx = 0;
}

static uint8_t g_tx_bufs[RING][1514 + 18];

/* `len` is the length as an Ethernet frame; Windows sends it with an 802.11 header. */
static void queue_tx(uint16_t ethertype, size_t len, uint8_t exemption)
{
    obj_t *q = g_txq;
    const UINT32 i = q->ring[0].EndIndex;
    assert(i == q->ring[1].EndIndex && NetRingIncrementIndex(&q->ring[0], i) != q->ring[0].BeginIndex);
    uint8_t *e = g_tx_bufs[i];
    len += 18u;
    memset(e, 0x5a, len);
    memset(e, 0, 32u);
    mt_put_le16(e, 0x0108u);
    memcpy(e + 4u, D->Sta->Mlme.bssid, 6u);
    memcpy(e + 10u, g_cur_mac, 6u);
    memcpy(e + 16u, g_ap_mac, 6u);
    memcpy(e + 24u, "\xaa\xaa\x03\0\0\0", 6u);
    mt_put_be16(e + 30u, ethertype);
    q->pkts[i] = (NET_PACKET){ .FragmentIndex = i, .FragmentCount = 1 };
    q->frags[i] = (NET_FRAGMENT){ len, 0u, len };
    q->va[i].VirtualAddress = e;
    q->exempt[i].ExemptionAction = exemption;
    q->ring[0].EndIndex = q->ring[1].EndIndex = NetRingIncrementIndex(&q->ring[0], i);
}
static UINT32 tx_pending(void) { return (g_txq->ring[0].EndIndex - g_txq->ring[0].BeginIndex) & (RING - 1u); }
static void poll_tx(void)
{
    do {
        g_txq->notified = false;
        g_txq->q.EvtAdvance(g_txq);
        assert(g_txq->ring[0].BeginIndex == g_txq->ring[1].BeginIndex);
        g_txq->q.EvtSetNotificationEnabled(g_txq, TRUE);
    } while (g_txq->notified);
}

/* Windows starts the queues after it has created them, and after every pause. */
static void start_queues(void)
{
    g_rxq->q.EvtStart(g_rxq);
    g_txq->q.EvtStart(g_txq);
}

static void pause_queues(void)
{
    obj_t *all[2] = { g_txq, g_rxq };
    for (int k = 0; k < 2; k++) {
        all[k]->q.EvtCancel(all[k]);
        assert(all[k]->ring[0].BeginIndex == all[k]->ring[0].EndIndex && all[k]->ring[1].BeginIndex == all[k]->ring[1].EndIndex);
    }
}

static void connect_wpa2(void)
{
    uint8_t b[2048];
    g_akm = 2u;
    clear_logs();
    AP.eapol_at_once = true;
    const size_t n = connect_tlvs(b, sizeof(b), MT_DOT11_AUTH_RSNA_PSK, g_ap_mac, NULL);
    assert(command(MT_WDI_MSG_CONNECT, b, n) == STATUS_SUCCESS);
    run(0);
    assert(task_result(MT_WDI_MSG_CONNECT, MT_WDI_IND_CONNECT_COMPLETE) == STATUS_SUCCESS);
}

/* ------------------------------------------------------------------ */
/* Scenarios                                                           */
/* ------------------------------------------------------------------ */

static void start_driver(void)
{
    build_firmware();
    FW.scan_finds_ap = true;
    assert(DriverEntry(NULL, NULL) == STATUS_SUCCESS);
    assert(Mt7921uEvtDriverDeviceAdd(NULL, NULL) == STATUS_SUCCESS);
    D = Mt7921uGetDeviceContext(g_dev);
    assert(D->CountryCode[0] == 'C' && D->CountryCode[1] == 'H');

    /* Without firmware files the start fails cleanly and can be repeated. */
    g_fw_files_missing = true;
    assert(!NT_SUCCESS(g_pnp.EvtDevicePrepareHardware(g_dev, NULL, NULL)));
    assert(strncmp(g_last_error, "Cannot start the adapter: 0x", 28u) == 0); /* what a user finds in the log */
    run(0);
    g_fw_files_missing = false;

    assert(g_pnp.EvtDevicePrepareHardware(g_dev, NULL, NULL) == STATUS_SUCCESS);
    assert(command(MT_WDI_MSG_GET_STATISTICS, NULL, 0u) == STATUS_SUCCESS); /* WiFiCx does not wait for D0 */
    assert(g_pnp.EvtDeviceD0Entry(g_dev, WdfPowerDeviceD3Final) == STATUS_SUCCESS);
    run(0);
    assert(g_wifi.version == WDI_VERSION_1_1_10 && g_wifi.direct(g_dev, NULL) == STATUS_NOT_SUPPORTED);
    assert(FW.power_last == 1); /* one complete table of transmit power limits */

    /* Settings as text: the temperature limit first, no deep sleep last */
    const int temp = find_cmd(false, MT_MCU_CE_CMD_CHIP_CONFIG, 0);
    const int sleep = find_cmd(false, MT_MCU_CE_CMD_CHIP_CONFIG, 1);
    assert(temp > find_cmd(false, MT_MCU_CE_CMD_GET_NIC_CAPAB, 0) && temp < find_ext_cmd(MT_MCU_EXT_CMD_EFUSE_BUFFER_MODE));
    assert(strcmp((const char *)g_cmds[temp].body + 8u, "DowngradeTxStreamTemp 105 115") == 0);
    assert(strcmp((const char *)g_cmds[sleep].body + 8u, "KeepFullPwr 1") == 0);
    assert(sleep > find_cmd(true, MT_MCU_UNI_CMD_BSS_INFO_UPDATE, 0));

    /* MAC defaults of both bands. The other bits of these registers were 0 before. */
    for (uint32_t band = 0; band < 2u; band++) {
        const uint32_t up = band * 0x10000u;
        assert(*reg(0x820e40f4u + up) == 0x0006003fu && *reg(0x820ed004u + up) == 0x300u);
        assert(*reg(0x820e53c4u + up) == 0x40000000u && *reg(0x820e5380u + up) == 0x40000000u);
        assert(*reg(0x820e7000u + up) == 1536u << 3 && *reg(0x820e9008u + up) == 0x03000000u);
    }
    assert(FW.boots == 1 && FW.fwdl_bytes == 32u + 64u + 48u && D->InD0);
    assert(g_sta_caps.NumSupportedUnicastAlgorithms == 5u && g_sta_caps.MFPCapable);

    assert(g_wifi.create(g_dev, NULL) == STATUS_SUCCESS);
    assert(g_started && memcmp(g_cur_mac, g_sta_mac, 6u) == 0);
    assert(g_datapath.Rx(g_adapter, NULL) == STATUS_SUCCESS);
    assert(g_datapath.Tx(g_adapter, NULL) == STATUS_SUCCESS);
    start_queues();

    /* The network stack says what it wants to receive */
    struct { ULONG flags; SIZE_T count; NET_ADAPTER_LINK_LAYER_ADDRESS list[40]; } f = { 0x0bu, 1u, { { 6u, { 1u, 0u, 0x5eu, 0u, 0u, 1u } } } };
    assert(g_filter.SupportedPacketFilters == 0x0fu && g_filter.MaximumMulticastAddresses == 32u);
    g_num_cmds = 0;
    g_filter.Evt(g_adapter, (NETRECEIVEFILTER)(void *)&f);
    run(0);
    assert(count_cmd(false, MT_MCU_CE_CMD_SET_RX_FILTER) == 1 && D->PacketFilterMask == 0x0bu && D->MulticastList.count == 1u);
}

static void test_scan(void)
{
    uint8_t b[256];
    const size_t n = scan_tlvs(b, sizeof(b));

    clear_logs();
    assert(command(MT_WDI_MSG_SCAN, b, n) == STATUS_SUCCESS);
    assert(task_result(MT_WDI_MSG_SCAN, MT_WDI_IND_SCAN_COMPLETE) == STATUS_SUCCESS);
    const int list = find_msg(false, MT_WDI_IND_BSS_ENTRY_LIST);
    assert(list > 0 && list < find_msg(false, MT_WDI_IND_SCAN_COMPLETE) && g_msgs[list].trans == 0u);
    assert(D->Sta->BssCache.count == 2u && !D->Sta->ScanTask.Active);

    /* The firmware never finishes: the watchdog cancels it and still reports what was found. */
    clear_logs();
    FW.no_scan_done = true;
    assert(command(MT_WDI_MSG_SCAN, b, n) == STATUS_SUCCESS);
    assert(find_msg(false, MT_WDI_IND_SCAN_COMPLETE) < 0);
    assert(command(MT_WDI_MSG_SCAN, b, n) == STATUS_DEVICE_BUSY); /* one at a time */
    g_num_msgs = 1;                                               /* forget the refused one */
    run(MT7921U_SCAN_TIMEOUT_MS + 200u);
    assert(task_result(MT_WDI_MSG_SCAN, MT_WDI_IND_SCAN_COMPLETE) == STATUS_SUCCESS);
    assert(count_cmd(false, MT_MCU_CE_CMD_CANCEL_HW_SCAN & 0xffu) == 1);
    assert(D->TickTimer->due == 0u); /* no timer without a reason */

    /* Aborted by the OS */
    clear_logs();
    assert(command(MT_WDI_MSG_SCAN, b, n) == STATUS_SUCCESS);
    uint8_t cancel[4u + 10u];
    mt_put_le16(cancel, MT_WDI_TLV_CANCEL_PARAMETERS);
    mt_put_le16(cancel + 2u, 10u);
    mt_put_le32(cancel + 4u, MT_WDI_MSG_SCAN);
    mt_put_le32(cancel + 8u, g_trans);
    mt_put_le16(cancel + 12u, 0u);
    assert(command(MT_WDI_MSG_ABORT_TASK, cancel, sizeof(cancel)) == STATUS_SUCCESS);
    assert(task_result(MT_WDI_MSG_SCAN, MT_WDI_IND_SCAN_COMPLETE) == STATUS_CANCELLED);
    assert(find_msg(true, MT_WDI_MSG_ABORT_TASK) < find_msg(false, MT_WDI_IND_SCAN_COMPLETE));
    FW.no_scan_done = false;

    /* A late "done" of the cancelled scan must not end the next one. */
    clear_logs();
    FW.no_scan_done = true;
    const uint8_t old = D->Sta->ScanSeqNum;
    assert(command(MT_WDI_MSG_SCAN, b, n) == STATUS_SUCCESS);
    uint8_t done[12] = { old };
    mcu_event(MT_MCU_EVENT_SCAN_DONE, 0u, 0u, done, sizeof(done), false);
    run(0);
    assert(D->Sta->ScanTask.Active);
    done[0] = D->Sta->ScanSeqNum;
    mcu_event(MT_MCU_EVENT_SCAN_DONE, 0u, 0u, done, sizeof(done), false);
    run(0);
    assert(task_result(MT_WDI_MSG_SCAN, MT_WDI_IND_SCAN_COMPLETE) == STATUS_SUCCESS);
    FW.no_scan_done = false;

    /* The network entry comes after its interface and goes before it. */
    g_num_cmds = 0;
    assert(Mt7921uSetDevInfo(D, FALSE) == STATUS_SUCCESS && Mt7921uSetDevInfo(D, TRUE) == STATUS_SUCCESS && g_num_cmds == 4);
    assert(g_cmds[0].cid == MT_MCU_UNI_CMD_BSS_INFO_UPDATE && g_cmds[0].body[8] == 0u);
    assert(g_cmds[1].cid == MT_MCU_UNI_CMD_DEV_INFO_UPDATE && g_cmds[2].cid == MT_MCU_UNI_CMD_DEV_INFO_UPDATE);
    assert(g_cmds[3].cid == MT_MCU_UNI_CMD_BSS_INFO_UPDATE && g_cmds[3].body[8] == 1u);

    /* Responses of other commands do not confuse the sender. */
    FW.stale_first = true;
    assert(Mt7921uSetDevInfo(D, TRUE) == STATUS_SUCCESS);
    FW.stale_first = false;
    FW.reject_uni = MT_MCU_UNI_CMD_DEV_INFO_UPDATE;
    assert(Mt7921uSetDevInfo(D, TRUE) == STATUS_IO_DEVICE_ERROR);
    FW.reject_uni = 0;
}

static void test_wpa2_session(void)
{
    /* Connect. The AP sends the first handshake message right behind the association response. */
    connect_wpa2();
    const int res = find_msg(false, MT_WDI_IND_ASSOCIATION_RESULT);
    const int link = find_msg(false, MT_WDI_IND_LINK_STATE_CHANGE);
    assert(res > 0 && res < find_msg(false, MT_WDI_IND_CONNECT_COMPLETE) && link > res && g_connected);
    assert(AP.auths == 1 && AP.assocs == 1 && AP.addba_req == 0);
    assert(g_cmds[find_ext_cmd(MT_MCU_EXT_CMD_CHANNEL_SWITCH)].body[5] == MT_CH_SWITCH_NORMAL);
    assert(*reg(MT_TMAC_CDTR(0)) == 0x003000e7u && *reg(MT_TMAC_ODTR(0)) == 0x001c003cu);
    assert(*reg(MT_TMAC_ICR0(0)) == ((9u << 24) | (16u << 16) | (2u << 10) | 360u)); /* 5 GHz */
    assert(*reg(MT_AGG_ACR0(0)) == 0x49u && *reg(MT_ARB_SCR(0)) == 0u);              /* transmitting again */
    Mt7921uSetTiming(D, TRUE, FALSE);                                                /* an old 2.4 GHz network */
    assert(*reg(MT_TMAC_ICR0(0)) == ((20u << 24) | (10u << 16) | (2u << 10) | 360u) && *reg(MT_AGG_ACR0(0)) == 0x03u);
    expect_rx("M1", NULL, NULL);

    /* Before the key exchange is over, only EAPOL may leave. */
    g_num_tx = 0;
    queue_tx(0x0800u, 100u, DOT11_EXEMPT_NO_EXEMPTION);
    queue_tx(0x888eu, 113u, 2u);
    poll_tx();
    assert(tx_pending() == 0u && g_num_tx == 1 && !g_tx[0].protect && g_tx[0].wcid == MT_MLME_PEER_WCID);
    /* It leaves as an 802.11 frame, so that it can have a fixed, slow rate: 26 + 8 bytes instead of 14 */
    assert(g_tx[0].is_80211 && g_tx[0].len == 113u + 20u && g_tx[0].ep == MT_EP_OUT_AC_VO);
    assert(mt_get_le16(g_tx[0].data) == 0x0188u && memcmp(g_tx[0].data + 4u, g_ap_mac, 6u) == 0);
    assert(mt_get_be16(g_tx[0].data + 32u) == 0x888eu && g_tx[0].data[34] == 0x5au && g_tx[0].data[132] == 0x5au);

    /* Keys: encryption on, TX aggregation negotiated */
    g_num_cmds = 0;
    install_keys();
    run(0);
    assert(AP.addba_req == 1 && D->Sta->Mlme.tx_ba_mask == 1u && D->TxProtect);
    g_num_tx = 0;
    queue_tx(0x0800u, 1514u, DOT11_EXEMPT_NO_EXEMPTION);
    queue_tx(0x0800u, 200u, DOT11_EXEMPT_ALWAYS);
    poll_tx();
    assert(g_num_tx == 2 && g_tx[0].protect && g_tx[0].len == 1514u && !g_tx[1].protect);
    /* Everything else leaves as an Ethernet frame */
    assert(!g_tx[0].is_80211 && memcmp(g_tx[0].data, g_ap_mac, 6u) == 0 && memcmp(g_tx[0].data + 6u, g_cur_mac, 6u) == 0);
    assert(mt_get_be16(g_tx[0].data + 12u) == 0x0800u && g_tx[0].data[14] == 0x5au && g_tx[0].data[1513] == 0x5au);

    /* Receive: plaintext and replays are dropped */
    rx_data(0x0800u, 10u, 1u, true, "one");
    rx_data(0x0800u, 11u, 0u, false, "injected");
    rx_data(0x0800u, 12u, 2u, true, "two");
    rx_data(0x0800u, 13u, 2u, true, "replayed");
    expect_rx("one", "two", NULL);

    /* RX block ack: the AP asks, frames arrive out of order, one gets lost */
    uint8_t addba[9] = { 3u, 0u, 7u };
    mt_put_le16(addba + 3u, (uint16_t)(2u | (0u << 2u) | (64u << 6u)));
    mt_put_le16(addba + 7u, (uint16_t)(20u << 4u));
    rx_mgmt(13u, g_ap_mac, addba, sizeof(addba), false); /* forged: the session protects these */
    run(0);
    assert(AP.addba_resp == 0);
    rx_mgmt(13u, g_ap_mac, addba, sizeof(addba), true);
    run(0);
    assert(AP.addba_resp == 1 && AP.addba_resp_status == 0u);
    rx_data(0x0800u, 21u, 12u, true, "b");
    expect_rx(NULL, NULL, NULL);
    rx_data(0x0800u, 20u, 11u, true, "a");
    expect_rx("a", "b", NULL);
    rx_data(0x0800u, 23u, 14u, true, "d"); /* 22 never comes */
    expect_rx(NULL, NULL, NULL);
    run(MT_RX_REORDER_TIMEOUT_MS + 2u * MT7921U_TICK_MS);
    expect_rx("d", NULL, NULL);
    assert(D->TickTimer->due == 0u);

    /* The AP gives up on 24 and says so: 25 does not have to wait for the timeout */
    rx_data(0x0800u, 25u, 16u, true, "f");
    expect_rx(NULL, NULL, NULL);
    rx_bar(0u, 25u);
    expect_rx("f", NULL, NULL);

    /* Windows pauses the adapter and starts it again, e.g. when a protocol is bound */
    pause_queues();
    rx_data(0x0800u, 26u, 17u, true, "g");
    start_queues();
    expect_rx("g", NULL, NULL);
    g_rxq->notified = false;
    rx_data(0x0800u, 27u, 18u, true, "h");
    assert(g_rxq->notified); /* a sleeping queue gets woken */
    expect_rx("h", NULL, NULL);

    /* Back-pressure, also after the restart: packets wait in the ring until transfers complete */
    FW.hold_tx = true;
    g_num_tx = 0;
    for (int i = 0; i < 200; i++) {
        queue_tx(0x0800u, 300u, DOT11_EXEMPT_NO_EXEMPTION);
    }
    poll_tx();
    assert(g_num_tx == MT7921U_TX_ENTRIES && tx_pending() == 200u - MT7921U_TX_ENTRIES && !g_txq->notified);
    FW.hold_tx = false;
    for (obj_t *o = g_objs; o != NULL; o = o->next) {
        if (o->sent) {
            complete_tx(o, STATUS_SUCCESS);
        }
    }
    assert(g_txq->notified);
    poll_tx();
    assert(g_num_tx == 200 && tx_pending() == 0u && D->TxFreeCount == MT7921U_TX_ENTRIES);

    /* Windows removes a key: nothing is sent any more, but the chip keeps it until the next one. */
    uint8_t del[64];
    mt_wdi_tlv_writer_t w;
    mt_wdi_tlv_writer_init(&w, del, sizeof(del));
    uint8_t info[13] = { 0u };
    size_t c = 0u;
    mt_put_le32(info, MT_DOT11_CIPHER_CCMP);
    mt_put_le32(info + 9u, MT_KEY_PAIRWISE);
    assert(mt_wdi_tlv_begin_container(&w, MT_WDI_TLV_DELETE_CIPHER_KEY_INFO, &c) == MT_OK);
    assert(mt_wdi_tlv_put(&w, MT_WDI_TLV_CIPHER_KEY_TYPE_INFO, info, sizeof(info)) == MT_OK);
    assert(mt_wdi_tlv_end_container(&w, c) == MT_OK);
    g_num_cmds = g_num_tx = 0;
    assert(command(MT_WDI_MSG_SET_DELETE_CIPHER_KEYS, del, w.pos) == STATUS_SUCCESS);
    queue_tx(0x0800u, 100u, DOT11_EXEMPT_NO_EXEMPTION);
    poll_tx();
    assert(count_cmd(true, MT_MCU_UNI_CMD_STA_REC_UPDATE) == 0 && g_num_tx == 0 && tx_pending() == 0u);

    /* Properties */
    assert(command(MT_WDI_MSG_GET_STATISTICS, NULL, 0u) == STATUS_SUCCESS);
    assert(command(MT_WDI_MSG_GET_BSS_ENTRY_LIST, NULL, 0u) == STATUS_SUCCESS);
    assert(command(999u, NULL, 0u) == STATUS_NOT_SUPPORTED);

    /* The AP disappears */
    clear_logs();
    mcu_event(MT_MCU_EVENT_BSS_BEACON_LOSS, 0u, 0u, (const uint8_t *)"\0\0\0\0", 4u, false);
    run(0);
    assert(find_msg(false, MT_WDI_IND_DISASSOCIATION) >= 0 && !g_connected && !D->Sta->LinkUp && !D->TxLinkUp);
    queue_tx(0x0800u, 100u, DOT11_EXEMPT_NO_EXEMPTION);
    poll_tx();
    assert(tx_pending() == 0u && g_num_tx == 0);
    rx_data(0x0800u, 30u, 30u, true, "late");
    expect_rx(NULL, NULL, NULL);
}

static void test_disconnect_and_failures(void)
{
    uint8_t b[2048];
    uint8_t disc[12];

    /* The OS disconnects */
    connect_wpa2();
    expect_rx("M1", NULL, NULL);
    install_keys();
    clear_logs();
    mt_put_le16(disc, MT_WDI_TLV_DISCONNECT_PARAMETERS);
    mt_put_le16(disc + 2u, 8u);
    memcpy(disc + 4u, g_ap_mac, 6u);
    mt_put_le16(disc + 10u, 3u);
    assert(command(MT_WDI_MSG_DISCONNECT, disc, sizeof(disc)) == STATUS_SUCCESS);
    assert(task_result(MT_WDI_MSG_DISCONNECT, MT_WDI_IND_DISCONNECT_COMPLETE) == STATUS_SUCCESS);
    assert(AP.deauths == 1 && AP.deauth_protected && !g_connected);
    assert(find_msg(false, MT_WDI_IND_DISASSOCIATION) < find_msg(false, MT_WDI_IND_DISCONNECT_COMPLETE));

    /* Two candidates that never answer: one result each, then the task fails */
    clear_logs();
    AP.silent = true;
    size_t n = connect_tlvs(b, sizeof(b), MT_DOT11_AUTH_RSNA_PSK, g_ap_mac, g_ap2_mac);
    assert(command(MT_WDI_MSG_CONNECT, b, n) == STATUS_SUCCESS);
    run(5000u);
    assert(!NT_SUCCESS(task_result(MT_WDI_MSG_CONNECT, MT_WDI_IND_CONNECT_COMPLETE)));
    int results = 0;
    for (int i = 0; i < g_num_msgs; i++) {
        results += !g_msgs[i].m3 && g_msgs[i].id == MT_WDI_IND_ASSOCIATION_RESULT;
    }
    assert(results == 2 && !g_connected && D->TickTimer->due == 0u && !D->Sta->StaRecActive);

    /* Refused, refused: the same */
    clear_logs();
    AP.refuse_assoc = true;
    assert(command(MT_WDI_MSG_CONNECT, b, n) == STATUS_SUCCESS);
    assert(!NT_SUCCESS(task_result(MT_WDI_MSG_CONNECT, MT_WDI_IND_CONNECT_COMPLETE)) && AP.assocs == 2);

    /* The firmware refuses the station record */
    clear_logs();
    FW.reject_uni = MT_MCU_UNI_CMD_STA_REC_UPDATE;
    assert(command(MT_WDI_MSG_CONNECT, b, n) == STATUS_SUCCESS);
    assert(!NT_SUCCESS(task_result(MT_WDI_MSG_CONNECT, MT_WDI_IND_CONNECT_COMPLETE)) && AP.auths == 0);

    /* It refuses details of the network: not a reason to give up a working connection */
    clear_logs();
    FW.reject_uni = MT_MCU_UNI_CMD_BSS_INFO_UPDATE;
    assert(command(MT_WDI_MSG_CONNECT, b, n) == STATUS_SUCCESS);
    run(0);
    assert(task_result(MT_WDI_MSG_CONNECT, MT_WDI_IND_CONNECT_COMPLETE) == STATUS_SUCCESS && g_connected);
    FW.reject_uni = 0;
    assert(command(MT_WDI_MSG_DISCONNECT, disc, sizeof(disc)) == STATUS_SUCCESS && !g_connected);

    /* Garbage */
    assert(command(MT_WDI_MSG_CONNECT, b, 3u) == STATUS_INVALID_PARAMETER);
    obj_t *r = obj_new(NULL, NULL);
    r->msg = MT_WDI_MSG_SCAN;
    r->in_len = 7u;
    g_wifi.send(g_dev, r);
    run(0);
    assert(r->completed && r->status == STATUS_INVALID_PARAMETER);
    WdfObjectDelete(r);
}

static void test_roam(void)
{
    uint8_t b[2048];

    connect_wpa2();
    expect_rx("M1", NULL, NULL);
    clear_logs();
    size_t n = connect_tlvs(b, sizeof(b), MT_DOT11_AUTH_RSNA_PSK, g_ap2_mac, NULL);
    assert(command(MT_WDI_MSG_ROAM, b, n) == STATUS_SUCCESS);
    assert(task_result(MT_WDI_MSG_ROAM, MT_WDI_IND_ROAM_COMPLETE) == STATUS_SUCCESS);
    assert(AP.reassocs == 1 && AP.deauths == 0 && g_connected && find_msg(false, MT_WDI_IND_DISASSOCIATION) < 0);
    assert(memcmp(D->Sta->Mlme.bssid, g_ap2_mac, 6u) == 0);

    /* A failed roam also ends the old connection */
    clear_logs();
    AP.silent = true;
    n = connect_tlvs(b, sizeof(b), MT_DOT11_AUTH_RSNA_PSK, g_ap_mac, NULL);
    assert(command(MT_WDI_MSG_ROAM, b, n) == STATUS_SUCCESS);
    run(3000u);
    assert(!NT_SUCCESS(task_result(MT_WDI_MSG_ROAM, MT_WDI_IND_ROAM_COMPLETE)));
    assert(find_msg(false, MT_WDI_IND_DISASSOCIATION) >= 0 && !g_connected && !D->Sta->LinkUp);
}

/* On a channel with radar detection the firmware has to know that we may not start to transmit. */
static void test_dfs_channel(void)
{
    mt_channel_def_t *ch = (mt_channel_def_t *)(uintptr_t)mt7921u_find_channel(&D->RadioProfile, MT_BAND_5GHZ, 36u);
    assert(!ch->dfs_required);
    ch->dfs_required = true;
    connect_wpa2();
    assert(g_cmds[find_ext_cmd(MT_MCU_EXT_CMD_CHANNEL_SWITCH)].body[5] == MT_CH_SWITCH_DFS);
    ch->dfs_required = false;
    expect_rx("M1", NULL, NULL);
}

static void test_sae(void)
{
    uint8_t b[2048];
    uint8_t v[64];
    mt_wdi_tlv_writer_t w;
    size_t c = 0u;

    g_akm = 8u;
    clear_logs();
    memset(v, 0x11, sizeof(v));
    const size_t n = connect_tlvs(b, sizeof(b), MT_DOT11_AUTH_WPA3_SAE, g_ap_mac, NULL);
    assert(command(MT_WDI_MSG_CONNECT, b, n) == STATUS_SUCCESS);
    assert(find_msg(false, MT_WDI_IND_SAE_AUTH_PARAMS_NEEDED) > 0 && AP.auths == 0);

    g_num_msgs = 1;
    mt_wdi_tlv_writer_init(&w, b, sizeof(b));
    assert(mt_wdi_tlv_put(&w, MT_WDI_TLV_BSSID, g_ap_mac, 6u) == MT_OK);
    assert(mt_wdi_tlv_put_u32(&w, MT_WDI_TLV_SAE_REQUEST_TYPE, MT_WDI_SAE_REQ_COMMIT_PARAMS) == MT_OK);
    assert(mt_wdi_tlv_begin_container(&w, MT_WDI_TLV_SAE_COMMIT_PARAMS, &c) == MT_OK);
    assert(mt_wdi_tlv_put_u16(&w, MT_WDI_TLV_SAE_FINITE_CYCLIC_GROUP, 19u) == MT_OK);
    assert(mt_wdi_tlv_put(&w, MT_WDI_TLV_SAE_SCALAR, v, 32u) == MT_OK);
    assert(mt_wdi_tlv_put(&w, MT_WDI_TLV_SAE_ELEMENT, v, 64u) == MT_OK);
    assert(mt_wdi_tlv_end_container(&w, c) == MT_OK);
    assert(command(MT_WDI_MSG_SET_SAE_AUTH_PARAMS, b, w.pos) == STATUS_SUCCESS);
    run(0);
    assert(AP.auths == 1 && find_msg(false, MT_WDI_IND_SAE_AUTH_PARAMS_NEEDED) > 0);

    g_num_msgs = 1;
    mt_wdi_tlv_writer_init(&w, b, sizeof(b));
    assert(mt_wdi_tlv_put(&w, MT_WDI_TLV_BSSID, g_ap_mac, 6u) == MT_OK);
    assert(mt_wdi_tlv_put_u32(&w, MT_WDI_TLV_SAE_REQUEST_TYPE, MT_WDI_SAE_REQ_CONFIRM_PARAMS) == MT_OK);
    assert(mt_wdi_tlv_begin_container(&w, MT_WDI_TLV_SAE_CONFIRM_PARAMS, &c) == MT_OK);
    assert(mt_wdi_tlv_put_u16(&w, MT_WDI_TLV_SAE_SEND_CONFIRM, 1u) == MT_OK);
    assert(mt_wdi_tlv_put(&w, MT_WDI_TLV_SAE_CONFIRM, v, 32u) == MT_OK);
    assert(mt_wdi_tlv_end_container(&w, c) == MT_OK);
    assert(command(MT_WDI_MSG_SET_SAE_AUTH_PARAMS, b, w.pos) == STATUS_SUCCESS);
    run(0);
    assert(AP.auths == 2 && find_msg(false, MT_WDI_IND_SAE_AUTH_PARAMS_NEEDED) > 0 && AP.assocs == 0);

    g_num_msgs = 1;
    mt_wdi_tlv_writer_init(&w, b, sizeof(b));
    assert(mt_wdi_tlv_put(&w, MT_WDI_TLV_BSSID, g_ap_mac, 6u) == MT_OK);
    assert(mt_wdi_tlv_put_u32(&w, MT_WDI_TLV_SAE_REQUEST_TYPE, MT_WDI_SAE_REQ_SUCCESS) == MT_OK);
    assert(command(MT_WDI_MSG_SET_SAE_AUTH_PARAMS, b, w.pos) == STATUS_SUCCESS);
    run(0);
    assert(task_result(MT_WDI_MSG_CONNECT, MT_WDI_IND_CONNECT_COMPLETE) == STATUS_SUCCESS);
    assert(AP.assocs == 1 && g_connected && D->Sta->Mlme.profile.use_mfp);
    install_keys();
    g_akm = 2u;
}

static void test_recovery(void)
{
    uint8_t b[2048];
    const int boots = FW.boots;

    /* Still connected with SAE. The firmware dies while the OS wants a scan. */
    clear_logs();
    FW.no_scan_done = true;
    size_t n = scan_tlvs(b, sizeof(b));
    assert(command(MT_WDI_MSG_SCAN, b, n) == STATUS_SUCCESS);
    FW.hang = true;
    const uint64_t before = g_now;
    assert(!NT_SUCCESS(Mt7921uSetDevInfo(D, TRUE)));
    assert(g_now - before <= (MT7921U_MCU_RESP_TIMEOUT_MS + 1u) * 10000ull);
    assert(D->BusHung == MT7921U_BUS_HUNG);
    const uint64_t second = g_now;
    assert(!NT_SUCCESS(Mt7921uSetDevInfo(D, TRUE)) && g_now == second); /* fails at once */
    run(0);
    assert(!NT_SUCCESS(task_result(MT_WDI_MSG_SCAN, MT_WDI_IND_SCAN_COMPLETE)));
    assert(find_msg(false, MT_WDI_IND_DISASSOCIATION) >= 0 && !g_connected);
    assert(FW.boots == boots + 1 && D->BusHung == MT7921U_BUS_OK && D->InD0 && g_failed_action == 0);

    /* Everything works again */
    FW.no_scan_done = false;
    test_scan();
    connect_wpa2();
    expect_rx("M1", NULL, NULL);

    /* A crash dump triggers the same */
    clear_logs();
    mcu_event(MT_MCU_EVENT_COREDUMP, 0u, 0u, (const uint8_t *)"\0\0\0\0", 4u, false);
    run(0);
    assert(FW.boots == boots + 2 && !g_connected);

    /* In the middle of connecting */
    clear_logs();
    AP.silent = true;
    n = connect_tlvs(b, sizeof(b), MT_DOT11_AUTH_RSNA_PSK, g_ap_mac, NULL);
    assert(command(MT_WDI_MSG_CONNECT, b, n) == STATUS_SUCCESS);
    mcu_event(MT_MCU_EVENT_COREDUMP, 0u, 0u, (const uint8_t *)"\0\0\0\0", 4u, false);
    run(0);
    assert(!NT_SUCCESS(task_result(MT_WDI_MSG_CONNECT, MT_WDI_IND_CONNECT_COMPLETE)));

    /* Recovery that cannot succeed hands the device back to PnP and does not loop */
    g_fw_files_missing = true;
    mcu_event(MT_MCU_EVENT_COREDUMP, 0u, 0u, (const uint8_t *)"\0\0\0\0", 4u, false);
    run(100u);
    assert(g_failed_action == WdfDeviceFailedAttemptRestart && !D->InD0);
    assert(command(MT_WDI_MSG_SCAN, b, 0u) == STATUS_DEVICE_NOT_READY);
    g_fw_files_missing = false;
    g_failed_action = 0;
    assert(g_pnp.EvtDeviceD0Exit(g_dev, WdfPowerDeviceD3Final) == STATUS_SUCCESS);
    assert(g_pnp.EvtDeviceReleaseHardware(g_dev, NULL) == STATUS_SUCCESS);
    assert(g_pnp.EvtDevicePrepareHardware(g_dev, NULL, NULL) == STATUS_SUCCESS);
    assert(g_pnp.EvtDeviceD0Entry(g_dev, WdfPowerDeviceD3Final) == STATUS_SUCCESS);
    run(0);
    test_scan();
}

static void test_power(void)
{
    uint8_t b[256];
    const size_t n = scan_tlvs(b, sizeof(b));
    const int boots = FW.boots;

    /* Suspend ends the connection; the firmware survives */
    connect_wpa2();
    expect_rx("M1", NULL, NULL);
    clear_logs();
    assert(g_pnp.EvtDeviceD0Exit(g_dev, WdfPowerDeviceD3) == STATUS_SUCCESS);
    assert(AP.deauths == 1 && !g_connected && find_msg(false, MT_WDI_IND_DISASSOCIATION) >= 0);
    assert(count_cmd(true, MT_MCU_UNI_CMD_HIF_CTRL) == 1);
    assert(command(MT_WDI_MSG_SCAN, b, n) == STATUS_DEVICE_NOT_READY);
    run(1000u);
    assert(g_pnp.EvtDeviceD0Entry(g_dev, WdfPowerDeviceD3) == STATUS_SUCCESS);
    run(0);
    assert(FW.boots == boots && count_cmd(true, MT_MCU_UNI_CMD_HIF_CTRL) == 2);
    test_scan();

    /* The port lost power: everything is loaded again */
    assert(g_pnp.EvtDeviceD0Exit(g_dev, WdfPowerDeviceD3) == STATUS_SUCCESS);
    *reg(MT_CONN_ON_MISC) = 0u;
    assert(g_pnp.EvtDeviceD0Entry(g_dev, WdfPowerDeviceD3) == STATUS_SUCCESS);
    run(0);
    assert(FW.boots == boots + 1);
    test_scan();

    /* Radio switch */
    connect_wpa2();
    expect_rx("M1", NULL, NULL);
    clear_logs();
    uint8_t radio[5] = { 0xa0u, 0u, 1u, 0u, 0u };
    assert(command(MT_WDI_MSG_SET_RADIO_STATE, radio, sizeof(radio)) == STATUS_SUCCESS);
    assert(task_result(MT_WDI_MSG_SET_RADIO_STATE, MT_WDI_IND_SET_RADIO_STATE_COMPLETE) == STATUS_SUCCESS);
    assert(find_msg(false, MT_WDI_IND_RADIO_STATUS) >= 0 && !g_connected && AP.deauths == 1);
    assert(command(MT_WDI_MSG_SCAN, b, n) == STATUS_INVALID_DEVICE_STATE);
    clear_logs();
    radio[4] = 1u;
    assert(command(MT_WDI_MSG_SET_RADIO_STATE, radio, sizeof(radio)) == STATUS_SUCCESS);
    assert(task_result(MT_WDI_MSG_SET_RADIO_STATE, MT_WDI_IND_SET_RADIO_STATE_COMPLETE) == STATUS_SUCCESS);
    test_scan();

    /* A new MAC address reaches the firmware, the stack and the frames */
    uint8_t conf[10] = { 0x99u, 0u, 6u, 0u, 0x02u, 0x11u, 0x22u, 0x33u, 0x44u, 0x55u };
    assert(command(MT_WDI_MSG_SET_ADAPTER_CONFIGURATION, conf, sizeof(conf)) == STATUS_SUCCESS);
    assert(memcmp(g_cur_mac, conf + 4u, 6u) == 0);
    connect_wpa2();
    expect_rx("M1", NULL, NULL);
}

static void test_noise(void)
{
    /* Random bytes on both pipes must not crash or corrupt anything (ASan and UBSan watch) */
    uint8_t b[512];
    srand(1);
    for (int i = 0; i < 200000; i++) {
        const size_t n = (size_t)(rand() % (int)sizeof(b));
        for (size_t k = 0u; k < n; k++) {
            b[k] = (uint8_t)rand();
        }
        if (n >= 4u && (i & 1) != 0) {
            /* plausible length and type, so that the parsers get further */
            const uint32_t type = (i & 2) ? MT_RX_PKT_NORMAL : MT_RX_PKT_RX_EVENT;
            mt_put_le32(b, (uint32_t)n | mt_field_prep(MT_RXD0_PKT_TYPE, type));
        }
        if (n >= 29u && b[28] == MT_MCU_EVENT_COREDUMP) {
            b[28] = 0u;
        }
        if (n > 0u) {
            pipe_in(i % 3 == 0, b, n);
        }
        if (i % 16 == 0) {
            run(1u);
            g_num_msgs = g_num_cmds = g_num_tx = g_num_rx = 0;
            poll_rx();
        }
    }
    g_num_msgs = g_num_cmds = g_num_tx = g_num_rx = 0;
}

static void stop_driver(void)
{
    obj_t *late = send_cmd(MT_WDI_MSG_GET_STATISTICS, NULL, 0u);
    g_txq->q.EvtCancel(g_txq);
    g_rxq->q.EvtCancel(g_rxq);
    assert(g_pnp.EvtDeviceD0Exit(g_dev, WdfPowerDeviceD3Final) == STATUS_SUCCESS);
    WdfObjectDelete(g_adapter);
    assert(D->StationAdapter == NULL);
    assert(g_pnp.EvtDeviceReleaseHardware(g_dev, NULL) == STATUS_SUCCESS);
    assert(late->completed); /* nothing is left hanging */
    WdfObjectDelete(late);
    run(1000u);
    WdfObjectDelete(g_dev);
    assert(g_allocs == 0 && g_objs == NULL);
    Mt7921uEvtDriverUnload(NULL);
    assert(!g_etw_open);
}

int main(int argc, char **argv)
{
    for (int i = 1; i < argc; i++) {
        g_composite = g_composite || strcmp(argv[i], "composite") == 0;
        g_verbose = g_verbose || strcmp(argv[i], "-v") == 0;
    }
    start_driver();
    test_scan();
    test_wpa2_session();
    test_disconnect_and_failures();
    test_roam();
    test_dfs_channel();
    test_sae();
    test_recovery();
    test_power();
    test_noise();
    stop_driver();
    printf("All MT7921U driver simulation tests PASSED.\n");
    return 0;
}
