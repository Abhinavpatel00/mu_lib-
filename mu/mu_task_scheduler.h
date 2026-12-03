#pragma once

/*
    mu_task_scheduler.h
    ---------------------------------------------------------------------------
    Standalone C99 single-header work-stealing task scheduler.

    Architecture (Data-Oriented / Lock-Free):
    - Fixed 64B cache-line-aligned slot pool with ABA-tagged lock-free stack
      (0 heap allocations on submit/complete).
    - Bounded lock-free Vyukov MPMC priority injector rings (HIGH/NORMAL/LOW)
      for external submissions & dependency fan-outs.
    - Per-worker 64B-padded Chase-Lev work-stealing deques (owner LIFO pop,
      thief FIFO steal) running on persistent mu_thread_system workers.
    - Intrusive O(1) waiter lists inside mu_sched_counter (zero global pending
      list scan on dependency resolution).
    - Zero-alloc stack-based parallel_for with coarse range decomposition and
      worker assist on nested waits.

    Group/counter rule:
    - Counter increments when task is submitted with completion_counter.
    - Counter decrements when that task finishes.
    - Waiting on counter/group == waiting for all associated tasks.
    ---------------------------------------------------------------------------
*/

#include "mu_macros.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "mu_thread_system.h"

#ifdef __cplusplus
extern "C" {
#endif

#ifndef MU_SCHED_SLOT_CAPACITY
#  define MU_SCHED_SLOT_CAPACITY 4096u
#endif
#ifndef MU_SCHED_DEQUE_CAPACITY
#  define MU_SCHED_DEQUE_CAPACITY 512u
#endif

#define MU_SCHED_NIL 0xFFFFFFFFu

MU_STATIC_ASSERT(MU_IS_POW2(MU_SCHED_SLOT_CAPACITY),
                 "MU_SCHED_SLOT_CAPACITY must be a power of two");
MU_STATIC_ASSERT(MU_IS_POW2(MU_SCHED_DEQUE_CAPACITY),
                 "MU_SCHED_DEQUE_CAPACITY must be a power of two");

/* ------------------------------------------------------------------------- */
/* Wait counter / task group                                                  */
/* ------------------------------------------------------------------------- */

typedef struct mu_task_scheduler mu_task_scheduler;

MU_INLINE bool mu_sched_assist(mu_task_scheduler* s);
MU_INLINE bool mu_sched_wait_idle_timeout(mu_task_scheduler* s, uint32_t timeout_ms);
MU_INLINE void mu_sched_wait_idle(mu_task_scheduler* s);

typedef struct mu_sched_counter {
    mu_ts_atomic32_t value;
    mu_ts_mutex      mutex;
    mu_ts_cond       condition_zero;
    mu_ts_atomic64_t owner;     /* scheduler this counter was first used with */
    uint32_t         wait_head; /* intrusive list of dependent slot indices   */
    uint32_t         wait_tail;
    bool             initialized;
} mu_sched_counter;

typedef mu_sched_counter mu_sched_group;

MU_INLINE bool mu_sched_counter_init(mu_sched_counter* c, uint32_t initial)
{
    if (!c) return false;
    memset(c, 0, sizeof(*c));
    c->wait_head = MU_SCHED_NIL;
    c->wait_tail = MU_SCHED_NIL;

    if (!mu_ts_mutex_init(&c->mutex)) return false;
    if (!mu_ts_cond_init(&c->condition_zero)) {
        mu_ts_mutex_exit(&c->mutex);
        return false;
    }

    mu_ts_atomic32_store_relaxed(&c->value, initial);
    c->initialized = true;
    return true;
}

MU_INLINE void mu_sched_counter_exit(mu_sched_counter* c)
{
    if (!c || !c->initialized) return;
    mu_ts_cond_exit(&c->condition_zero);
    mu_ts_mutex_exit(&c->mutex);
    c->wait_head   = MU_SCHED_NIL;
    c->wait_tail   = MU_SCHED_NIL;
    c->initialized = false;
}

MU_INLINE uint32_t mu_sched_counter_get(mu_sched_counter* c)
{
    if (!c || !c->initialized) return 0;
    return mu_ts_atomic32_load_relaxed(&c->value);
}

MU_INLINE void mu_sched_counter_add(mu_sched_counter* c, uint32_t delta)
{
    if (!c || !c->initialized || delta == 0) return;
    (void)mu_ts_atomic32_add_relaxed(&c->value, (int32_t)delta);
}

MU_INLINE void mu_sched_counter_sub(mu_sched_counter* c, uint32_t delta);
MU_INLINE bool mu_sched__counter_sub_impl(mu_sched_counter* c, uint32_t delta, bool promote_dependents);

MU_INLINE bool mu_sched_counter_is_zero(mu_sched_counter* c)
{
    return mu_sched_counter_get(c) == 0;
}

MU_INLINE void mu_sched__counter_bind(mu_sched_counter* c, mu_task_scheduler* s)
{
    if (!c) return;

    uint64_t want = (uint64_t)(uintptr_t)s;
    uint64_t prev = mu_ts_atomic64_cas_relaxed(&c->owner, 0, want);
    (void)prev;
    MU_ASSERT(prev == 0 || prev == want);
}

MU_INLINE mu_task_scheduler* mu_sched__counter_owner(mu_sched_counter* c)
{
    if (!c) return NULL;
    return (mu_task_scheduler*)(uintptr_t)mu_ts_atomic64_load_acquire(&c->owner);
}

MU_INLINE bool mu_sched_counter_wait_timeout(mu_sched_counter* c, uint32_t timeout_ms);

MU_INLINE void mu_sched_counter_wait(mu_sched_counter* c)
{
    (void)mu_sched_counter_wait_timeout(c, UINT32_MAX);
}

/* Group aliases */
MU_INLINE bool mu_sched_group_init(mu_sched_group* g, uint32_t initial) { return mu_sched_counter_init(g, initial); }
MU_INLINE void mu_sched_group_exit(mu_sched_group* g) { mu_sched_counter_exit(g); }
MU_INLINE void mu_sched_group_wait(mu_sched_group* g) { mu_sched_counter_wait(g); }
MU_INLINE bool mu_sched_group_wait_timeout(mu_sched_group* g, uint32_t ms) { return mu_sched_counter_wait_timeout(g, ms); }
MU_INLINE uint32_t mu_sched_group_count(mu_sched_group* g) { return mu_sched_counter_get(g); }

/* ------------------------------------------------------------------------- */
/* Task scheduler types                                                       */
/* ------------------------------------------------------------------------- */

typedef enum mu_sched_priority {
    MU_SCHED_PRIORITY_HIGH   = 0,
    MU_SCHED_PRIORITY_NORMAL = 1,
    MU_SCHED_PRIORITY_LOW    = 2,
    MU_SCHED_PRIORITY_COUNT  = 3
} mu_sched_priority;

typedef void (*mu_sched_task_fn)(void* user, uint32_t worker_index);

typedef struct mu_sched_task_desc {
    mu_sched_task_fn  fn;
    void*             user;
    mu_sched_priority priority;
    mu_sched_counter* depends_on;
    mu_sched_counter* completion_counter;
} mu_sched_task_desc;

typedef struct mu_sched_init_desc {
    uint64_t    worker_count;
    const char* thread_name;
    bool        set_affinity_mask;
    uint64_t    affinity_mask[16];
    uint64_t    dispatch_limit;
} mu_sched_init_desc;

static const mu_sched_init_desc MU_SCHED_INIT_DESC_DEFAULT = {
    UINT64_MAX,
    "mu_sched",
    false,
    {0},
    0,
};

typedef struct MU_ALIGN(MU_CACHE_LINE_SIZE) mu_sched_slot {
    mu_sched_task_desc desc;
    mu_task_scheduler* scheduler;
    mu_atomic32_t      freelist_next; /* lock-free tagged freelist link */
    uint32_t           wait_next;     /* protected by dep->mutex        */
#if !defined(NDEBUG)
    uint32_t           generation;
#endif
} mu_sched_slot;

/* Chase-Lev lock-free work-stealing deque (owner bottom LIFO, thief top FIFO). */
typedef struct MU_ALIGN(MU_CACHE_LINE_SIZE) mu_sched_deque {
    MU_ALIGN(MU_CACHE_LINE_SIZE) mu_atomic64_t top;
    uint8_t _pad_top[MU_CACHE_LINE_SIZE - sizeof(mu_atomic64_t)];

    MU_ALIGN(MU_CACHE_LINE_SIZE) mu_atomic64_t bottom;
    uint8_t _pad_bot[MU_CACHE_LINE_SIZE - sizeof(mu_atomic64_t)];

    MU_ALIGN(MU_CACHE_LINE_SIZE) mu_atomic32_t ring[MU_SCHED_DEQUE_CAPACITY];
} mu_sched_deque;

typedef struct MU_ALIGN(MU_CACHE_LINE_SIZE) mu_sched_worker {
    mu_sched_deque     deque;
    mu_task_scheduler* sched;
    uint32_t           worker_index;
    uint32_t           steal_cursor;
} mu_sched_worker;

/* Vyukov bounded lock-free MPMC ring cell & queue. */
typedef struct mu_sched_mpmc_cell {
    mu_atomic64_t seq;
    uint32_t      slot_idx;
    uint32_t      _pad;
} mu_sched_mpmc_cell;

typedef struct MU_ALIGN(MU_CACHE_LINE_SIZE) mu_sched_mpmc {
    MU_ALIGN(MU_CACHE_LINE_SIZE) mu_atomic64_t enqueue_pos;
    uint8_t _pad_enq[MU_CACHE_LINE_SIZE - sizeof(mu_atomic64_t)];

    MU_ALIGN(MU_CACHE_LINE_SIZE) mu_atomic64_t dequeue_pos;
    uint8_t _pad_deq[MU_CACHE_LINE_SIZE - sizeof(mu_atomic64_t)];

    mu_sched_mpmc_cell* cells;
} mu_sched_mpmc;

typedef struct mu_sched_pool {
    mu_sched_slot* slots;
    MU_ALIGN(MU_CACHE_LINE_SIZE) mu_atomic64_t free_head; /* (tag << 32) | idx */
    uint8_t _pad_free[MU_CACHE_LINE_SIZE - sizeof(mu_atomic64_t)];
} mu_sched_pool;

struct mu_task_scheduler {
    mu_ts_handle     thread_system;
    uint64_t         worker_count;
    uint64_t         dispatch_limit;

    mu_sched_pool    pool;
    mu_sched_mpmc    injector[MU_SCHED_PRIORITY_COUNT];
    mu_sched_worker* workers;

    MU_ALIGN(MU_CACHE_LINE_SIZE) mu_atomic64_t inflight_count;
    mu_atomic32_t    idle_waiters;
    mu_ts_mutex      idle_mutex;
    mu_ts_cond       idle_cond;

    MU_ALIGN(MU_CACHE_LINE_SIZE) mu_atomic32_t worker_sleepers;
    mu_atomic32_t    shutting_down;
    mu_ts_mutex      wake_mutex;
    mu_ts_cond       wake_cond;

    MU_ALIGN(MU_CACHE_LINE_SIZE) mu_atomic32_t pfor_waiters;
    mu_ts_mutex      pfor_mutex;
    mu_ts_cond       pfor_cond;
};

/* ------------------------------------------------------------------------- */
/* Internal helpers                                                          */
/* ------------------------------------------------------------------------- */

MU_INLINE mu_sched_priority mu_sched__clamp_priority(mu_sched_priority p)
{
    if ((int)p < 0 || (int)p >= (int)MU_SCHED_PRIORITY_COUNT)
        return MU_SCHED_PRIORITY_NORMAL;
    return p;
}

MU_INLINE uint64_t mu_sched__pack_tag(uint32_t tag, uint32_t idx)
{
    return ((uint64_t)tag << 32) | (uint64_t)idx;
}

MU_INLINE uint32_t mu_sched__slot_alloc(mu_task_scheduler* s)
{
    mu_sched_pool* p = &s->pool;
    uint64_t old_val = mu_atomic64_load_acquire(&p->free_head);

    for (;;) {
        uint32_t idx = (uint32_t)(old_val & 0xFFFFFFFFu);
        if (idx == MU_SCHED_NIL)
            return MU_SCHED_NIL;

        uint32_t tag  = (uint32_t)(old_val >> 32);
        uint32_t next = mu_atomic32_load_relaxed(&p->slots[idx].freelist_next);
        uint64_t desired = mu_sched__pack_tag(tag + 1u, next);

        if (mu_atomic64_compare_exchange(&p->free_head, &old_val, desired)) {
#if !defined(NDEBUG)
            uint32_t generation = p->slots[idx].generation + 1u;
            memset(&p->slots[idx].desc, 0xCD, sizeof(p->slots[idx].desc));
            p->slots[idx].generation = generation;
#endif
            p->slots[idx].wait_next = MU_SCHED_NIL;
            return idx;
        }
    }
}

MU_INLINE void mu_sched__slot_free(mu_task_scheduler* s, uint32_t idx)
{
    mu_sched_pool* p = &s->pool;
    MU_ASSERT(idx < MU_SCHED_SLOT_CAPACITY);

    uint64_t old_val = mu_atomic64_load_relaxed(&p->free_head);
    for (;;) {
        uint32_t head = (uint32_t)(old_val & 0xFFFFFFFFu);
        uint32_t tag  = (uint32_t)(old_val >> 32);

        mu_atomic32_store_relaxed(&p->slots[idx].freelist_next, head);
        uint64_t desired = mu_sched__pack_tag(tag + 1u, idx);
        if (mu_atomic64_compare_exchange(&p->free_head, &old_val, desired))
            return;
    }
}

/* Chase-Lev deque push/pop (owner worker only) & steal (any thread). */
MU_INLINE bool mu_sched__deque_push(mu_sched_deque* d, uint32_t slot_idx)
{
    int64_t b = (int64_t)mu_atomic64_load_relaxed(&d->bottom);
    int64_t t = (int64_t)mu_atomic64_load_acquire(&d->top);
    if (b - t >= (int64_t)MU_SCHED_DEQUE_CAPACITY)
        return false;

    mu_atomic32_store_relaxed(&d->ring[(uint64_t)b & (MU_SCHED_DEQUE_CAPACITY - 1u)], slot_idx);
    mu_atomic64_store_release(&d->bottom, (uint64_t)(b + 1));
    return true;
}

MU_INLINE bool mu_sched__deque_pop(mu_sched_deque* d, uint32_t* out_slot)
{
    int64_t b = (int64_t)mu_atomic64_load_relaxed(&d->bottom) - 1;
    mu_atomic64_store_relaxed(&d->bottom, (uint64_t)b);
    mu_atomic_fence_seq_cst();

    int64_t t = (int64_t)mu_atomic64_load_relaxed(&d->top);
    if (t <= b) {
        uint32_t item = mu_atomic32_load_relaxed(
            &d->ring[(uint64_t)b & (MU_SCHED_DEQUE_CAPACITY - 1u)]);
        if (t == b) {
            uint64_t expected = (uint64_t)t;
            bool won = mu_atomic64_compare_exchange(&d->top, &expected, (uint64_t)(t + 1));
            mu_atomic64_store_relaxed(&d->bottom, (uint64_t)(b + 1));
            if (!won)
                return false;
        }
        *out_slot = item;
        return true;
    } else {
        mu_atomic64_store_relaxed(&d->bottom, (uint64_t)(b + 1));
        return false;
    }
}

MU_INLINE bool mu_sched__deque_steal(mu_sched_deque* d, uint32_t* out_slot)
{
    for (;;) {
        uint64_t t_u = mu_atomic64_load_acquire(&d->top);
        mu_atomic_fence_seq_cst();
        uint64_t b_u = mu_atomic64_load_acquire(&d->bottom);
        int64_t  t   = (int64_t)t_u;
        int64_t  b   = (int64_t)b_u;
        if (t >= b)
            return false;

        uint32_t item = mu_atomic32_load_relaxed(
            &d->ring[t_u & (MU_SCHED_DEQUE_CAPACITY - 1u)]);
        uint64_t expected = t_u;
        if (mu_atomic64_compare_exchange(&d->top, &expected, t_u + 1u)) {
            *out_slot = item;
            return true;
        }
        mu_cpu_relax();
    }
}

/* Vyukov lock-free bounded MPMC enqueue/dequeue. */
MU_INLINE bool mu_sched__mpmc_init(mu_sched_mpmc* q)
{
    q->cells = (mu_sched_mpmc_cell*)MU_CACHE_ALIGNED_MALLOC(
        (size_t)MU_SCHED_SLOT_CAPACITY * sizeof(mu_sched_mpmc_cell));
    if (!q->cells)
        return false;

    for (uint32_t i = 0; i < MU_SCHED_SLOT_CAPACITY; ++i) {
        mu_atomic64_init(&q->cells[i].seq, (uint64_t)i);
        q->cells[i].slot_idx = 0;
        q->cells[i]._pad     = 0;
    }
    mu_atomic64_init(&q->enqueue_pos, 0u);
    mu_atomic64_init(&q->dequeue_pos, 0u);
    return true;
}

MU_INLINE void mu_sched__mpmc_destroy(mu_sched_mpmc* q)
{
    if (q->cells) {
        MU_CACHE_ALIGNED_FREE(q->cells);
        q->cells = NULL;
    }
}

MU_INLINE void mu_sched__mpmc_push(mu_sched_mpmc* q, uint32_t slot_idx)
{
    const uint64_t mask = (uint64_t)(MU_SCHED_SLOT_CAPACITY - 1u);
    uint64_t pos = mu_atomic64_load_relaxed(&q->enqueue_pos);

    for (;;) {
        mu_sched_mpmc_cell* c   = &q->cells[pos & mask];
        uint64_t            seq = mu_atomic64_load_acquire(&c->seq);
        int64_t             dif = (int64_t)seq - (int64_t)pos;
        if (dif == 0) {
            if (mu_atomic64_compare_exchange(&q->enqueue_pos, &pos, pos + 1u)) {
                c->slot_idx = slot_idx;
                mu_atomic64_store_release(&c->seq, pos + 1u);
                return;
            }
        } else if (dif < 0) {
            /* Producer holds an allocated slot so queue cannot stay permanently full. */
            mu_cpu_relax();
            pos = mu_atomic64_load_relaxed(&q->enqueue_pos);
        } else {
            pos = mu_atomic64_load_relaxed(&q->enqueue_pos);
        }
    }
}

MU_INLINE bool mu_sched__mpmc_pop(mu_sched_mpmc* q, uint32_t* out_slot)
{
    const uint64_t mask = (uint64_t)(MU_SCHED_SLOT_CAPACITY - 1u);
    uint64_t pos = mu_atomic64_load_relaxed(&q->dequeue_pos);

    for (;;) {
        mu_sched_mpmc_cell* c   = &q->cells[pos & mask];
        uint64_t            seq = mu_atomic64_load_acquire(&c->seq);
        int64_t             dif = (int64_t)seq - (int64_t)(pos + 1u);
        if (dif == 0) {
            if (mu_atomic64_compare_exchange(&q->dequeue_pos, &pos, pos + 1u)) {
                *out_slot = c->slot_idx;
                mu_atomic64_store_release(&c->seq, pos + (uint64_t)MU_SCHED_SLOT_CAPACITY);
                return true;
            }
        } else if (dif < 0) {
            return false;
        } else {
            pos = mu_atomic64_load_relaxed(&q->dequeue_pos);
        }
    }
}

MU_INLINE bool mu_sched__has_work(const mu_task_scheduler* s)
{
    for (int p = 0; p < (int)MU_SCHED_PRIORITY_COUNT; ++p) {
        if (mu_atomic64_load_acquire(&s->injector[p].enqueue_pos) !=
            mu_atomic64_load_acquire(&s->injector[p].dequeue_pos))
            return true;
    }
    for (uint64_t w = 0; w < s->worker_count; ++w) {
        int64_t t = (int64_t)mu_atomic64_load_acquire(&s->workers[w].deque.top);
        int64_t b = (int64_t)mu_atomic64_load_acquire(&s->workers[w].deque.bottom);
        if (b > t)
            return true;
    }
    return false;
}

MU_INLINE void mu_sched__wake_workers(mu_task_scheduler* s, uint32_t count)
{
    mu_atomic_fence_seq_cst();
    if (MU_UNLIKELY(mu_atomic32_load_acquire(&s->worker_sleepers) > 0u)) {
        mu_ts_mutex_lock(&s->wake_mutex);
        if (count > 1u)
            mu_ts_cond_wake_all(&s->wake_cond);
        else
            mu_ts_cond_wake_one(&s->wake_cond);
        mu_ts_mutex_unlock(&s->wake_mutex);
    }
}

MU_INLINE bool mu_sched__pop_work(mu_task_scheduler* s, uint32_t self_idx, uint32_t* out_slot)
{
    /* 1. High-priority external work preempts normal local queues. */
    if (mu_sched__mpmc_pop(&s->injector[MU_SCHED_PRIORITY_HIGH], out_slot))
        return true;

    /* 2. Owner's own LIFO deque keeps parent/child data cache-hot. */
    if (self_idx < (uint32_t)s->worker_count) {
        if (mu_sched__deque_pop(&s->workers[self_idx].deque, out_slot))
            return true;
    }

    /* 3. Normal & Low global injectors. */
    if (mu_sched__mpmc_pop(&s->injector[MU_SCHED_PRIORITY_NORMAL], out_slot))
        return true;
    if (mu_sched__mpmc_pop(&s->injector[MU_SCHED_PRIORITY_LOW], out_slot))
        return true;

    /* 4. Steal FIFO from sibling workers. */
    uint32_t wc = (uint32_t)s->worker_count;
    if (wc > 1u || (wc == 1u && self_idx >= wc)) {
        uint32_t start = (self_idx < wc)
                         ? (++s->workers[self_idx].steal_cursor % wc)
                         : 0u;
        for (uint32_t k = 0; k < wc; ++k) {
            uint32_t victim = (start + k) % wc;
            if (victim == self_idx)
                continue;
            if (mu_sched__deque_steal(&s->workers[victim].deque, out_slot))
                return true;
        }
    }

    return false;
}

MU_INLINE void mu_sched__run_slot(mu_task_scheduler* s, uint32_t idx, uint32_t worker_index)
{
    mu_sched_slot*    slot = &s->pool.slots[idx];
    mu_sched_task_fn  fn   = slot->desc.fn;
    void*             user = slot->desc.user;
    mu_sched_counter* cc   = slot->desc.completion_counter;

    if (fn)
        fn(user, worker_index);

    /* Free the slot BEFORE decrementing counters/inflight so inflight == 0
       means every slot has already returned to the free pool. */
    mu_sched__slot_free(s, idx);

    if (cc)
        (void)mu_sched__counter_sub_impl(cc, 1u, true);

    uint64_t prev_inf = mu_atomic64_fetch_add(&s->inflight_count, (uint64_t)-1);
    if (MU_UNLIKELY(prev_inf == 1u)) {
        mu_atomic_fence_seq_cst();
        if (MU_UNLIKELY(mu_atomic32_load_acquire(&s->idle_waiters) > 0u)) {
            mu_ts_mutex_lock(&s->idle_mutex);
            mu_ts_cond_wake_all(&s->idle_cond);
            mu_ts_mutex_unlock(&s->idle_mutex);
        }
    }
}

MU_INLINE void mu_sched__enqueue_single(mu_task_scheduler* s,
                                        uint32_t idx,
                                        mu_sched_priority prio,
                                        bool allow_wake)
{
    if (MU_UNLIKELY(s->worker_count == 0)) {
        mu_sched__mpmc_push(&s->injector[prio], idx);
        return;
    }

    uint64_t wid = mu_ts__worker_id(s->thread_system);
    if (wid != 0 && prio != MU_SCHED_PRIORITY_HIGH) {
        mu_sched_worker* w = &s->workers[wid - 1u];
        if (mu_sched__deque_push(&w->deque, idx)) {
            int64_t depth = (int64_t)mu_atomic64_load_relaxed(&w->deque.bottom) -
                            (int64_t)mu_atomic64_load_relaxed(&w->deque.top);
            /* Only wake siblings when this worker already holds more than one local item,
               keeping serial dependency chains zero-syscall on a single worker. */
            if (allow_wake && depth > 1)
                mu_sched__wake_workers(s, 1u);
            return;
        }
    }

    mu_sched__mpmc_push(&s->injector[prio], idx);
    if (allow_wake)
        mu_sched__wake_workers(s, 1u);
}

MU_INLINE void mu_sched__dummy_drain(mu_task_scheduler* s)
{
    for (;;) {
        uint32_t idx = MU_SCHED_NIL;
        if (!mu_sched__mpmc_pop(&s->injector[MU_SCHED_PRIORITY_HIGH], &idx) &&
            !mu_sched__mpmc_pop(&s->injector[MU_SCHED_PRIORITY_NORMAL], &idx) &&
            !mu_sched__mpmc_pop(&s->injector[MU_SCHED_PRIORITY_LOW], &idx))
            break;
        mu_sched__run_slot(s, idx, UINT32_MAX);
    }
}

MU_INLINE void mu_sched__enqueue_list(mu_task_scheduler* s, uint32_t head)
{
    if (head == MU_SCHED_NIL)
        return;

    if (MU_UNLIKELY(s->worker_count == 0)) {
        uint32_t it = head;
        while (it != MU_SCHED_NIL) {
            uint32_t next = s->pool.slots[it].wait_next;
            s->pool.slots[it].wait_next = MU_SCHED_NIL;
            mu_sched__mpmc_push(&s->injector[s->pool.slots[it].desc.priority], it);
            it = next;
        }
        mu_sched__dummy_drain(s);
        return;
    }

    uint64_t wid = mu_ts__worker_id(s->thread_system);
    uint32_t next_of_head = s->pool.slots[head].wait_next;

    /* Fast serial handoff: single dependent woken inside a worker stays local. */
    if (wid != 0 && next_of_head == MU_SCHED_NIL) {
        mu_sched__enqueue_single(s, head, s->pool.slots[head].desc.priority, true);
        return;
    }

    uint32_t count = 0u;
    uint32_t it = head;
    while (it != MU_SCHED_NIL) {
        uint32_t next = s->pool.slots[it].wait_next;
        s->pool.slots[it].wait_next = MU_SCHED_NIL;
        mu_sched__mpmc_push(&s->injector[s->pool.slots[it].desc.priority], it);
        ++count;
        it = next;
    }
    mu_sched__wake_workers(s, count);
}

/* ------------------------------------------------------------------------- */
/* Counter completion (O(1) per dependent waiter promotion)                   */
/* ------------------------------------------------------------------------- */

MU_INLINE bool mu_sched__counter_sub_impl(mu_sched_counter* c, uint32_t delta, bool promote_dependents)
{
    if (!c || !c->initialized || delta == 0) return false;

    for (;;) {
        uint32_t old = mu_ts_atomic32_load_relaxed(&c->value);
        MU_ASSERT(old >= delta);
        uint32_t now = old - delta;

        if (now == 0) {
            mu_ts_mutex_lock(&c->mutex);
            if (mu_ts_atomic32_cas_relaxed(&c->value, old, 0u) != old) {
                mu_ts_mutex_unlock(&c->mutex);
                continue;
            }

            uint32_t wake_head = MU_SCHED_NIL;
            mu_task_scheduler* owner = NULL;
            if (promote_dependents) {
                wake_head    = c->wait_head;
                c->wait_head = MU_SCHED_NIL;
                c->wait_tail = MU_SCHED_NIL;
                owner        = mu_sched__counter_owner(c);
            }

            mu_ts_cond_wake_all(&c->condition_zero);
            mu_ts_mutex_unlock(&c->mutex);

            if (wake_head != MU_SCHED_NIL && owner)
                mu_sched__enqueue_list(owner, wake_head);

            return true;
        }

        if (mu_ts_atomic32_cas_relaxed(&c->value, old, now) == old)
            return false;
    }
}

MU_INLINE void mu_sched_counter_sub(mu_sched_counter* c, uint32_t delta)
{
    (void)mu_sched__counter_sub_impl(c, delta, true);
}

/* ------------------------------------------------------------------------- */
/* Worker loop & Assist                                                      */
/* ------------------------------------------------------------------------- */

MU_INLINE bool mu_sched__step_worker(mu_task_scheduler* s, uint32_t self_idx, uint32_t exec_worker_id)
{
    uint32_t idx;
    if (!mu_sched__pop_work(s, self_idx, &idx))
        return false;
    mu_sched__run_slot(s, idx, exec_worker_id);
    return true;
}

MU_INLINE void mu_sched__worker_loop(void* user, uint64_t thread_id)
{
    mu_task_scheduler* s  = (mu_task_scheduler*)user;
    uint32_t           wi = (thread_id != 0 && thread_id <= s->worker_count)
                          ? (uint32_t)(thread_id - 1u)
                          : 0u;

    for (;;) {
        if (mu_sched__step_worker(s, wi, wi))
            continue;

        if (mu_atomic32_load_acquire(&s->shutting_down) != 0u)
            break;

        bool found = false;
        for (uint32_t spin = 0; spin < 64u; ++spin) {
            mu_cpu_relax();
            if (mu_sched__step_worker(s, wi, wi)) {
                found = true;
                break;
            }
            if (mu_atomic32_load_acquire(&s->shutting_down) != 0u)
                return;
        }
        if (found)
            continue;

        mu_ts_mutex_lock(&s->wake_mutex);
        (void)mu_atomic32_fetch_add(&s->worker_sleepers, 1u);
        mu_atomic_fence_seq_cst();

        if (mu_atomic32_load_acquire(&s->shutting_down) != 0u) {
            (void)mu_atomic32_fetch_add(&s->worker_sleepers, (uint32_t)-1);
            mu_ts_mutex_unlock(&s->wake_mutex);
            break;
        }

        if (mu_sched__has_work(s)) {
            (void)mu_atomic32_fetch_add(&s->worker_sleepers, (uint32_t)-1);
            mu_ts_mutex_unlock(&s->wake_mutex);
            continue;
        }

        (void)mu_ts_cond_wait(&s->wake_cond, &s->wake_mutex, UINT32_MAX);
        (void)mu_atomic32_fetch_add(&s->worker_sleepers, (uint32_t)-1);
        mu_ts_mutex_unlock(&s->wake_mutex);
    }
}

/* ------------------------------------------------------------------------- */
/* Lifecycle & Submission                                                    */
/* ------------------------------------------------------------------------- */

MU_INLINE bool mu_sched_init(mu_task_scheduler** out_sched, const mu_sched_init_desc* in_desc)
{
    if (!out_sched) return false;
    *out_sched = NULL;

    mu_sched_init_desc        local_desc = MU_SCHED_INIT_DESC_DEFAULT;
    const mu_sched_init_desc* desc       = in_desc ? in_desc : &local_desc;

    mu_task_scheduler* s = (mu_task_scheduler*)MU_CACHE_ALIGNED_MALLOC(sizeof(mu_task_scheduler));
    if (!s) return false;
    memset(s, 0, sizeof(*s));

    s->pool.slots = (mu_sched_slot*)MU_CACHE_ALIGNED_MALLOC(
        (size_t)MU_SCHED_SLOT_CAPACITY * sizeof(mu_sched_slot));
    if (!s->pool.slots) {
        MU_CACHE_ALIGNED_FREE(s);
        return false;
    }
    memset(s->pool.slots, 0, (size_t)MU_SCHED_SLOT_CAPACITY * sizeof(mu_sched_slot));

    for (uint32_t i = 0; i < MU_SCHED_SLOT_CAPACITY; ++i) {
        s->pool.slots[i].scheduler = s;
        mu_atomic32_init(&s->pool.slots[i].freelist_next,
                         (i + 1u < MU_SCHED_SLOT_CAPACITY) ? (i + 1u) : MU_SCHED_NIL);
        s->pool.slots[i].wait_next = MU_SCHED_NIL;
    }
    mu_atomic64_init(&s->pool.free_head, mu_sched__pack_tag(0u, 0u));

    bool inj_ok = true;
    for (int p = 0; p < (int)MU_SCHED_PRIORITY_COUNT; ++p) {
        if (!mu_sched__mpmc_init(&s->injector[p])) {
            inj_ok = false;
            break;
        }
    }

    bool sync_ok = inj_ok &&
                   mu_ts_mutex_init(&s->idle_mutex) &&
                   mu_ts_cond_init(&s->idle_cond) &&
                   mu_ts_mutex_init(&s->wake_mutex) &&
                   mu_ts_cond_init(&s->wake_cond) &&
                   mu_ts_mutex_init(&s->pfor_mutex) &&
                   mu_ts_cond_init(&s->pfor_cond);

    if (!sync_ok) {
        mu_ts_cond_exit(&s->pfor_cond);
        mu_ts_mutex_exit(&s->pfor_mutex);
        mu_ts_cond_exit(&s->wake_cond);
        mu_ts_mutex_exit(&s->wake_mutex);
        mu_ts_cond_exit(&s->idle_cond);
        mu_ts_mutex_exit(&s->idle_mutex);
        for (int p = 0; p < (int)MU_SCHED_PRIORITY_COUNT; ++p)
            mu_sched__mpmc_destroy(&s->injector[p]);
        MU_CACHE_ALIGNED_FREE(s->pool.slots);
        MU_CACHE_ALIGNED_FREE(s);
        return false;
    }

    mu_ts_init_desc ts_desc = MU_TS_INIT_DESC_DEFAULT;
    ts_desc.thread_count      = desc->worker_count;
    ts_desc.thread_name       = desc->thread_name ? desc->thread_name : "mu_sched";
    ts_desc.set_affinity_mask = desc->set_affinity_mask;
    memcpy(ts_desc.affinity_mask, desc->affinity_mask, sizeof(ts_desc.affinity_mask));

    if (!mu_ts_init(&s->thread_system, &ts_desc)) {
        mu_ts_cond_exit(&s->pfor_cond);
        mu_ts_mutex_exit(&s->pfor_mutex);
        mu_ts_cond_exit(&s->wake_cond);
        mu_ts_mutex_exit(&s->wake_mutex);
        mu_ts_cond_exit(&s->idle_cond);
        mu_ts_mutex_exit(&s->idle_mutex);
        for (int p = 0; p < (int)MU_SCHED_PRIORITY_COUNT; ++p)
            mu_sched__mpmc_destroy(&s->injector[p]);
        MU_CACHE_ALIGNED_FREE(s->pool.slots);
        MU_CACHE_ALIGNED_FREE(s);
        return false;
    }

    {
        mu_ts_info info;
        mu_ts_get_info(s->thread_system, &info);
        s->worker_count = info.thread_count;
    }

    if (desc->dispatch_limit != 0)
        s->dispatch_limit = desc->dispatch_limit;
    else {
        uint64_t wc = s->worker_count ? s->worker_count : 1u;
        s->dispatch_limit = wc * 2u;
    }

    if (s->worker_count > 0) {
        s->workers = (mu_sched_worker*)MU_CACHE_ALIGNED_MALLOC(
            (size_t)s->worker_count * sizeof(mu_sched_worker));
        if (!s->workers) {
            mu_ts_exit(&s->thread_system, &MU_TS_EXIT_DESC_DEFAULT);
            mu_ts_cond_exit(&s->pfor_cond);
            mu_ts_mutex_exit(&s->pfor_mutex);
            mu_ts_cond_exit(&s->wake_cond);
            mu_ts_mutex_exit(&s->wake_mutex);
            mu_ts_cond_exit(&s->idle_cond);
            mu_ts_mutex_exit(&s->idle_mutex);
            for (int p = 0; p < (int)MU_SCHED_PRIORITY_COUNT; ++p)
                mu_sched__mpmc_destroy(&s->injector[p]);
            MU_CACHE_ALIGNED_FREE(s->pool.slots);
            MU_CACHE_ALIGNED_FREE(s);
            return false;
        }
        memset(s->workers, 0, (size_t)s->worker_count * sizeof(mu_sched_worker));

        for (uint64_t w = 0; w < s->worker_count; ++w) {
            s->workers[w].sched        = s;
            s->workers[w].worker_index = (uint32_t)w;
            s->workers[w].steal_cursor = (uint32_t)w;
            mu_atomic64_init(&s->workers[w].deque.top, 0u);
            mu_atomic64_init(&s->workers[w].deque.bottom, 0u);
        }
        for (uint64_t w = 0; w < s->worker_count; ++w) {
            mu_ts_add_task(s->thread_system, mu_sched__worker_loop, s);
        }
    }

    *out_sched = s;
    return true;
}

MU_INLINE void mu_sched_exit(mu_task_scheduler** sched)
{
    if (!sched || !*sched) return;
    mu_task_scheduler* s = *sched;
    *sched = NULL;

    mu_sched_wait_idle(s);

    mu_ts_mutex_lock(&s->wake_mutex);
    mu_atomic32_store_release(&s->shutting_down, 1u);
    mu_ts_cond_wake_all(&s->wake_cond);
    mu_ts_mutex_unlock(&s->wake_mutex);

    mu_ts_wait_idle(s->thread_system);
    mu_ts_exit(&s->thread_system, &MU_TS_EXIT_DESC_DEFAULT);

    if (s->workers)
        MU_CACHE_ALIGNED_FREE(s->workers);

    mu_ts_cond_exit(&s->pfor_cond);
    mu_ts_mutex_exit(&s->pfor_mutex);
    mu_ts_cond_exit(&s->wake_cond);
    mu_ts_mutex_exit(&s->wake_mutex);
    mu_ts_cond_exit(&s->idle_cond);
    mu_ts_mutex_exit(&s->idle_mutex);

    for (int p = 0; p < (int)MU_SCHED_PRIORITY_COUNT; ++p)
        mu_sched__mpmc_destroy(&s->injector[p]);

    MU_CACHE_ALIGNED_FREE(s->pool.slots);
    MU_CACHE_ALIGNED_FREE(s);
}

MU_INLINE bool mu_sched_submit(mu_task_scheduler* s, const mu_sched_task_desc* desc)
{
    if (!s || !desc || !desc->fn) return false;

    uint32_t idx = mu_sched__slot_alloc(s);
    if (idx == MU_SCHED_NIL)
        return false;

    mu_sched_slot* slot = &s->pool.slots[idx];
    slot->desc          = *desc;
    slot->desc.priority = mu_sched__clamp_priority(slot->desc.priority);

    if (slot->desc.completion_counter) {
        mu_sched_counter_add(slot->desc.completion_counter, 1u);
        mu_sched__counter_bind(slot->desc.completion_counter, s);
    }

    if (slot->desc.depends_on)
        mu_sched__counter_bind(slot->desc.depends_on, s);

    (void)mu_atomic64_fetch_add(&s->inflight_count, 1u);

    if (slot->desc.depends_on) {
        mu_sched_counter* dep = slot->desc.depends_on;
        if (mu_ts_atomic32_load_acquire(&dep->value) != 0u) {
            mu_ts_mutex_lock(&dep->mutex);
            if (mu_ts_atomic32_load_relaxed(&dep->value) != 0u) {
                slot->wait_next = MU_SCHED_NIL;
                if (dep->wait_head == MU_SCHED_NIL) {
                    dep->wait_head = idx;
                    dep->wait_tail = idx;
                } else {
                    s->pool.slots[dep->wait_tail].wait_next = idx;
                    dep->wait_tail = idx;
                }
                mu_ts_mutex_unlock(&dep->mutex);
                return true;
            }
            mu_ts_mutex_unlock(&dep->mutex);
        }
    }

    mu_sched__enqueue_single(s, idx, slot->desc.priority, true);
    if (MU_UNLIKELY(s->worker_count == 0))
        mu_sched__dummy_drain(s);

    return true;
}

MU_INLINE bool mu_sched_submit_tasks(mu_task_scheduler* s,
                                     mu_sched_task_fn   fn,
                                     uint64_t           count,
                                     uint64_t           user_size,
                                     void*              user_array,
                                     mu_sched_priority  priority,
                                     mu_sched_counter*  depends_on,
                                     mu_sched_counter*  completion_counter)
{
    if (!s || !fn || count == 0) return false;

    uint8_t* users = (uint8_t*)user_array;
    for (uint64_t i = 0; i < count; ++i) {
        mu_sched_task_desc d;
        d.fn                 = fn;
        d.user               = users ? (void*)(users + i * user_size) : NULL;
        d.priority           = priority;
        d.depends_on         = depends_on;
        d.completion_counter = completion_counter;

        if (!mu_sched_submit(s, &d))
            return false;
    }

    return true;
}

MU_INLINE bool mu_sched_assist(mu_task_scheduler* s)
{
    if (!s) return false;

    uint64_t wid      = mu_ts__worker_id(s->thread_system);
    uint32_t self_idx = (wid != 0) ? (uint32_t)(wid - 1u) : UINT32_MAX;
    uint32_t exec_id  = (wid != 0) ? (uint32_t)(wid - 1u) : UINT32_MAX;

    return mu_sched__step_worker(s, self_idx, exec_id);
}

MU_INLINE bool mu_sched_counter_wait_timeout(mu_sched_counter* c, uint32_t timeout_ms)
{
    if (!c || !c->initialized) return true;

    mu_task_scheduler* owner = mu_sched__counter_owner(c);

    if (owner && mu_ts_is_worker_thread(owner->thread_system)) {
        uint64_t start = mu_ts__now_ms();

        for (;;) {
            while (mu_ts_atomic32_load_acquire(&c->value) != 0) {
                if (mu_sched_assist(owner)) continue;

                if (timeout_ms == 0) return false;
                if (timeout_ms != UINT32_MAX &&
                    mu_ts__now_ms() - start >= (uint64_t)timeout_ms)
                    return false;

                mu_ts_mutex_lock(&c->mutex);
                if (mu_ts_atomic32_load_relaxed(&c->value) != 0)
                    (void)mu_ts_cond_wait(&c->condition_zero, &c->mutex, 2u);
                mu_ts_mutex_unlock(&c->mutex);
            }

            mu_ts_mutex_lock(&c->mutex);
            bool zero = mu_ts_atomic32_load_relaxed(&c->value) == 0u;
            mu_ts_mutex_unlock(&c->mutex);

            if (zero) return true;
        }
    }

    mu_ts_mutex_lock(&c->mutex);

    uint32_t       elapsed  = 0u;
    const uint32_t slice_ms = 5u;

    while (mu_ts_atomic32_load_relaxed(&c->value) != 0) {
        if (timeout_ms == 0) {
            mu_ts_mutex_unlock(&c->mutex);
            return false;
        }

        if (timeout_ms == UINT32_MAX) {
            (void)mu_ts_cond_wait(&c->condition_zero, &c->mutex, UINT32_MAX);
            continue;
        }

        uint32_t wait_ms = (timeout_ms - elapsed < slice_ms) ? (timeout_ms - elapsed) : slice_ms;
        if (wait_ms == 0) {
            mu_ts_mutex_unlock(&c->mutex);
            return false;
        }

        (void)mu_ts_cond_wait(&c->condition_zero, &c->mutex, wait_ms);
        elapsed += wait_ms;
        if (elapsed >= timeout_ms && mu_ts_atomic32_load_relaxed(&c->value) != 0) {
            mu_ts_mutex_unlock(&c->mutex);
            return false;
        }
    }

    mu_ts_mutex_unlock(&c->mutex);
    return true;
}

MU_INLINE bool mu_sched_wait_idle_timeout(mu_task_scheduler* s, uint32_t timeout_ms)
{
    if (!s) return true;

    if (timeout_ms != 0 && mu_ts_is_worker_thread(s->thread_system)) {
        MU_ASSERT(!"mu_sched_wait_idle: a worker cannot wait for itself; use mu_sched_assist");
        return false;
    }

    if (mu_atomic64_load_acquire(&s->inflight_count) == 0u)
        return true;

    if (timeout_ms == 0)
        return false;

    uint64_t start = mu_ts__now_ms();

    mu_ts_mutex_lock(&s->idle_mutex);

    while (mu_atomic64_load_acquire(&s->inflight_count) != 0u) {
        uint32_t wait_ms = UINT32_MAX;
        if (timeout_ms != UINT32_MAX) {
            uint64_t elapsed = mu_ts__now_ms() - start;
            if (elapsed >= (uint64_t)timeout_ms) {
                mu_ts_mutex_unlock(&s->idle_mutex);
                return false;
            }
            uint64_t rem = (uint64_t)timeout_ms - elapsed;
            wait_ms = (rem > (uint64_t)UINT32_MAX) ? UINT32_MAX : (uint32_t)rem;
        }

        (void)mu_atomic32_fetch_add(&s->idle_waiters, 1u);
        mu_atomic_fence_seq_cst();
        if (mu_atomic64_load_acquire(&s->inflight_count) == 0u) {
            (void)mu_atomic32_fetch_add(&s->idle_waiters, (uint32_t)-1);
            break;
        }

        (void)mu_ts_cond_wait(&s->idle_cond, &s->idle_mutex, wait_ms);
        (void)mu_atomic32_fetch_add(&s->idle_waiters, (uint32_t)-1);
    }

    mu_ts_mutex_unlock(&s->idle_mutex);
    return true;
}

MU_INLINE void mu_sched_wait_idle(mu_task_scheduler* s)
{
    (void)mu_sched_wait_idle_timeout(s, UINT32_MAX);
}

MU_INLINE uint64_t mu_sched_worker_count(mu_task_scheduler* s)
{
    if (!s) return 0;
    return s->worker_count;
}

/* ------------------------------------------------------------------------- */
/* Zero-alloc Stack Parallel-For                                             */
/* ------------------------------------------------------------------------- */

typedef void (*mu_sched_parallel_for_fn)(uint32_t begin, uint32_t end, uint32_t worker_index, void* user);

#define MU_SCHED_PFOR_MAX_SLICES 64u

struct mu_sched_pfor_state;

typedef struct mu_sched_pfor_slice {
    struct mu_sched_pfor_state* state;
    uint32_t                    lo;
    uint32_t                    hi;
} mu_sched_pfor_slice;

typedef struct mu_sched_pfor_state {
    mu_sched_parallel_for_fn fn;
    void*                    user;
    mu_task_scheduler*       sched;
    uint32_t                 grain;
    mu_atomic32_t            active_tasks;
    mu_sched_pfor_slice      slices[MU_SCHED_PFOR_MAX_SLICES];
} mu_sched_pfor_state;

MU_INLINE void mu_sched__pfor_worker(void* user, uint32_t worker_index)
{
    mu_sched_pfor_slice* sl    = (mu_sched_pfor_slice*)user;
    mu_sched_pfor_state* st    = sl->state;
    mu_task_scheduler*   sched = st->sched;
    uint32_t             lo    = sl->lo;
    uint32_t             hi    = sl->hi;
    uint32_t             grain = st->grain;

    while (lo < hi) {
        uint32_t rem  = hi - lo;
        uint32_t step = (rem < grain) ? rem : grain;
        st->fn(lo, lo + step, worker_index, st->user);
        lo += step;
    }

    /* Notice: after decrementing active_tasks, caller may return and pop
       `st` from its stack immediately, so never touch `st` after fetch_add. */
    uint32_t prev = mu_atomic32_fetch_add(&st->active_tasks, (uint32_t)-1);
    if (prev == 1u) {
        mu_atomic_fence_seq_cst();
        if (MU_UNLIKELY(mu_atomic32_load_acquire(&sched->pfor_waiters) > 0u)) {
            mu_ts_mutex_lock(&sched->pfor_mutex);
            mu_ts_cond_wake_all(&sched->pfor_cond);
            mu_ts_mutex_unlock(&sched->pfor_mutex);
        }
    }
}

MU_INLINE bool mu_sched_parallel_for(mu_task_scheduler*       s,
                                     uint32_t                 begin,
                                     uint32_t                 end,
                                     uint32_t                 grain,
                                     mu_sched_priority        priority,
                                     mu_sched_parallel_for_fn fn,
                                     void*                    user)
{
    if (!s || !fn) return false;
    if (begin >= end) return true;
    if (grain == 0) grain = 1u;

    uint32_t total  = end - begin;
    uint32_t chunks = (total - 1u) / grain + 1u;

    if (s->worker_count == 0) {
        uint32_t pos = begin;
        while (pos < end) {
            uint32_t rem  = end - pos;
            uint32_t step = (rem < grain) ? rem : grain;
            fn(pos, pos + step, UINT32_MAX, user);
            pos += step;
        }
        return true;
    }

    uint64_t workers = s->worker_count;
    uint64_t target  = (workers == 1u) ? 1u : (workers * 4u);
    if (target > MU_SCHED_PFOR_MAX_SLICES)
        target = MU_SCHED_PFOR_MAX_SLICES;
    uint32_t launch = (chunks < (uint32_t)target) ? chunks : (uint32_t)target;
    if (launch == 0u) launch = 1u;

    mu_sched_pfor_state state;
    state.fn    = fn;
    state.user  = user;
    state.sched = s;
    state.grain = grain;
    mu_atomic32_init(&state.active_tasks, launch);

    uint32_t          base_chunks = chunks / launch;
    uint32_t          rem_chunks  = chunks % launch;
    uint32_t          cursor      = begin;
    mu_sched_priority p           = mu_sched__clamp_priority(priority);
    uint32_t          submitted   = 0u;

    for (uint32_t i = 0; i < launch; ++i) {
        uint32_t n_chunks = base_chunks + (i < rem_chunks ? 1u : 0u);
        uint64_t span64   = (uint64_t)n_chunks * (uint64_t)grain;
        uint32_t rem      = end - cursor;
        uint32_t slice_end = (span64 >= (uint64_t)rem) ? end : (cursor + (uint32_t)span64);

        state.slices[i].state = &state;
        state.slices[i].lo    = cursor;
        state.slices[i].hi    = slice_end;
        cursor                = slice_end;

        uint32_t idx = mu_sched__slot_alloc(s);
        if (idx == MU_SCHED_NIL) {
            /* Pool temporarily exhausted: run remaining [sl->lo, end) locally
               and drop unsubmitted active count. */
            uint32_t unsubmitted = launch - submitted;
            uint32_t prev = mu_atomic32_fetch_add(&state.active_tasks, (uint32_t)(0u - unsubmitted));
            (void)prev;

            uint32_t pos = state.slices[i].lo;
            while (pos < end) {
                uint32_t r2   = end - pos;
                uint32_t step = (r2 < grain) ? r2 : grain;
                fn(pos, pos + step, UINT32_MAX, user);
                pos += step;
            }
            break;
        }

        mu_sched_slot* slot = &s->pool.slots[idx];
        slot->desc.fn                 = mu_sched__pfor_worker;
        slot->desc.user               = &state.slices[i];
        slot->desc.priority           = p;
        slot->desc.depends_on         = NULL;
        slot->desc.completion_counter = NULL;
        (void)mu_atomic64_fetch_add(&s->inflight_count, 1u);

        mu_sched__mpmc_push(&s->injector[p], idx);
        ++submitted;
    }

    if (submitted > 0u)
        mu_sched__wake_workers(s, submitted);

    uint64_t wid = mu_ts__worker_id(s->thread_system);
    if (wid != 0) {
        uint32_t wi = (uint32_t)(wid - 1u);
        while (mu_atomic32_load_acquire(&state.active_tasks) != 0u) {
            if (!mu_sched__step_worker(s, wi, wi))
                mu_cpu_relax();
        }
        return true;
    }

    /* External caller: brief adaptive spin, then condvar wait (0 heap allocs). */
    for (uint32_t spin = 0; spin < 64u; ++spin) {
        if (mu_atomic32_load_acquire(&state.active_tasks) == 0u)
            return true;
        mu_cpu_relax();
    }

    if (mu_atomic32_load_acquire(&state.active_tasks) != 0u) {
        mu_ts_mutex_lock(&s->pfor_mutex);
        while (mu_atomic32_load_acquire(&state.active_tasks) != 0u) {
            (void)mu_atomic32_fetch_add(&s->pfor_waiters, 1u);
            mu_atomic_fence_seq_cst();
            if (mu_atomic32_load_acquire(&state.active_tasks) == 0u) {
                (void)mu_atomic32_fetch_add(&s->pfor_waiters, (uint32_t)-1);
                break;
            }
            (void)mu_ts_cond_wait(&s->pfor_cond, &s->pfor_mutex, UINT32_MAX);
            (void)mu_atomic32_fetch_add(&s->pfor_waiters, (uint32_t)-1);
        }
        mu_ts_mutex_unlock(&s->pfor_mutex);
    }

    return true;
}

#ifdef __cplusplus
}
#endif
