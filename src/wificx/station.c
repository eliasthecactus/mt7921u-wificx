/*
 * SPDX-License-Identifier: BSD-3-Clause
 * Scanning and the connection to an access point. Executes what the MLME (src/hw/mlme.c) decides,
 * keeps the firmware's BSS and station records in step and reports the results to the OS.
 *
 * Everything here runs at PASSIVE_LEVEL with StateLock held.
 */

#include "driver.h"

#define MT7921U_CMD_BSS      MT_MCU_UNI_CMD(MT_MCU_UNI_CMD_BSS_INFO_UPDATE)
#define MT7921U_CMD_STA      MT_MCU_UNI_CMD(MT_MCU_UNI_CMD_STA_REC_UPDATE)
#define MT7921U_CMD_FILTER   MT_MCU_CE_CMD(MT_MCU_CE_CMD_SET_RX_FILTER)

static VOID Mt7921uProcessMlmeEvent(_In_ PMT7921U_DEVICE_CONTEXT DevCtx);

/* ------------------------------------------------------------------ */
/* Scan                                                                */
/* ------------------------------------------------------------------ */

static BOOLEAN
Mt7921uChannelAllowed(
    _In_ PMT7921U_DEVICE_CONTEXT DevCtx,
    _In_ mt_band_id_t Band,
    _In_ uint8_t Channel
)
{
    if ((uint32_t)Band < MT_MAX_BANDS && DevCtx->BandDisallowed[Band]) {
        return FALSE;
    }
    for (uint32_t b = 0; b < DevCtx->RadioProfile.num_bands; b++) {
        const mt_band_profile_t *bp = &DevCtx->RadioProfile.bands[b];
        for (uint32_t c = 0; bp->band_id == Band && c < bp->num_channels; c++) {
            if (bp->channels[c].channel_num == Channel) {
                return TRUE;
            }
        }
    }
    return FALSE;
}

/* Keep the permitted channels of the request. An empty list means all of them. */
static VOID
Mt7921uScanSelectChannels(
    _In_ PMT7921U_DEVICE_CONTEXT DevCtx,
    _Inout_ mt7921u_scan_req_params_t *Req
)
{
    uint32_t kept = 0;

    if (Req->num_channels == 0) {
        for (uint32_t b = 0; b < DevCtx->RadioProfile.num_bands; b++) {
            const mt_band_profile_t *bp = &DevCtx->RadioProfile.bands[b];
            for (uint32_t c = 0; c < bp->num_channels && Req->num_channels < MT_SCAN_MAX_CHANNELS; c++) {
                Req->channels[Req->num_channels].band = bp->band_id;
                Req->channels[Req->num_channels].channel_num = bp->channels[c].channel_num;
                Req->num_channels++;
            }
        }
    }
    for (uint32_t i = 0; i < Req->num_channels; i++) {
        if (Mt7921uChannelAllowed(DevCtx, Req->channels[i].band, Req->channels[i].channel_num)) {
            Req->channels[kept++] = Req->channels[i];
        }
    }
    Req->num_channels = kept;
}

/* Start the scan described by Sta->ScanReq. Its task is already active. */
_Use_decl_annotations_
VOID
Mt7921uScanStart(
    PMT7921U_DEVICE_CONTEXT DevCtx
)
{
    PMT7921U_STATION sta = DevCtx->Sta;
    KIRQL oldIrql;

    Mt7921uScanSelectChannels(DevCtx, &sta->ScanReq);
    if (sta->ScanReq.num_channels == 0) { /* the firmware would take this for "all channels" */
        Mt7921uScanFinish(DevCtx, STATUS_INVALID_PARAMETER, FALSE);
        return;
    }

    sta->ScanSeqNum = (uint8_t)((sta->ScanSeqNum % 127u) + 1u);
    sta->ScanReq.seq_num = sta->ScanSeqNum;
    sta->ScanReq.bss_idx = 0;
    sta->ScanReq.band_idx = 0;
    sta->ScanDeadlineMs = Mt7921uNowMs() +
        max(sta->ScanReq.max_scan_ms, (uint32_t)MT7921U_SCAN_TIMEOUT_MS);

    KeAcquireSpinLock(&DevCtx->ScanLock, &oldIrql);
    mt7921u_bss_cache_clear(&sta->BssCache);
    KeReleaseSpinLock(&DevCtx->ScanLock, oldIrql);

    Mt7921uMcuLock(DevCtx);
    mt_status_t st = mt7921u_mcu_build_hw_scan_cmd(&DevCtx->McuSeq, &sta->ScanReq, MT7921U_MCU_OUT(DevCtx));
    NTSTATUS status = Mt7921uMcuSubmit(DevCtx, MT_MCU_CE_CMD(MT_MCU_CE_CMD_START_HW_SCAN), st, FALSE, NULL, 0, NULL);
    if (!NT_SUCCESS(status)) {
        Mt7921uScanFinish(DevCtx, status, FALSE);
    }
}

/* Report what was found and complete the task. Does nothing when no scan is running. */
_Use_decl_annotations_
VOID
Mt7921uScanFinish(
    PMT7921U_DEVICE_CONTEXT DevCtx,
    NTSTATUS Status,
    BOOLEAN CancelFirmware
)
{
    PMT7921U_STATION sta = DevCtx->Sta;

    if (!sta->ScanTask.Active) {
        return;
    }
    if (CancelFirmware) {
        Mt7921uMcuLock(DevCtx);
        mt_status_t st = mt7921u_mcu_build_cancel_hw_scan_cmd(
            &DevCtx->McuSeq, sta->ScanSeqNum, MT7921U_MCU_OUT(DevCtx));
        (void)Mt7921uMcuSubmit(DevCtx, MT_MCU_CE_CMD(MT_MCU_CE_CMD_CANCEL_HW_SCAN), st, FALSE, NULL, 0, NULL);
    }
    Mt7921uIndicateBssList(DevCtx);
    Mt7921uCompleteTask(DevCtx, &sta->ScanTask, Status);
}

_Use_decl_annotations_
VOID
Mt7921uIndicateBssList(
    PMT7921U_DEVICE_CONTEXT DevCtx
)
{
    PMT7921U_STATION sta = DevCtx->Sta;
    uint32_t next = 0;
    BOOLEAN more = TRUE;

    while (more) {
        const uint32_t start = next;
        size_t len = 0;
        KIRQL oldIrql;

        /* Beacons keep arriving between two chunks, so the cache can have changed. */
        KeAcquireSpinLock(&DevCtx->ScanLock, &oldIrql);
        mt_status_t st = MT_ERR_INVALID_ARG;
        if (start < sta->BssCache.count) {
            st = mt_wdi_build_bss_entry_list_indication(
                NULL, DevCtx->StationPortId, &sta->BssCache, start, sta->IndBuf, sizeof(sta->IndBuf), &len, &next);
        }
        more = st == MT_OK && next > start && next < sta->BssCache.count;
        KeReleaseSpinLock(&DevCtx->ScanLock, oldIrql);

        if (st == MT_OK) {
            Mt7921uIndicate(DevCtx, MT_WDI_IND_BSS_ENTRY_LIST, st, len);
        }
    }
}

/* ------------------------------------------------------------------ */
/* Firmware records of the link                                        */
/* ------------------------------------------------------------------ */

static VOID
Mt7921uFillLinkParams(
    _In_ PMT7921U_DEVICE_CONTEXT DevCtx,
    _Out_ mt7921u_link_params_t *Link
)
{
    const mt7921u_sta_mlme_t *mlme = &DevCtx->Sta->Mlme;

    RtlZeroMemory(Link, sizeof(*Link));
    Link->bmc_wlan_idx = MT_MLME_BMC_WCID;
    Link->sta_wlan_idx = MT_MLME_PEER_WCID;
    RtlCopyMemory(Link->bssid, mlme->bssid, 6);
    Link->aid = mlme->aid;
    Link->rssi_dbm = mlme->rssi_dbm;
    Link->nic = &DevCtx->NicCap;
    Link->ap = &mlme->ap;
    Link->profile = &mlme->profile;
}

static NTSTATUS
Mt7921uSetBssBasic(
    _In_ PMT7921U_DEVICE_CONTEXT DevCtx,
    _In_ const mt7921u_link_params_t *Link,
    _In_ BOOLEAN Connected
)
{
    Mt7921uMcuLock(DevCtx);
    mt_status_t st = mt7921u_mcu_build_bss_basic_cmd(
        &DevCtx->McuSeq, Link, Connected != FALSE, MT7921U_MCU_OUT(DevCtx));
    return Mt7921uMcuSubmit(DevCtx, MT7921U_CMD_BSS, st, TRUE, NULL, 0, NULL);
}

static NTSTATUS
Mt7921uSetStaRecord(
    _In_ PMT7921U_DEVICE_CONTEXT DevCtx,
    _In_ const mt7921u_link_params_t *Link,
    _In_ BOOLEAN Enable,
    _In_ BOOLEAN Newly,
    _In_ uint8_t State
)
{
    Mt7921uMcuLock(DevCtx);
    mt_status_t st = mt7921u_mcu_build_sta_rec_cmd(
        &DevCtx->McuSeq, Link, Enable != FALSE, Newly != FALSE, State, MT7921U_MCU_OUT(DevCtx));
    return Mt7921uMcuSubmit(DevCtx, MT7921U_CMD_STA, st, TRUE, NULL, 0, NULL);
}

static NTSTATUS
Mt7921uSetBmcRecord(
    _In_ PMT7921U_DEVICE_CONTEXT DevCtx,
    _In_ const mt7921u_link_params_t *Link,
    _In_ BOOLEAN Enable
)
{
    Mt7921uMcuLock(DevCtx);
    mt_status_t st = mt7921u_mcu_build_bmc_sta_rec_cmd(
        &DevCtx->McuSeq, Link, Enable != FALSE, MT7921U_MCU_OUT(DevCtx));
    return Mt7921uMcuSubmit(DevCtx, MT7921U_CMD_STA, st, TRUE, NULL, 0, NULL);
}

static NTSTATUS
Mt7921uSetBeaconFilter(
    _In_ PMT7921U_DEVICE_CONTEXT DevCtx,
    _In_ BOOLEAN Enable
)
{
    Mt7921uMcuLock(DevCtx);
    mt_status_t st = mt7921u_mcu_build_rx_filter_cmd(
        &DevCtx->McuSeq, 0, (uint8_t)(Enable ? MT_RX_FILTER_BIT_SET : MT_RX_FILTER_BIT_CLR),
        MT_WF_RFCR_DROP_OTHER_BEACON, MT7921U_MCU_OUT(DevCtx));
    return Mt7921uMcuSubmit(DevCtx, MT7921U_CMD_FILTER, st, FALSE, NULL, 0, NULL);
}

/* Tune to the candidate's channel and let the firmware know the AP before the first frame. */
static NTSTATUS
Mt7921uLinkPrepare(
    _In_ PMT7921U_DEVICE_CONTEXT DevCtx
)
{
    const mt7921u_sta_mlme_t *mlme = &DevCtx->Sta->Mlme;
    const mt7921u_chandef_t *cd = &mlme->profile.chandef;
    const mt_channel_def_t *channel = mt7921u_find_channel(&DevCtx->RadioProfile, cd->band, cd->primary_ch);
    const BOOLEAN is2Ghz = cd->band == MT_BAND_2GHZ;
    mt7921u_chan_switch_params_t ch;
    mt7921u_link_params_t link;

    RtlZeroMemory(&ch, sizeof(ch));
    ch.control_ch = cd->primary_ch;
    ch.center_ch = cd->center_ch;
    ch.bw = cd->bw;
    ch.tx_streams = (DevCtx->NicCap.nss == 1u) ? 1u : 2u;
    ch.rx_streams = ch.tx_streams;
    /* Channels where only an access point may start to transmit */
    ch.switch_reason = (channel == NULL || channel->dfs_required || channel->passive_only)
        ? MT_CH_SWITCH_DFS : MT_CH_SWITCH_NORMAL;
    ch.channel_band = (uint8_t)cd->band;

    Mt7921uMcuLock(DevCtx);
    mt_status_t st = mt7921u_mcu_build_channel_switch_cmd(&DevCtx->McuSeq, &ch, false, MT7921U_MCU_OUT(DevCtx));
    NTSTATUS status = Mt7921uMcuSubmit(
        DevCtx, MT_MCU_EXT_CMD(MT_MCU_EXT_CMD_CHANNEL_SWITCH), st, TRUE, NULL, 0, NULL);

    if (NT_SUCCESS(status)) {
        Mt7921uSetTiming(DevCtx, is2Ghz, !is2Ghz || (mlme->ap.capability_info & MT_BIT(10)) != 0u);
        Mt7921uFillLinkParams(DevCtx, &link);
        DevCtx->Sta->StaRecActive = TRUE; /* also after a failure: deleting it again does no harm */
        status = Mt7921uSetStaRecord(DevCtx, &link, TRUE, TRUE, MT_STA_STATE_NONE);
    }
    return status;
}

/*
 * The AP accepted us: complete the records. A command that the firmware refuses is recorded and
 * costs at most a feature, so it does not end the connection.
 */
static NTSTATUS
Mt7921uLinkActivate(
    _In_ PMT7921U_DEVICE_CONTEXT DevCtx
)
{
    const mt7921u_sta_mlme_t *mlme = &DevCtx->Sta->Mlme;
    mt7921u_link_params_t link;
    mt_status_t st;

    Mt7921uFillLinkParams(DevCtx, &link);
    (void)Mt7921uSetBssBasic(DevCtx, &link, TRUE);
    if (mlme->profile.use_he) {
        Mt7921uMcuLock(DevCtx);
        st = mt7921u_mcu_build_bss_he_cmd(&DevCtx->McuSeq, &link, MT7921U_MCU_OUT(DevCtx));
        (void)Mt7921uMcuSubmit(DevCtx, MT7921U_CMD_BSS, st, TRUE, NULL, 0, NULL);
    }
    Mt7921uMcuLock(DevCtx);
    st = mt7921u_mcu_build_bss_rlm_cmd(&DevCtx->McuSeq, &link, MT7921U_MCU_OUT(DevCtx));
    (void)Mt7921uMcuSubmit(DevCtx, MT7921U_CMD_BSS, st, TRUE, NULL, 0, NULL);
    (void)Mt7921uSetStaRecord(DevCtx, &link, TRUE, FALSE, MT_STA_STATE_ASSOC);

    Mt7921uMcuLock(DevCtx);
    st = mt7921u_mcu_build_edca_cmd(&DevCtx->McuSeq, 0, 0, mlme->profile.use_wmm, mlme->ap.wmm,
                                    MT7921U_MCU_OUT(DevCtx));
    (void)Mt7921uMcuSubmit(DevCtx, MT_MCU_CE_CMD(MT_MCU_CE_CMD_SET_EDCA_PARMS), st, FALSE, NULL, 0, NULL);

    (void)Mt7921uSetBmcRecord(DevCtx, &link, TRUE);
    Mt7921uMcuLock(DevCtx);
    st = mt7921u_mcu_build_bss_bcnft_cmd(&DevCtx->McuSeq, &link, MT7921U_MCU_OUT(DevCtx));
    (void)Mt7921uMcuSubmit(DevCtx, MT7921U_CMD_BSS, st, TRUE, NULL, 0, NULL);
    (void)Mt7921uSetBeaconFilter(DevCtx, TRUE);

    return (DevCtx->BusHung == MT7921U_BUS_OK) ? STATUS_SUCCESS : STATUS_DEVICE_NOT_READY;
}

/* Remove everything the firmware knows about Mlme.bssid. Resetting the records also drops the keys. */
static VOID
Mt7921uLinkTeardown(
    _In_ PMT7921U_DEVICE_CONTEXT DevCtx
)
{
    mt7921u_link_params_t link;

    Mt7921uDatapathLinkDown(DevCtx);
    if (!DevCtx->Sta->StaRecActive) {
        return;
    }
    DevCtx->Sta->StaRecActive = FALSE;

    Mt7921uFillLinkParams(DevCtx, &link);
    (void)Mt7921uSetStaRecord(DevCtx, &link, FALSE, FALSE, MT_STA_STATE_NONE);
    (void)Mt7921uSetBssBasic(DevCtx, &link, FALSE);
    (void)Mt7921uSetBmcRecord(DevCtx, &link, TRUE); /* always there, but now without a key */

    Mt7921uMcuLock(DevCtx);
    mt_status_t st = mt7921u_mcu_build_bss_abort_cmd(&DevCtx->McuSeq, 0, MT7921U_MCU_OUT(DevCtx));
    (void)Mt7921uMcuSubmit(DevCtx, MT_MCU_CE_CMD(MT_MCU_CE_CMD_SET_BSS_ABORT), st, FALSE, NULL, 0, NULL);
    (void)Mt7921uSetBeaconFilter(DevCtx, FALSE);
}

static NTSTATUS
Mt7921uSendMgmtFrame(
    _In_ PMT7921U_DEVICE_CONTEXT DevCtx,
    _In_reads_bytes_(Len) const uint8_t *Frame,
    _In_ size_t Len,
    _In_ BOOLEAN Protect
)
{
    PMT7921U_STATION sta = DevCtx->Sta;
    mt7921u_mgmt_tx_opts_t opts;
    mt_usb_out_ep_t ep = MT_EP_OUT_AC_BE;
    size_t usbLen = 0;

    RtlZeroMemory(&opts, sizeof(opts));
    opts.wlan_idx = MT_MLME_PEER_WCID;
    opts.protect = Protect != FALSE;
    opts.rate = mt7921u_lowest_basic_rate(
        sta->Mlme.ap.rates, sta->Mlme.ap.num_rates, sta->Mlme.profile.chandef.band == MT_BAND_2GHZ);
    opts.num_antennas = (DevCtx->NicCap.nss == 1u) ? 1u : 2u;
    if (mt7921u_build_usb_mgmt_tx(Frame, Len, &opts, sta->MgmtTxBuf, sizeof(sta->MgmtTxBuf), &usbLen, &ep) != MT_OK) {
        return STATUS_INVALID_PARAMETER;
    }
    return Mt7921uUsbSendBulkSync(DevCtx, ep, sta->MgmtTxBuf, usbLen);
}

/* ------------------------------------------------------------------ */
/* Reports to the OS                                                   */
/* ------------------------------------------------------------------ */

/* Both sides use the older of their two versions of the message format. */
static uint32_t
Mt7921uWdiVersion(
    _In_ PMT7921U_DEVICE_CONTEXT DevCtx
)
{
    return min(MT7921U_WDI_VERSION, WifiDeviceGetOsWdiVersion(DevCtx->WdfDevice));
}

static uint32_t
Mt7921uPhyOfProfile(
    _In_ const mt7921u_sta_mlme_t *Mlme
)
{
    const mt7921u_assoc_profile_t *p = &Mlme->profile;

    if (p->use_he) {
        return MT_WDI_PHY_HE;
    }
    if (p->use_vht) {
        return MT_WDI_PHY_VHT;
    }
    if (p->use_ht) {
        return MT_WDI_PHY_HT;
    }
    return (p->chandef.band == MT_BAND_2GHZ) ? MT_WDI_PHY_ERP : MT_WDI_PHY_OFDM;
}

/*
 * The firmware chooses the rate of every frame and does not report it, so this is the highest rate
 * both sides support.
 */
_Use_decl_annotations_
VOID
Mt7921uFillLinkState(
    PMT7921U_DEVICE_CONTEXT DevCtx,
    mt_wdi_link_state_t *Link
)
{
    /* kbit/s per spatial stream with the short guard interval, for 20, 40, 80 and 160 MHz */
    static const uint32_t heRate[4]  = { 143400, 286800, 600500, 1201000 };
    static const uint32_t vhtRate[4] = { 86700, 200000, 433300, 866700 };
    static const uint32_t htRate[4]  = { 72200, 150000, 150000, 150000 };
    const mt7921u_sta_mlme_t *mlme = &DevCtx->Sta->Mlme;
    const mt7921u_assoc_profile_t *p = &mlme->profile;
    const uint32_t bw = p->chandef.bw & 3u;
    const uint32_t nss = (p->nss == 0u) ? 1u : p->nss;
    int8_t rssi = mlme->rssi_dbm;
    KIRQL oldIrql;

    /* The beacons of our AP keep its cache entry up to date. */
    KeAcquireSpinLock(&DevCtx->ScanLock, &oldIrql);
    const mt7921u_parsed_bss_t *bss = mt7921u_bss_cache_find_bssid(&DevCtx->Sta->BssCache, mlme->bssid);
    if (bss != NULL) {
        rssi = bss->rssi_dbm;
    }
    KeReleaseSpinLock(&DevCtx->ScanLock, oldIrql);

    RtlZeroMemory(Link, sizeof(*Link));
    RtlCopyMemory(Link->peer_mac, mlme->bssid, 6);
    RtlCopyMemory(Link->local_mac, DevCtx->MacAddr, 6);
    if (p->use_he) {
        Link->tx_speed_kbps = heRate[bw] * nss;
        Link->tx_mcs = 11;
    } else if (p->use_vht) {
        Link->tx_speed_kbps = vhtRate[bw] * nss;
        Link->tx_mcs = (bw == MT_CMD_CBW_20MHZ) ? 8u : 9u;
    } else if (p->use_ht) {
        Link->tx_speed_kbps = htRate[bw] * nss;
        Link->tx_mcs = 8u * nss - 1u;
    } else {
        Link->tx_speed_kbps = 54000;
    }
    Link->rx_speed_kbps = Link->tx_speed_kbps;
    Link->rx_mcs = Link->tx_mcs;
    Link->link_quality = mt7921u_rssi_to_link_quality(rssi);
    Link->band = p->chandef.band;
    Link->channel_num = p->chandef.primary_ch;
    Link->rssi_dbm = rssi;
    Link->bandwidth_mhz = 20u << bw;
}

static VOID
Mt7921uSetAdapterLinkState(
    _In_ PMT7921U_DEVICE_CONTEXT DevCtx,
    _In_ BOOLEAN Connected
)
{
    NET_ADAPTER_LINK_STATE state;

    if (DevCtx->StationAdapter == NULL) {
        return;
    }
    if (Connected) {
        mt_wdi_link_state_t link;
        Mt7921uFillLinkState(DevCtx, &link);
        NET_ADAPTER_LINK_STATE_INIT(&state, (ULONG64)link.tx_speed_kbps * 1000ull, MediaConnectStateConnected,
                                    MediaDuplexStateFull, NetAdapterPauseFunctionTypeUnsupported,
                                    NetAdapterAutoNegotiationFlagNone);
    } else {
        NET_ADAPTER_LINK_STATE_INIT_DISCONNECTED(&state);
    }
    NetAdapterSetLinkState(DevCtx->StationAdapter, &state);
}

static VOID
Mt7921uIndicateAssocResult(
    _In_ PMT7921U_DEVICE_CONTEXT DevCtx,
    _In_ uint32_t AssocStatus
)
{
    PMT7921U_STATION sta = DevCtx->Sta;
    const mt7921u_sta_mlme_t *mlme = &sta->Mlme;
    const mt7921u_mlme_event_out_t *evt = &sta->Event;
    const uint32_t peerVersion = Mt7921uWdiVersion(DevCtx);
    mt_wdi_assoc_result_t res;
    size_t len = 0;
    KIRQL oldIrql;

    RtlZeroMemory(&res, sizeof(res));
    RtlCopyMemory(res.bssid, mlme->bssid, 6);
    res.assoc_status = AssocStatus;
    res.dot11_status_code = evt->status_or_reason;
    res.reassociation = mlme->is_reassoc;
    res.auth_algo = mlme->dot11_auth_algo;
    /* The low byte of the RSN suite selector is the DOT11_CIPHER_ALGORITHM value. */
    res.unicast_cipher = mlme->profile.pairwise;
    res.multicast_cipher = mlme->profile.group;
    res.multicast_mgmt_cipher = mlme->profile.use_mfp ? mlme->profile.group_mgmt : MT_DOT11_CIPHER_NONE;
    res.port_authorized = mlme->profile.akm == 0u; /* otherwise the OS opens the port after the handshake */
    res.wmm_enabled = mlme->profile.use_wmm;
    res.band = mlme->profile.chandef.band;
    res.phy_type = Mt7921uPhyOfProfile(mlme);
    if (AssocStatus == MT_WDI_ASSOC_STATUS_SUCCESS || AssocStatus == MT_WDI_ASSOC_STATUS_ASSOC_FAILED_BY_PEER) {
        res.assoc_req_body = mlme->last_assoc_req_body;
        res.assoc_req_body_len = mlme->last_assoc_req_body_len;
        res.assoc_resp_body = evt->rx_body;
        res.assoc_resp_body_len = evt->rx_body_len;
    } else if (AssocStatus == MT_WDI_ASSOC_STATUS_AUTH_FAILED_BY_PEER) {
        res.auth_resp_body = evt->rx_body;
        res.auth_resp_body_len = evt->rx_body_len;
    }

    KeAcquireSpinLock(&DevCtx->ScanLock, &oldIrql); /* res points into the cache */
    const mt7921u_parsed_bss_t *bss = mt7921u_bss_cache_find_bssid(&sta->BssCache, mlme->bssid);
    if (bss != NULL) {
        res.beacon_body = bss->raw_body;
        res.beacon_body_len = bss->raw_body_len;
    }
    mt_status_t st = mt_wdi_build_assoc_result_indication(
        DevCtx->StationPortId, peerVersion, &res, sta->IndBuf, sizeof(sta->IndBuf), &len);
    KeReleaseSpinLock(&DevCtx->ScanLock, oldIrql);

    Mt7921uIndicate(DevCtx, MT_WDI_IND_ASSOCIATION_RESULT, st, len);
}

static VOID
Mt7921uIndicateDisassociated(
    _In_ PMT7921U_DEVICE_CONTEXT DevCtx,
    _In_reads_bytes_(6) const uint8_t *Bssid,
    _In_ uint32_t AssocStatus,
    _In_reads_bytes_opt_(BodyLen) const uint8_t *Body,
    _In_ size_t BodyLen,
    _In_ BOOLEAN IsDisassoc
)
{
    PMT7921U_STATION sta = DevCtx->Sta;
    size_t len = 0;

    sta->LinkUp = FALSE;
    mt_status_t st = mt_wdi_build_disassociation_indication(
        DevCtx->StationPortId, Bssid, AssocStatus, Body, BodyLen, IsDisassoc != FALSE,
        sta->IndBuf, sizeof(sta->IndBuf), &len);
    Mt7921uIndicate(DevCtx, MT_WDI_IND_DISASSOCIATION, st, len);
    Mt7921uSetAdapterLinkState(DevCtx, FALSE);
}

static VOID
Mt7921uIndicateLinkState(
    _In_ PMT7921U_DEVICE_CONTEXT DevCtx
)
{
    PMT7921U_STATION sta = DevCtx->Sta;
    mt_wdi_link_state_t link;
    size_t len = 0;

    Mt7921uFillLinkState(DevCtx, &link);
    mt_status_t st = mt_wdi_build_link_state_indication(
        DevCtx->StationPortId, Mt7921uWdiVersion(DevCtx), &link,
        sta->IndBuf, sizeof(sta->IndBuf), &len);
    Mt7921uIndicate(DevCtx, MT_WDI_IND_LINK_STATE_CHANGE, st, len);
}

/* ------------------------------------------------------------------ */
/* Connection                                                          */
/* ------------------------------------------------------------------ */

/* The connect or roam task has failed for good. */
static VOID
Mt7921uConnectFail(
    _In_ PMT7921U_DEVICE_CONTEXT DevCtx,
    _In_ NTSTATUS Status
)
{
    PMT7921U_STATION sta = DevCtx->Sta;

    if (sta->LinkUp) { /* we had already left the previous AP for this attempt */
        Mt7921uIndicateDisassociated(
            DevCtx, sta->OldBssid, MT_WDI_ASSOC_STATUS_ROAMING_ASSOC_LOST, NULL, 0, FALSE);
    }
    sta->HasOldBssid = FALSE;
    Mt7921uCompleteTask(DevCtx, &sta->ConnectTask, Status);
}

/*
 * Begin with the next usable candidate. On TRUE the MLME event in Sta->Event holds the first step;
 * on FALSE there is none left and the task has been completed.
 */
static BOOLEAN
Mt7921uConnectNext(
    _In_ PMT7921U_DEVICE_CONTEXT DevCtx
)
{
    PMT7921U_STATION sta = DevCtx->Sta;
    mt7921u_connect_params_t *params = &sta->ConnectParams;

    while (sta->ConnectIndex < params->num_candidates) {
        const uint32_t index = sta->ConnectIndex++;
        const mt7921u_connect_candidate_t *cand = &params->candidates[index];

        if (!Mt7921uChannelAllowed(DevCtx, cand->band, cand->channel_num)) {
            continue;
        }
        if (mt7921u_mlme_start_connect(&sta->Mlme, params, index, sta->HasOldBssid ? sta->OldBssid : NULL,
                                       Mt7921uNowMs(), &sta->Event) != MT_OK) {
            continue; /* security or rates do not fit */
        }
        if (NT_SUCCESS(Mt7921uLinkPrepare(DevCtx))) {
            return TRUE;
        }

        bool protect = false;
        size_t len = 0;
        (void)mt7921u_mlme_disconnect(&sta->Mlme, MT_WLAN_REASON_DEAUTH_LEAVING, &protect,
                                      sta->Event.tx_frame, sizeof(sta->Event.tx_frame), &len);
        Mt7921uLinkTeardown(DevCtx);
        RtlZeroMemory(&sta->Event, sizeof(sta->Event));
        Mt7921uIndicateAssocResult(DevCtx, MT_WDI_ASSOC_STATUS_FAILURE);
        if (DevCtx->BusHung != MT7921U_BUS_OK) {
            break;
        }
    }

    Mt7921uConnectFail(DevCtx, STATUS_UNSUCCESSFUL);
    return FALSE;
}

/* Start the task described by Sta->ConnectParams. It is already active. */
_Use_decl_annotations_
VOID
Mt7921uConnectStart(
    PMT7921U_DEVICE_CONTEXT DevCtx
)
{
    PMT7921U_STATION sta = DevCtx->Sta;
    KIRQL oldIrql;

    /* The radio can only be on one channel while the handshake runs. */
    Mt7921uScanFinish(DevCtx, STATUS_CANCELLED, TRUE);

    KeAcquireSpinLock(&DevCtx->ScanLock, &oldIrql);
    mt7921u_connect_fill_from_cache(&sta->ConnectParams, &sta->BssCache);
    KeReleaseSpinLock(&DevCtx->ScanLock, oldIrql);

    sta->HasOldBssid = FALSE;
    if (sta->LinkUp) {
        /*
         * Leave the current AP without a deauthentication: the reassociation request tells the new
         * AP where we come from, and that one informs the old AP.
         */
        bool protect = false;
        size_t len = 0;
        RtlCopyMemory(sta->OldBssid, sta->Mlme.bssid, 6);
        sta->HasOldBssid = TRUE;
        (void)mt7921u_mlme_disconnect(&sta->Mlme, MT_WLAN_REASON_DEAUTH_LEAVING, &protect,
                                      sta->Event.tx_frame, sizeof(sta->Event.tx_frame), &len);
        Mt7921uLinkTeardown(DevCtx);
    }

    sta->ConnectIndex = 0;
    if (Mt7921uConnectNext(DevCtx)) {
        Mt7921uProcessMlmeEvent(DevCtx);
    }
}

/* Say goodbye to the AP if it knows us, and forget it. */
static VOID
Mt7921uLeave(
    _In_ PMT7921U_DEVICE_CONTEXT DevCtx,
    _In_ uint16_t Reason,
    _In_ BOOLEAN SendFrame
)
{
    PMT7921U_STATION sta = DevCtx->Sta;
    bool protect = false;
    size_t len = 0;

    if (mt7921u_mlme_disconnect(&sta->Mlme, Reason, &protect, sta->Event.tx_frame, sizeof(sta->Event.tx_frame),
                                &len) == MT_OK && len != 0 && SendFrame) {
        if (NT_SUCCESS(Mt7921uSendMgmtFrame(DevCtx, sta->Event.tx_frame, len, protect))) {
            /* Give the frame time to leave before its station record disappears. */
            LARGE_INTEGER delay;
            delay.QuadPart = -(10LL * 10000LL);
            KeDelayExecutionThread(KernelMode, FALSE, &delay);
        }
    }
    Mt7921uLinkTeardown(DevCtx);
}

_Use_decl_annotations_
VOID
Mt7921uConnectAbort(
    PMT7921U_DEVICE_CONTEXT DevCtx,
    NTSTATUS Status,
    uint32_t AssocStatus
)
{
    PMT7921U_STATION sta = DevCtx->Sta;

    if (!sta->ConnectTask.Active) {
        return;
    }
    Mt7921uLeave(DevCtx, MT_WLAN_REASON_DEAUTH_LEAVING, TRUE);
    RtlZeroMemory(&sta->Event, sizeof(sta->Event));
    Mt7921uIndicateAssocResult(DevCtx, AssocStatus);
    Mt7921uConnectFail(DevCtx, Status);
}

_Use_decl_annotations_
VOID
Mt7921uStationDisconnect(
    PMT7921U_DEVICE_CONTEXT DevCtx,
    uint16_t Reason,
    uint32_t AssocStatus
)
{
    if (DevCtx->Sta->LinkUp) {
        Mt7921uLeave(DevCtx, Reason, TRUE);
        Mt7921uIndicateDisassociated(DevCtx, DevCtx->Sta->Mlme.bssid, AssocStatus, NULL, 0, FALSE);
    }
}

_Use_decl_annotations_
VOID
Mt7921uStationLost(
    PMT7921U_DEVICE_CONTEXT DevCtx,
    uint32_t AssocStatus
)
{
    if (DevCtx->Sta->LinkUp) {
        Mt7921uLeave(DevCtx, MT_WLAN_REASON_DEAUTH_LEAVING, FALSE);
        Mt7921uIndicateDisassociated(DevCtx, DevCtx->Sta->Mlme.bssid, AssocStatus, NULL, 0, FALSE);
    }
}

/* The hardware is about to be reset: end everything that depends on it. */
_Use_decl_annotations_
VOID
Mt7921uStationReset(
    PMT7921U_DEVICE_CONTEXT DevCtx
)
{
    Mt7921uScanFinish(DevCtx, STATUS_UNSUCCESSFUL, FALSE);
    Mt7921uConnectAbort(DevCtx, STATUS_UNSUCCESSFUL, MT_WDI_ASSOC_STATUS_DEVICE_RESET);
    Mt7921uStationLost(DevCtx, MT_WDI_ASSOC_STATUS_DEVICE_RESET);
    Mt7921uDatapathLinkDown(DevCtx);
    DevCtx->Sta->StaRecActive = FALSE;
}

/* Only while not connected. */
_Use_decl_annotations_
NTSTATUS
Mt7921uSetMacAddress(
    PMT7921U_DEVICE_CONTEXT DevCtx,
    const uint8_t *Mac
)
{
    NTSTATUS status;

    if ((Mac[0] & 1u) != 0u || mt_mac_is_zero(Mac)) {
        return STATUS_INVALID_PARAMETER;
    }
    if (mt_mac_equal(Mac, DevCtx->MacAddr)) {
        return STATUS_SUCCESS;
    }
    if (DevCtx->Sta->LinkUp || DevCtx->Sta->ConnectTask.Active) {
        return STATUS_DEVICE_BUSY;
    }

    (void)Mt7921uSetDevInfo(DevCtx, FALSE);
    RtlCopyMemory(DevCtx->MacAddr, Mac, 6);
    status = Mt7921uSetDevInfo(DevCtx, TRUE);
    mt7921u_mlme_init(&DevCtx->Sta->Mlme, DevCtx->MacAddr, &DevCtx->NicCap, &DevCtx->RadioProfile);

    if (DevCtx->StationAdapter != NULL) {
        NET_ADAPTER_LINK_LAYER_ADDRESS addr;
        NET_ADAPTER_LINK_LAYER_ADDRESS_INIT(&addr, 6, DevCtx->MacAddr);
        NetAdapterSetCurrentLinkLayerAddress(DevCtx->StationAdapter, &addr);
    }
    return status;
}

/* ------------------------------------------------------------------ */
/* MLME                                                                */
/* ------------------------------------------------------------------ */

static NTSTATUS
Mt7921uBaCommand(
    _In_ PMT7921U_DEVICE_CONTEXT DevCtx,
    _In_ const mt7921u_ba_params_t *Ba,
    _In_ BOOLEAN Wtbl
)
{
    Mt7921uMcuLock(DevCtx);
    mt_status_t st = Wtbl ? mt7921u_mcu_build_wtbl_ba_cmd(&DevCtx->McuSeq, Ba, MT7921U_MCU_OUT(DevCtx))
                          : mt7921u_mcu_build_sta_ba_cmd(&DevCtx->McuSeq, Ba, MT7921U_MCU_OUT(DevCtx));
    return Mt7921uMcuSubmit(DevCtx, MT7921U_CMD_STA, st, TRUE, NULL, 0, NULL);
}

static VOID
Mt7921uApplyBlockAck(
    _In_ PMT7921U_DEVICE_CONTEXT DevCtx,
    _In_ const mt7921u_ba_event_t *Event
)
{
    const mt7921u_sta_mlme_t *mlme = &DevCtx->Sta->Mlme;
    mt7921u_ba_params_t ba;
    KIRQL oldIrql;

    /* The host has to reorder before the first aggregate arrives. */
    if (!Event->is_tx) {
        KeAcquireSpinLock(&DevCtx->RxLock, &oldIrql);
        if (Event->start) {
            mt7921u_rx_pool_ba_start(DevCtx->RxPool, Event->tid, Event->ssn, Event->win_size);
        } else {
            mt7921u_rx_pool_ba_stop(DevCtx->RxPool, Event->tid);
        }
        KeReleaseSpinLock(&DevCtx->RxLock, oldIrql);
        Mt7921uRxTick(DevCtx); /* stopping can release held frames */
    }

    RtlZeroMemory(&ba, sizeof(ba));
    ba.wlan_idx = MT_MLME_PEER_WCID;
    RtlCopyMemory(ba.peer_addr, mlme->bssid, 6);
    ba.tid = Event->tid;
    ba.is_tx = Event->is_tx;
    ba.enable = Event->start;
    ba.amsdu = Event->start;
    ba.ssn = Event->ssn;
    ba.win_size = Event->win_size;
    if (NT_SUCCESS(Mt7921uBaCommand(DevCtx, &ba, TRUE))) {
        (void)Mt7921uBaCommand(DevCtx, &ba, FALSE);
    }
}

/* Ask for TX aggregation of best-effort traffic, which is where the throughput is. */
static VOID
Mt7921uRequestTxBa(
    _In_ PMT7921U_DEVICE_CONTEXT DevCtx
)
{
    PMT7921U_STATION sta = DevCtx->Sta;

    if (mt7921u_mlme_request_tx_ba(&sta->Mlme, 0, Mt7921uNowMs(), &sta->Event) == MT_OK) {
        (void)Mt7921uSendMgmtFrame(DevCtx, sta->Event.tx_frame, sta->Event.tx_frame_len, sta->Event.tx_protected);
    }
}

/* Returns FALSE when the firmware refused and the attempt has to count as failed. */
static BOOLEAN
Mt7921uOnAssociated(
    _In_ PMT7921U_DEVICE_CONTEXT DevCtx
)
{
    PMT7921U_STATION sta = DevCtx->Sta;
    const mt7921u_assoc_profile_t *p = &sta->Mlme.profile;
    const BOOLEAN needKey = p->akm != 0u;
    const BOOLEAN aggregation = p->use_wmm && (p->use_ht || p->use_he);

    if (!NT_SUCCESS(Mt7921uLinkActivate(DevCtx))) {
        return FALSE;
    }
    Mt7921uDatapathTxOpen(DevCtx, needKey, p->use_wmm, aggregation);

    sta->LinkUp = TRUE;
    sta->HasOldBssid = FALSE;
    Mt7921uSetAdapterLinkState(DevCtx, TRUE);
    Mt7921uIndicateAssocResult(DevCtx, MT_WDI_ASSOC_STATUS_SUCCESS);
    Mt7921uCompleteTask(DevCtx, &sta->ConnectTask, STATUS_SUCCESS);
    Mt7921uIndicateLinkState(DevCtx);
    Mt7921uDatapathDeliver(DevCtx);

    if (!needKey) {
        Mt7921uRequestTxBa(DevCtx);
    }
    return TRUE;
}

/* Carry out Sta->Event, and the steps that follow from it. */
static VOID
Mt7921uProcessMlmeEvent(
    _In_ PMT7921U_DEVICE_CONTEXT DevCtx
)
{
    PMT7921U_STATION sta = DevCtx->Sta;
    mt7921u_mlme_event_out_t *evt = &sta->Event;

    for (;;) {
        /* An accepted block-ack session has to work before the AP reads the answer. */
        if (evt->action == MT_MLME_ACT_BLOCK_ACK) {
            Mt7921uApplyBlockAck(DevCtx, &evt->ba);
        }
        if (evt->tx_frame_len != 0) {
            if ((evt->tx_frame[0] & 0xdfu) == 0u) { /* association or reassociation request */
                Mt7921uDatapathRxOpen(DevCtx, sta->Mlme.profile.akm != 0u);
            }
            /* A lost frame is repeated by the MLME timer. */
            (void)Mt7921uSendMgmtFrame(DevCtx, evt->tx_frame, evt->tx_frame_len, evt->tx_protected);
        }

        switch (evt->action) {
        case MT_MLME_ACT_SAE_PARAMS_NEEDED: {
            size_t len = 0;
            mt_status_t st = mt_wdi_build_sae_params_needed_indication(
                DevCtx->StationPortId, sta->Mlme.bssid, evt->sae_indication, evt->rx_body, evt->rx_body_len,
                0, sta->IndBuf, sizeof(sta->IndBuf), &len);
            Mt7921uIndicate(DevCtx, MT_WDI_IND_SAE_AUTH_PARAMS_NEEDED, st, len);
            return;
        }

        case MT_MLME_ACT_ASSOC_SUCCEEDED:
            if (Mt7921uOnAssociated(DevCtx)) {
                return;
            }
            Mt7921uLeave(DevCtx, MT_WLAN_REASON_DEAUTH_LEAVING, TRUE);
            RtlZeroMemory(evt, sizeof(*evt));
            evt->assoc_status = MT_WDI_ASSOC_STATUS_FAILURE;
            break;

        case MT_MLME_ACT_ATTEMPT_FAILED:
            Mt7921uLinkTeardown(DevCtx);
            break;

        case MT_MLME_ACT_PEER_DISCONNECTED:
            Mt7921uLinkTeardown(DevCtx);
            Mt7921uIndicateDisassociated(DevCtx, sta->Mlme.bssid, evt->assoc_status,
                                         (evt->rx_body_len != 0) ? evt->rx_body : NULL, evt->rx_body_len,
                                         evt->rx_is_disassoc);
            return;

        case MT_MLME_ACT_BLOCK_ACK:
        case MT_MLME_ACT_NONE:
        default:
            return;
        }

        /* This candidate is done with. */
        Mt7921uIndicateAssocResult(DevCtx, evt->assoc_status);
        if (!sta->ConnectTask.Active || !Mt7921uConnectNext(DevCtx)) {
            return;
        }
    }
}

_Use_decl_annotations_
VOID
Mt7921uHandleMgmtFrame(
    PMT7921U_DEVICE_CONTEXT DevCtx
)
{
    PMT7921U_STATION sta = DevCtx->Sta;

    if (mt7921u_mlme_handle_rx_mgmt(&sta->Mlme, sta->RxFrame.Data, sta->RxFrame.Len, sta->RxFrame.Decrypted != FALSE,
                                    Mt7921uNowMs(), &sta->Event) == MT_OK) {
        Mt7921uProcessMlmeEvent(DevCtx);
    }
}

_Use_decl_annotations_
VOID
Mt7921uHandleBeaconLoss(
    PMT7921U_DEVICE_CONTEXT DevCtx
)
{
    mt7921u_mlme_beacon_loss(&DevCtx->Sta->Mlme, &DevCtx->Sta->Event);
    Mt7921uProcessMlmeEvent(DevCtx);
}

_Use_decl_annotations_
NTSTATUS
Mt7921uSaeParams(
    PMT7921U_DEVICE_CONTEXT DevCtx,
    const mt_wdi_sae_params_req_t *Params
)
{
    if (mt7921u_mlme_sae_params(&DevCtx->Sta->Mlme, Params, Mt7921uNowMs(), &DevCtx->Sta->Event) != MT_OK) {
        return STATUS_INVALID_PARAMETER;
    }
    return STATUS_SUCCESS; /* the caller completes the request, then runs the event */
}

_Use_decl_annotations_
VOID
Mt7921uRunMlmeEvent(
    PMT7921U_DEVICE_CONTEXT DevCtx
)
{
    Mt7921uProcessMlmeEvent(DevCtx);
}

_Use_decl_annotations_
BOOLEAN
Mt7921uStationNeedsTick(
    PMT7921U_DEVICE_CONTEXT DevCtx
)
{
    const mt7921u_sta_mlme_t *mlme = &DevCtx->Sta->Mlme;

    return DevCtx->Sta->ScanTask.Active || mlme->deadline_ms != 0u || mlme->sa_query_active || mlme->addba_pending;
}

_Use_decl_annotations_
VOID
Mt7921uStationTick(
    PMT7921U_DEVICE_CONTEXT DevCtx
)
{
    PMT7921U_STATION sta = DevCtx->Sta;

    if (sta->ScanTask.Active && Mt7921uNowMs() >= sta->ScanDeadlineMs) {
        Mt7921uTrace(DPFLTR_WARNING_LEVEL, "The firmware did not finish the scan\n");
        Mt7921uScanFinish(DevCtx, STATUS_SUCCESS, TRUE); /* what was found so far is still valid */
    }

    /* Two timers can be due at once; the rest waits for the next tick. */
    for (int i = 0; i < 2; i++) {
        if (mt7921u_mlme_tick(&sta->Mlme, Mt7921uNowMs(), &sta->Event) != MT_OK ||
            (sta->Event.action == MT_MLME_ACT_NONE && sta->Event.tx_frame_len == 0)) {
            break;
        }
        Mt7921uProcessMlmeEvent(DevCtx);
    }
}

/* ------------------------------------------------------------------ */
/* Keys                                                                */
/* ------------------------------------------------------------------ */

_Use_decl_annotations_
NTSTATUS
Mt7921uInstallKey(
    PMT7921U_DEVICE_CONTEXT DevCtx,
    const mt7921u_cipher_key_params_t *Key
)
{
    mt7921u_sta_mlme_t *mlme = &DevCtx->Sta->Mlme;
    const BOOLEAN pairwise = Key->key_type == MT_KEY_PAIRWISE;
    mt7921u_cipher_key_params_t gtk;
    BOOLEAN haveGtk = FALSE;

    if (Key->key_type == MT_KEY_BIGTK) {
        return STATUS_SUCCESS; /* beacon protection is not supported, and not advertised */
    }
    if (mlme->state != MT_MLME_ASSOCIATED) {
        /* Keys disappear with the station record, so there is nothing left to delete. */
        return Key->is_install ? STATUS_INVALID_DEVICE_STATE : STATUS_SUCCESS;
    }

    if (Key->key_type == MT_KEY_IGTK && mlme->gtk_len != 0u) {
        RtlZeroMemory(&gtk, sizeof(gtk));
        gtk.key_type = MT_KEY_GROUP;
        gtk.is_install = true;
        gtk.key_id = mlme->gtk_key_id;
        gtk.cipher_id = mlme->gtk_cipher_id;
        gtk.key_len = mlme->gtk_len;
        RtlCopyMemory(gtk.key, mlme->gtk_key, sizeof(gtk.key));
        haveGtk = TRUE;
    }

    /*
     * While associated, a key stays in the chip until the next one replaces it or the records go
     * away. Deleting it could let frames leave without encryption.
     */
    NTSTATUS status = STATUS_SUCCESS;
    if (Key->is_install) {
        Mt7921uMcuLock(DevCtx);
        mt_status_t st = mt7921u_mcu_build_key_cmd(
            &DevCtx->McuSeq, 0, pairwise ? MT_MLME_PEER_WCID : MT_MLME_BMC_WCID, Key, haveGtk ? &gtk : NULL,
            MT7921U_MCU_OUT(DevCtx));
        status = Mt7921uMcuSubmit(DevCtx, MT7921U_CMD_STA, st, TRUE, NULL, 0, NULL);
    }
    if (haveGtk) {
        RtlSecureZeroMemory(&gtk, sizeof(gtk));
    }
    if (!NT_SUCCESS(status)) {
        return status;
    }

    Mt7921uDatapathSetKey(DevCtx, Key);
    if (pairwise) {
        const BOOLEAN first = !mlme->pairwise_key_installed && Key->is_install;
        mlme->pairwise_key_installed = Key->is_install;
        if (first) {
            Mt7921uRequestTxBa(DevCtx);
        }
    } else if (Key->key_type == MT_KEY_GROUP && Key->is_install) {
        mlme->group_key_installed = true;
        mlme->gtk_key_id = Key->key_id;
        mlme->gtk_cipher_id = Key->cipher_id;
        mlme->gtk_len = Key->key_len;
        RtlCopyMemory(mlme->gtk_key, Key->key, sizeof(mlme->gtk_key));
    }
    return status;
}
