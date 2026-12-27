/*
 * SPDX-License-Identifier: BSD-3-Clause
 * Receive slot pool with block-ack reordering and packet-number replay detection.
 */

#include "mt7921u/datapath.h"

#include <string.h>

#define NIL 0xffffu
#define SEQ_MASK 0x0fffu

static uint16_t seq_sub(uint16_t a, uint16_t b)
{
    return (uint16_t)((uint32_t)(a - b) & SEQ_MASK);
}

/* a is older than b on the 12-bit circle */
static bool seq_less(uint16_t a, uint16_t b)
{
    return seq_sub(a, b) > 2048u;
}

static uint16_t slot_index(const mt7921u_rx_pool_t *pool, const mt7921u_rx_slot_t *slot)
{
    return (uint16_t)(slot - pool->slots);
}

void mt7921u_rx_pool_reset(mt7921u_rx_pool_t *pool)
{
    if (pool == NULL) {
        return;
    }
    for (uint32_t i = 0u; i < MT_RX_POOL_SLOTS; i++) {
        pool->slots[i].next = (uint16_t)((i + 1u < MT_RX_POOL_SLOTS) ? (i + 1u) : NIL);
    }
    pool->free_first = 0u;
    pool->ready_first = NIL;
    pool->ready_last = NIL;
    pool->ready_count = 0u;
    for (uint32_t i = 0u; i < MT_RX_NUM_TIDS; i++) {
        memset(&pool->tids[i], 0, sizeof(pool->tids[i]));
        pool->tids[i].first = NIL;
        pool->pairwise_pn[i] = 0u;
    }
    pool->pairwise_mgmt_pn = 0u;
    memset(pool->group_pn, 0, sizeof(pool->group_pn));
    memset(pool->igtk_pn, 0, sizeof(pool->igtk_pn));
}

void mt7921u_rx_pool_init(mt7921u_rx_pool_t *pool)
{
    if (pool != NULL) {
        pool->replays = 0u;
        mt7921u_rx_pool_reset(pool);
    }
}

mt7921u_rx_slot_t *mt7921u_rx_pool_alloc(mt7921u_rx_pool_t *pool)
{
    if (pool == NULL || pool->free_first == NIL) {
        return NULL;
    }
    mt7921u_rx_slot_t *slot = &pool->slots[pool->free_first];
    pool->free_first = slot->next;
    slot->next = NIL;
    slot->len = 0u;
    memset(&slot->meta, 0, sizeof(slot->meta));
    return slot;
}

void mt7921u_rx_pool_free(mt7921u_rx_pool_t *pool, mt7921u_rx_slot_t *slot)
{
    if (pool != NULL && slot != NULL) {
        slot->next = pool->free_first;
        pool->free_first = slot_index(pool, slot);
    }
}

/* The packet number must grow. Subframes of one A-MSDU share their number. */
static bool pn_is_fresh(mt7921u_rx_pool_t *pool, const mt7921u_rx_meta_t *m)
{
    if (!m->check_pn) {
        return true;
    }
    uint64_t *last = m->is_multicast ? &pool->group_pn[m->key_id & 3u][m->tid & 7u] : &pool->pairwise_pn[m->tid & 7u];
    if (m->pn > *last || (m->pn == *last && m->is_amsdu && !m->amsdu_first)) {
        *last = m->pn;
        return true;
    }
    return false;
}

static void deliver(mt7921u_rx_pool_t *pool, mt7921u_rx_slot_t *slot)
{
    if (!pn_is_fresh(pool, &slot->meta)) {
        pool->replays++;
        mt7921u_rx_pool_free(pool, slot);
        return;
    }
    const uint16_t idx = slot_index(pool, slot);
    slot->next = NIL;
    if (pool->ready_last == NIL) {
        pool->ready_first = idx;
    } else {
        pool->slots[pool->ready_last].next = idx;
    }
    pool->ready_last = idx;
    pool->ready_count++;
}

static mt7921u_rx_slot_t *tid_take_first(mt7921u_rx_pool_t *pool, mt7921u_rx_tid_t *t)
{
    mt7921u_rx_slot_t *slot = &pool->slots[t->first];
    t->first = slot->next;
    return slot;
}

/* Deliver everything older than `seq` and move the window there. */
static void release_before(mt7921u_rx_pool_t *pool, mt7921u_rx_tid_t *t, uint16_t seq)
{
    while (t->first != NIL && seq_less(pool->slots[t->first].meta.seq, seq)) {
        deliver(pool, tid_take_first(pool, t));
    }
    t->head_seq = seq;
}

/* Deliver the run of consecutive complete MSDUs that starts at the window head. */
static void release_in_order(mt7921u_rx_pool_t *pool, mt7921u_rx_tid_t *t)
{
    while (t->first != NIL && !seq_less(t->head_seq, pool->slots[t->first].meta.seq)) {
        mt7921u_rx_slot_t *slot = tid_take_first(pool, t);
        if (slot->meta.seq != t->head_seq) {
            mt7921u_rx_pool_free(pool, slot); /* duplicate of an MSDU just delivered */
            continue;
        }
        const bool complete = !slot->meta.is_amsdu || slot->meta.amsdu_last;
        deliver(pool, slot);
        if (complete) {
            t->head_seq = (uint16_t)((t->head_seq + 1u) & SEQ_MASK);
        }
    }
}

/*
 * The chip delivers the subframes of an A-MSDU back to back, so a frame with another number ends
 * one whose last subframe was lost or not marked. Without this the window would wait for it.
 */
static void close_amsdu(mt7921u_rx_pool_t *pool, mt7921u_rx_tid_t *t)
{
    t->amsdu_open = false;
    if (t->head_seq == t->amsdu_seq) {
        t->head_seq = (uint16_t)((t->head_seq + 1u) & SEQ_MASK);
        release_in_order(pool, t);
        return;
    }
    mt7921u_rx_slot_t *last = NULL;
    for (uint16_t i = t->first; i != NIL; i = pool->slots[i].next) {
        if (pool->slots[i].meta.seq == t->amsdu_seq) {
            last = &pool->slots[i];
        }
    }
    if (last != NULL) {
        last->meta.amsdu_last = true;
    }
}

void mt7921u_rx_pool_input(mt7921u_rx_pool_t *pool, mt7921u_rx_slot_t *slot, uint64_t now_ms)
{
    if (pool == NULL || slot == NULL) {
        return;
    }
    const mt7921u_rx_meta_t *m = &slot->meta;
    mt7921u_rx_tid_t *t = (m->reorder && !m->is_multicast && m->tid < MT_RX_NUM_TIDS) ? &pool->tids[m->tid] : NULL;
    if (t == NULL || !t->active) {
        deliver(pool, slot);
        return;
    }

    if (t->amsdu_open && m->seq != t->amsdu_seq) {
        close_amsdu(pool, t);
    }
    if (seq_less(m->seq, t->head_seq)) {
        if (!t->started) {
            deliver(pool, slot); /* sent before the session began */
        } else {
            mt7921u_rx_pool_free(pool, slot); /* already delivered, or given up on */
        }
        return;
    }
    t->started = true;
    t->amsdu_open = m->is_amsdu && !m->amsdu_last;
    t->amsdu_seq = m->seq;
    if (seq_sub(m->seq, t->head_seq) >= t->win_size) {
        release_before(pool, t, (uint16_t)((m->seq + 1u - t->win_size) & SEQ_MASK));
    }

    /* Insert behind frames with the same or an older number. */
    const uint16_t idx = slot_index(pool, slot);
    uint16_t *link = &t->first;
    if (*link == NIL) {
        t->oldest_ms = now_ms;
    }
    const mt7921u_rx_slot_t *prev = NULL;
    while (*link != NIL && !seq_less(m->seq, pool->slots[*link].meta.seq)) {
        prev = &pool->slots[*link];
        link = &pool->slots[*link].next;
    }
    if (prev != NULL && prev->meta.seq == m->seq && (!prev->meta.is_amsdu || prev->meta.amsdu_last)) {
        mt7921u_rx_pool_free(pool, slot); /* that MSDU is already waiting here */
        return;
    }
    slot->next = *link;
    *link = idx;

    const uint16_t head_before = t->head_seq;
    release_in_order(pool, t);
    if (t->head_seq != head_before) {
        t->oldest_ms = now_ms;
    }

    /* Never let buffered frames starve reception. */
    if (pool->free_first == NIL && t->first != NIL) {
        const uint16_t seq = pool->slots[t->first].meta.seq;
        release_before(pool, t, seq);
        release_in_order(pool, t);
    }
}

const mt7921u_rx_slot_t *mt7921u_rx_pool_peek(const mt7921u_rx_pool_t *pool)
{
    return (pool != NULL && pool->ready_first != NIL) ? &pool->slots[pool->ready_first] : NULL;
}

void mt7921u_rx_pool_pop(mt7921u_rx_pool_t *pool)
{
    if (pool == NULL || pool->ready_first == NIL) {
        return;
    }
    mt7921u_rx_slot_t *slot = &pool->slots[pool->ready_first];
    pool->ready_first = slot->next;
    if (pool->ready_first == NIL) {
        pool->ready_last = NIL;
    }
    pool->ready_count--;
    mt7921u_rx_pool_free(pool, slot);
}

void mt7921u_rx_pool_ba_stop(mt7921u_rx_pool_t *pool, uint8_t tid)
{
    if (pool == NULL || tid >= MT_RX_NUM_TIDS) {
        return;
    }
    mt7921u_rx_tid_t *t = &pool->tids[tid];
    while (t->first != NIL) {
        deliver(pool, tid_take_first(pool, t));
    }
    t->active = false;
    t->started = false;
    t->amsdu_open = false;
}

void mt7921u_rx_pool_bar(mt7921u_rx_pool_t *pool, uint8_t tid, uint16_t ssn)
{
    if (pool == NULL || tid >= MT_RX_NUM_TIDS || !pool->tids[tid].active) {
        return;
    }
    mt7921u_rx_tid_t *t = &pool->tids[tid];
    ssn &= SEQ_MASK;
    if (seq_less(t->head_seq, ssn)) { /* never backwards */
        release_before(pool, t, ssn);
        release_in_order(pool, t);
    }
}

void mt7921u_rx_pool_ba_start(mt7921u_rx_pool_t *pool, uint8_t tid, uint16_t ssn, uint16_t win_size)
{
    if (pool == NULL || tid >= MT_RX_NUM_TIDS || win_size == 0u) {
        return;
    }
    mt7921u_rx_pool_ba_stop(pool, tid);
    mt7921u_rx_tid_t *t = &pool->tids[tid];
    t->active = true;
    t->head_seq = (uint16_t)(ssn & SEQ_MASK);
    t->win_size = win_size;
}

bool mt7921u_rx_pool_holds(const mt7921u_rx_pool_t *pool)
{
    for (uint32_t i = 0u; pool != NULL && i < MT_RX_NUM_TIDS; i++) {
        if (pool->tids[i].first != NIL) {
            return true;
        }
    }
    return false;
}

bool mt7921u_rx_pool_tick(mt7921u_rx_pool_t *pool, uint64_t now_ms)
{
    if (pool == NULL) {
        return false;
    }
    const uint32_t before = pool->ready_count;
    for (uint32_t i = 0u; i < MT_RX_NUM_TIDS; i++) {
        mt7921u_rx_tid_t *t = &pool->tids[i];
        const uint64_t timeout = (i >= 4u) ? MT_RX_REORDER_TIMEOUT_AV_MS : MT_RX_REORDER_TIMEOUT_MS;
        if (t->first != NIL && now_ms - t->oldest_ms >= timeout) {
            release_before(pool, t, pool->slots[t->first].meta.seq);
            release_in_order(pool, t);
            t->oldest_ms = now_ms;
        }
    }
    return pool->ready_count != before;
}

void mt7921u_rx_pool_set_pairwise_key(mt7921u_rx_pool_t *pool, uint64_t rsc)
{
    if (pool != NULL) {
        for (uint32_t i = 0u; i < MT_RX_NUM_TIDS; i++) {
            pool->pairwise_pn[i] = rsc;
        }
        pool->pairwise_mgmt_pn = rsc;
    }
}

void mt7921u_rx_pool_set_group_key(mt7921u_rx_pool_t *pool, uint8_t key_id, uint64_t rsc)
{
    for (uint32_t i = 0u; pool != NULL && i < MT_RX_NUM_TIDS; i++) {
        pool->group_pn[key_id & 3u][i] = rsc;
    }
}

void mt7921u_rx_pool_set_igtk(mt7921u_rx_pool_t *pool, uint8_t key_id, uint64_t rsc)
{
    if (pool != NULL && (key_id == 4u || key_id == 5u)) {
        pool->igtk_pn[key_id - 4u] = rsc;
    }
}

bool mt7921u_rx_pool_mgmt_is_protected(
    mt7921u_rx_pool_t *pool,
    const mt7921u_rxd_info_t *info,
    const uint8_t *frame,
    size_t len
)
{
    uint64_t *last = NULL;
    uint64_t pn = 0u;

    if (pool == NULL || info == NULL || frame == NULL) {
        return false;
    }
    if (info->decrypted) {
        if (!info->has_pn) {
            return true;
        }
        last = &pool->pairwise_mgmt_pn;
        pn = info->pn;
    } else if (info->bip_verified && len >= 24u + 18u) {
        /* Management MIC element at the end: ID 76, length 16, key ID, number, MIC */
        const uint8_t *mme = frame + len - 18u;
        const uint16_t key_id = mt_get_le16(mme + 2u);
        if (mme[0] != 76u || mme[1] != 16u || (key_id != 4u && key_id != 5u)) {
            return false;
        }
        last = &pool->igtk_pn[key_id - 4u];
        pn = (uint64_t)mt_get_le32(mme + 4u) | ((uint64_t)mt_get_le16(mme + 8u) << 32u);
    } else {
        return false;
    }
    if (pn <= *last) {
        pool->replays++;
        return false;
    }
    *last = pn;
    return true;
}
