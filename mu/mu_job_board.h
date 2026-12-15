#pragma once
#ifndef MU_JOB_BOARD_H
#define MU_JOB_BOARD_H

/*
 * mu_job_board.h — station slot reservation pool and staged order/job board.
 *
 * WHY THIS EXISTS: Tycoon/idle simulations (customer -> order -> chef/waiter ->
 * station -> delivery) need finite-capacity station reservations so workers do
 * not dogpile one station, plus generational job handles across stages.
 * Keeping separate dense arrays per stage (pending, active, ready) lets the
 * progress tick touch ONLY active jobs without scanning idle/free slots.
 */

#include "mu_common.h"

MU_BEGIN_EXTERN_C

#define MU_JOB_INVALID UINT64_MAX
#define MU_JOB_NO_WORKER UINT32_MAX

typedef uint64_t mu_job_id;

typedef enum mu_job_stage {
    MU_JOB_STAGE_FREE    = 0u,
    MU_JOB_STAGE_PENDING = 1u,
    MU_JOB_STAGE_ACTIVE  = 2u,
    MU_JOB_STAGE_READY   = 3u
} mu_job_stage;

typedef struct mu_slot_pool {
    uint16_t* cap;
    uint16_t* used;
    uint32_t  count;
    uint32_t  owned;
} mu_slot_pool;

typedef struct mu_job_board {
    /* Job SoA storage indexed by slot [0, cap) */
    uint32_t* gen;
    uint32_t* target_id;
    uint32_t* owner_id;
    uint32_t* worker_id;
    uint32_t* priority;
    uint32_t* seq;
    float*    progress;
    float*    duration;
    uint32_t* pos_in_stage;
    uint8_t*  stage;

    /* Dense stage lists & free-slot stack */
    uint32_t* pending_slots;
    uint32_t* active_slots;
    uint32_t* ready_slots;
    uint32_t* free_stack;

    uint32_t  pending_count;
    uint32_t  active_count;
    uint32_t  ready_count;
    uint32_t  free_top;
    uint32_t  next_seq;
    uint32_t  cap;
    uint32_t  owned;
} mu_job_board;

MU_INLINE mu_job_id mu_job_pack_id(uint32_t gen, uint32_t slot)
{
    return ((uint64_t)gen << 32u) | (uint64_t)slot;
}

MU_INLINE uint32_t mu_job_slot(mu_job_id id)
{
    return (uint32_t)(id & 0xFFFFFFFFu);
}

MU_INLINE uint32_t mu_job_gen(mu_job_id id)
{
    return (uint32_t)(id >> 32u);
}

/* ---------- mu_slot_pool ---------- */

MU_INLINE bool mu_slot_pool_init_static(mu_slot_pool* p,
                                        uint32_t count,
                                        uint16_t* cap_buf,
                                        uint16_t* used_buf)
{
    MU_ASSERT(p != NULL && count > 0u);
    p->cap = cap_buf;
    p->used = used_buf;
    p->count = count;
    p->owned = 0u;
    for (uint32_t i = 0u; i < count; ++i) {
        p->cap[i] = 1u;
        p->used[i] = 0u;
    }
    return true;
}

MU_INLINE bool mu_slot_pool_init(mu_slot_pool* p, uint32_t count)
{
    MU_ASSERT(p != NULL && count > 0u);
    p->cap = (uint16_t*)MU_MALLOC((size_t)count * sizeof(uint16_t));
    p->used = (uint16_t*)MU_MALLOC((size_t)count * sizeof(uint16_t));
    if (!p->cap || !p->used) {
        MU_FREE(p->cap);
        MU_FREE(p->used);
        return false;
    }
    p->count = count;
    p->owned = 1u;
    for (uint32_t i = 0u; i < count; ++i) {
        p->cap[i] = 1u;
        p->used[i] = 0u;
    }
    return true;
}

MU_INLINE void mu_slot_pool_destroy(mu_slot_pool* p)
{
    if (p->owned) {
        MU_FREE(p->cap);
        MU_FREE(p->used);
    }
    p->cap = NULL;
    p->used = NULL;
    p->count = 0u;
    p->owned = 0u;
}

MU_INLINE void mu_slot_set_cap(mu_slot_pool* p, uint32_t station_id, uint16_t cap)
{
    MU_ASSERT(station_id < p->count);
    p->cap[station_id] = cap;
}

MU_INLINE bool mu_slot_has_free(const mu_slot_pool* p, uint32_t station_id)
{
    MU_ASSERT(station_id < p->count);
    return p->used[station_id] < p->cap[station_id];
}

MU_INLINE bool mu_slot_reserve(mu_slot_pool* p, uint32_t station_id)
{
    MU_ASSERT(station_id < p->count);
    if (p->used[station_id] >= p->cap[station_id])
        return false;
    ++p->used[station_id];
    return true;
}

MU_INLINE void mu_slot_release(mu_slot_pool* p, uint32_t station_id)
{
    MU_ASSERT(station_id < p->count);
    MU_ASSERT(p->used[station_id] > 0u);
    --p->used[station_id];
}

/* ---------- mu_job_board ---------- */

MU_INLINE void mu_job_board_clear(mu_job_board* jb)
{
    jb->pending_count = 0u;
    jb->active_count = 0u;
    jb->ready_count = 0u;
    jb->free_top = jb->cap;
    jb->next_seq = 1u;
    for (uint32_t i = 0u; i < jb->cap; ++i) {
        jb->gen[i] = 1u;
        jb->stage[i] = (uint8_t)MU_JOB_STAGE_FREE;
        jb->free_stack[i] = jb->cap - 1u - i;
    }
}

MU_INLINE bool mu_job_board_init(mu_job_board* jb, uint32_t cap)
{
    MU_ASSERT(jb != NULL && cap > 0u);
    jb->gen = (uint32_t*)MU_MALLOC((size_t)cap * sizeof(uint32_t));
    jb->target_id = (uint32_t*)MU_MALLOC((size_t)cap * sizeof(uint32_t));
    jb->owner_id = (uint32_t*)MU_MALLOC((size_t)cap * sizeof(uint32_t));
    jb->worker_id = (uint32_t*)MU_MALLOC((size_t)cap * sizeof(uint32_t));
    jb->priority = (uint32_t*)MU_MALLOC((size_t)cap * sizeof(uint32_t));
    jb->seq = (uint32_t*)MU_MALLOC((size_t)cap * sizeof(uint32_t));
    jb->progress = (float*)MU_MALLOC((size_t)cap * sizeof(float));
    jb->duration = (float*)MU_MALLOC((size_t)cap * sizeof(float));
    jb->pos_in_stage = (uint32_t*)MU_MALLOC((size_t)cap * sizeof(uint32_t));
    jb->stage = (uint8_t*)MU_MALLOC((size_t)cap * sizeof(uint8_t));
    jb->pending_slots = (uint32_t*)MU_MALLOC((size_t)cap * sizeof(uint32_t));
    jb->active_slots = (uint32_t*)MU_MALLOC((size_t)cap * sizeof(uint32_t));
    jb->ready_slots = (uint32_t*)MU_MALLOC((size_t)cap * sizeof(uint32_t));
    jb->free_stack = (uint32_t*)MU_MALLOC((size_t)cap * sizeof(uint32_t));

    if (!jb->gen || !jb->target_id || !jb->owner_id || !jb->worker_id ||
        !jb->priority || !jb->seq || !jb->progress || !jb->duration ||
        !jb->pos_in_stage || !jb->stage || !jb->pending_slots ||
        !jb->active_slots || !jb->ready_slots || !jb->free_stack) {
        MU_FREE(jb->gen);
        MU_FREE(jb->target_id);
        MU_FREE(jb->owner_id);
        MU_FREE(jb->worker_id);
        MU_FREE(jb->priority);
        MU_FREE(jb->seq);
        MU_FREE(jb->progress);
        MU_FREE(jb->duration);
        MU_FREE(jb->pos_in_stage);
        MU_FREE(jb->stage);
        MU_FREE(jb->pending_slots);
        MU_FREE(jb->active_slots);
        MU_FREE(jb->ready_slots);
        MU_FREE(jb->free_stack);
        return false;
    }
    jb->cap = cap;
    jb->owned = 1u;
    mu_job_board_clear(jb);
    return true;
}

MU_INLINE void mu_job_board_destroy(mu_job_board* jb)
{
    if (jb->owned) {
        MU_FREE(jb->gen);
        MU_FREE(jb->target_id);
        MU_FREE(jb->owner_id);
        MU_FREE(jb->worker_id);
        MU_FREE(jb->priority);
        MU_FREE(jb->seq);
        MU_FREE(jb->progress);
        MU_FREE(jb->duration);
        MU_FREE(jb->pos_in_stage);
        MU_FREE(jb->stage);
        MU_FREE(jb->pending_slots);
        MU_FREE(jb->active_slots);
        MU_FREE(jb->ready_slots);
        MU_FREE(jb->free_stack);
    }
    jb->cap = 0u;
    jb->owned = 0u;
}

MU_INLINE bool mu_job_valid(const mu_job_board* jb, mu_job_id id)
{
    if (id == MU_JOB_INVALID)
        return false;
    uint32_t slot = mu_job_slot(id);
    if (slot >= jb->cap)
        return false;
    return jb->stage[slot] != (uint8_t)MU_JOB_STAGE_FREE && jb->gen[slot] == mu_job_gen(id);
}

MU_INLINE void mu_job__detach_stage(mu_job_board* jb, uint32_t slot)
{
    uint32_t* arr = NULL;
    uint32_t* cnt = NULL;
    uint8_t st = jb->stage[slot];
    if (st == (uint8_t)MU_JOB_STAGE_PENDING) {
        arr = jb->pending_slots;
        cnt = &jb->pending_count;
    } else if (st == (uint8_t)MU_JOB_STAGE_ACTIVE) {
        arr = jb->active_slots;
        cnt = &jb->active_count;
    } else {
        arr = jb->ready_slots;
        cnt = &jb->ready_count;
    }

    uint32_t pos = jb->pos_in_stage[slot];
    uint32_t last = --(*cnt);
    if (pos != last) {
        uint32_t moved_slot = arr[last];
        arr[pos] = moved_slot;
        jb->pos_in_stage[moved_slot] = pos;
    }
}

MU_INLINE mu_job_id mu_job_post(mu_job_board* jb,
                                uint32_t target_id,
                                uint32_t owner_id,
                                uint32_t priority,
                                float duration_s)
{
    if (jb->free_top == 0u)
        return MU_JOB_INVALID;
    uint32_t slot = jb->free_stack[--jb->free_top];
    jb->target_id[slot] = target_id;
    jb->owner_id[slot] = owner_id;
    jb->worker_id[slot] = MU_JOB_NO_WORKER;
    jb->priority[slot] = priority;
    jb->seq[slot] = jb->next_seq++;
    jb->progress[slot] = 0.0f;
    jb->duration[slot] = (duration_s < 0.0f) ? 0.0f : duration_s;

    uint32_t pos = jb->pending_count++;
    jb->pending_slots[pos] = slot;
    jb->pos_in_stage[slot] = pos;
    jb->stage[slot] = (uint8_t)MU_JOB_STAGE_PENDING;
    return mu_job_pack_id(jb->gen[slot], slot);
}

/* Claims the highest-priority (FIFO tiebreak) pending job for worker_id. */
MU_INLINE bool mu_job_claim_next(mu_job_board* jb, uint32_t worker_id, mu_job_id* out_id)
{
    if (jb->pending_count == 0u)
        return false;

    uint32_t best_pos = 0u;
    uint32_t best_slot = jb->pending_slots[0u];
    uint32_t best_prio = jb->priority[best_slot];
    uint32_t best_seq = jb->seq[best_slot];

    for (uint32_t i = 1u; i < jb->pending_count; ++i) {
        uint32_t s = jb->pending_slots[i];
        uint32_t p = jb->priority[s];
        uint32_t q = jb->seq[s];
        if (p > best_prio || (p == best_prio && q < best_seq)) {
            best_pos = i;
            best_slot = s;
            best_prio = p;
            best_seq = q;
        }
    }

    uint32_t last_pending = --jb->pending_count;
    if (best_pos != last_pending) {
        uint32_t moved = jb->pending_slots[last_pending];
        jb->pending_slots[best_pos] = moved;
        jb->pos_in_stage[moved] = best_pos;
    }

    uint32_t active_pos = jb->active_count++;
    jb->active_slots[active_pos] = best_slot;
    jb->pos_in_stage[best_slot] = active_pos;
    jb->stage[best_slot] = (uint8_t)MU_JOB_STAGE_ACTIVE;
    jb->worker_id[best_slot] = worker_id;

    if (out_id != NULL)
        *out_id = mu_job_pack_id(jb->gen[best_slot], best_slot);
    return true;
}

/* Advances ONLY active jobs; moves completed ones to ready and writes up to out_cap ids. */
MU_INLINE uint32_t mu_job_tick(mu_job_board* jb,
                               float dt,
                               mu_job_id* out_ready_ids,
                               uint32_t out_cap)
{
    uint32_t newly_ready = 0u;
    uint32_t i = 0u;
    while (i < jb->active_count) {
        uint32_t slot = jb->active_slots[i];
        float p = jb->progress[slot] + dt;
        if (p >= jb->duration[slot]) {
            jb->progress[slot] = jb->duration[slot];
            uint32_t last_active = --jb->active_count;
            if (i != last_active) {
                uint32_t moved = jb->active_slots[last_active];
                jb->active_slots[i] = moved;
                jb->pos_in_stage[moved] = i;
            }
            uint32_t ready_pos = jb->ready_count++;
            jb->ready_slots[ready_pos] = slot;
            jb->pos_in_stage[slot] = ready_pos;
            jb->stage[slot] = (uint8_t)MU_JOB_STAGE_READY;
            if (out_ready_ids != NULL && newly_ready < out_cap)
                out_ready_ids[newly_ready] = mu_job_pack_id(jb->gen[slot], slot);
            ++newly_ready;
        } else {
            jb->progress[slot] = p;
            ++i;
        }
    }
    return newly_ready;
}

/* Pops oldest ready job (lowest seq) and frees its slot, or returns false if none ready. */
MU_INLINE bool mu_job_take_ready(mu_job_board* jb,
                                 uint32_t* out_target_id,
                                 uint32_t* out_owner_id,
                                 uint32_t* out_worker_id)
{
    if (jb->ready_count == 0u)
        return false;

    uint32_t best_pos = 0u;
    uint32_t best_slot = jb->ready_slots[0u];
    uint32_t best_seq = jb->seq[best_slot];
    for (uint32_t i = 1u; i < jb->ready_count; ++i) {
        uint32_t s = jb->ready_slots[i];
        if (jb->seq[s] < best_seq) {
            best_pos = i;
            best_slot = s;
            best_seq = jb->seq[s];
        }
    }

    if (out_target_id)
        *out_target_id = jb->target_id[best_slot];
    if (out_owner_id)
        *out_owner_id = jb->owner_id[best_slot];
    if (out_worker_id)
        *out_worker_id = jb->worker_id[best_slot];

    uint32_t last_ready = --jb->ready_count;
    if (best_pos != last_ready) {
        uint32_t moved = jb->ready_slots[last_ready];
        jb->ready_slots[best_pos] = moved;
        jb->pos_in_stage[moved] = best_pos;
    }

    jb->stage[best_slot] = (uint8_t)MU_JOB_STAGE_FREE;
    ++jb->gen[best_slot];
    if (jb->gen[best_slot] == 0u)
        jb->gen[best_slot] = 1u;
    jb->free_stack[jb->free_top++] = best_slot;
    return true;
}

/* Releases/cancels any valid job from any stage and bumps its generation. */
MU_INLINE bool mu_job_release(mu_job_board* jb, mu_job_id id)
{
    if (!mu_job_valid(jb, id))
        return false;
    uint32_t slot = mu_job_slot(id);
    mu_job__detach_stage(jb, slot);
    jb->stage[slot] = (uint8_t)MU_JOB_STAGE_FREE;
    ++jb->gen[slot];
    if (jb->gen[slot] == 0u)
        jb->gen[slot] = 1u;
    jb->free_stack[jb->free_top++] = slot;
    return true;
}

MU_END_EXTERN_C

#endif /* MU_JOB_BOARD_H */
