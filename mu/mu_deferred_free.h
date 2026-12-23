#pragma once
#ifndef MU_DEFERRED_FREE_H
#define MU_DEFERRED_FREE_H

#include "mu_common.h"

MU_BEGIN_EXTERN_C

/* ---------------------------------------------------------------------------
 * mu_deferred_free -- keyed retirement queue with an explicit completion clock.
 *
 * WHY
 * ---
 * Renderers, job systems and streaming code often cannot free an object the
 * moment the owner drops it: a GPU submission, a worker or another frame may
 * still hold a raw reference. This queue turns "wait until the clock passes the
 * object's retire value" into a constant-time push and a once-per-tick reap.
 *
 * The key is caller-defined and monotonic: a GPU timeline value, a frame
 * counter, a job completion counter, or any other increasing sequence. CPU
 * frame delay is just `push_after(q, current_frame, 3, ptr)`.
 *
 * LAYOUT
 * ------
 * One circular FIFO of `{ retire_value, ptr }` entries:
 *
 *     entries: [ k=40 ][ k=40 ][ k=42 ][ k=45 ][ free ][ free ]
 *                  ^head                    ^tail
 *
 * `push` appends at `tail`; keys must be non-decreasing so the queue stays
 * sorted by retire value. `reap(q, completed)` frees entries from `head` while
 * `retire_value <= completed` and stops at the first live entry. FIFO order is
 * preserved across wraparound and `reserve` growth.
 *
 * Push never allocates: if the ring is full it returns false. Callers grow at
 * a safe point with `reserve` (or size correctly at `init`).
 *
 * THREADING
 * ---------
 * Not internally synchronised. Typical use is one producer and one consumer /
 * reap point, or a caller-owned lock. For a lock-free handoff from another
 * thread use `mu_spsc_queue.h` (or another queue) and drain into this queue at
 * the safe point.
 *
 * CONTRACT
 * --------
 *   - `free_fn == NULL` means `MU_FREE(ptr)`.
 *   - `free_fn` runs during `reap`, `drain` and `destroy`.
 *   - Keys are non-decreasing: `push` rejects `retire_value` smaller than the
 *     live tail key (debug assert; release returns false). After the queue is
 *     emptied by `reap` or `drain`, any key may start a new run.
 *   - `push` rejects NULL pointers and a full ring; the queue is unchanged.
 *   - `push_after` rejects `current + delay` overflow instead of wrapping.
 *   - An entry is removed from the ring before its callback runs, so a
 *     callback may push new entries. It must not `reserve`, `drain`, `destroy`
 *     or re-`init` the same queue from inside a callback.
 *   - `reap` returns the number of entries released.
 *   - `drain` releases everything in FIFO order, keeps the allocation, and
 *     resets the queue to empty.
 *   - `destroy` drains, releases the entry storage, and leaves a zeroed queue
 *     safe to pass to `destroy` again.
 * --------------------------------------------------------------------------- */

typedef void (*mu_deferred_free_fn)(void* ptr, void* user);

typedef struct mu_deferred_free_entry
{
    uint64_t retire_value;
    void*    ptr;
} mu_deferred_free_entry;

typedef struct mu_deferred_free
{
    mu_deferred_free_entry* entries;
    mu_deferred_free_fn     free_fn;
    void*                   user;
    uint32_t                capacity;
    uint32_t                head;
    uint32_t                tail;
    uint32_t                count;
} mu_deferred_free;

MU_INLINE bool mu_deferred_free_init(mu_deferred_free* q, uint32_t capacity,
                                     mu_deferred_free_fn free_fn, void* user)
{
    if (!q)
        return false;

    q->entries  = NULL;
    q->free_fn  = free_fn;
    q->user     = user;
    q->capacity = 0;
    q->head     = 0;
    q->tail     = 0;
    q->count    = 0;

    if (capacity == 0u)
        return false;
#if SIZE_MAX < UINT64_MAX
    if ((size_t)capacity > SIZE_MAX / sizeof(mu_deferred_free_entry))
        return false;
#endif

    q->entries = (mu_deferred_free_entry*)MU_MALLOC(
        (size_t)capacity * sizeof(mu_deferred_free_entry));
    if (!q->entries)
        return false;

    q->capacity = capacity;
    return true;
}

MU_INLINE void mu_deferred_free__release(mu_deferred_free* q, void* ptr)
{
    if (q->free_fn)
        q->free_fn(ptr, q->user);
    else
        MU_FREE(ptr);
}

MU_INLINE uint32_t mu_deferred_free_pending(const mu_deferred_free* q)
{
    return q ? q->count : 0u;
}

/* Reserve at least `capacity` entry slots, preserving FIFO order.
 * Cold path: call at a safe point, never while the ring is being read. */
MU_INLINE bool mu_deferred_free_reserve(mu_deferred_free* q, uint32_t capacity)
{
    mu_deferred_free_entry* grown;
    uint32_t i;
    uint32_t src;

    if (!q || !q->entries)
        return false;
    if (capacity <= q->capacity)
        return true;
#if SIZE_MAX < UINT64_MAX
    if ((size_t)capacity > SIZE_MAX / sizeof(mu_deferred_free_entry))
        return false;
#endif

    grown = (mu_deferred_free_entry*)MU_MALLOC(
        (size_t)capacity * sizeof(mu_deferred_free_entry));
    if (!grown)
        return false;

    src = q->head;
    for (i = 0; i < q->count; ++i)
    {
        grown[i] = q->entries[src];
        ++src;
        if (src == q->capacity)
            src = 0u;
    }

    MU_FREE(q->entries);
    q->entries  = grown;
    q->capacity = capacity;
    q->head     = 0;
    q->tail     = (q->count == capacity) ? 0u : q->count;
    return true;
}

MU_INLINE bool mu_deferred_free_push(mu_deferred_free* q, uint64_t retire_value, void* ptr)
{
    if (!q || !q->entries || !ptr || q->count >= q->capacity)
        return false;

    if (q->count != 0u)
    {
        uint32_t last = (q->tail == 0u) ? (q->capacity - 1u) : (q->tail - 1u);
        if (q->entries[last].retire_value > retire_value)
        {
            MU_ASSERT(q->entries[last].retire_value <= retire_value);
            return false;
        }
    }

    q->entries[q->tail].retire_value = retire_value;
    q->entries[q->tail].ptr          = ptr;
    ++q->tail;
    if (q->tail == q->capacity)
        q->tail = 0u;
    ++q->count;
    return true;
}

/* Push a pointer to be released once the clock reaches `current + delay`. */
MU_INLINE bool mu_deferred_free_push_after(mu_deferred_free* q, uint64_t current,
                                           uint32_t delay, void* ptr)
{
    if (delay > UINT64_MAX - current)
        return false;
    return mu_deferred_free_push(q, current + (uint64_t)delay, ptr);
}

/* Release every entry whose retire value is <= completed_value.
 * Returns the number of entries released. */
MU_INLINE uint32_t mu_deferred_free_reap(mu_deferred_free* q, uint64_t completed_value)
{
    uint32_t reaped = 0;

    if (!q)
        return 0u;

    while (q->count != 0u)
    {
        mu_deferred_free_entry entry = q->entries[q->head];
        if (entry.retire_value > completed_value)
            break;

        ++q->head;
        if (q->head == q->capacity)
            q->head = 0u;
        --q->count;
        ++reaped;
        mu_deferred_free__release(q, entry.ptr);
    }

    return reaped;
}

/* Free everything now, in FIFO order, keeping `capacity` for reuse. */
MU_INLINE void mu_deferred_free_drain(mu_deferred_free* q)
{
    if (!q)
        return;

    while (q->count != 0u)
    {
        mu_deferred_free_entry entry = q->entries[q->head];

        ++q->head;
        if (q->head == q->capacity)
            q->head = 0u;
        --q->count;
        mu_deferred_free__release(q, entry.ptr);
    }

    q->head = 0u;
    q->tail = 0u;
}

MU_INLINE void mu_deferred_free_destroy(mu_deferred_free* q)
{
    if (!q)
        return;

    mu_deferred_free_drain(q);
    MU_FREE(q->entries);

    q->entries  = NULL;
    q->free_fn  = NULL;
    q->user     = NULL;
    q->capacity = 0u;
    q->head     = 0u;
    q->tail     = 0u;
    q->count    = 0u;
}

MU_END_EXTERN_C

#endif /* MU_DEFERRED_FREE_H */
