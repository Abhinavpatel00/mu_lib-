#pragma once
#ifndef MU_MPMC_QUEUE_H
#define MU_MPMC_QUEUE_H

/*
 * mu_mpmc_queue.h -- cache-line-padded bounded Vyukov MPMC ring + Simon Cooke Bip-Buffer.
 *
 * Problem & insufficiency of existing components:
 *   - mu_spsc_queue.h only supports 1 producer and 1 consumer (data races if
 *     shared across multiple producers/consumers).
 *   - Naive byte ring buffers split variable-size messages across wrap-around,
 *     forcing double-copies or temporary scratch staging.
 *
 * Memory layout & design:
 *   1. mu_mpmc_queue:
 *      - Bounded power-of-two array of cache-line-aligned slots
 *        (slot_stride = align64(8B sequence + elem_size)), preventing adjacent
 *        slot false sharing between concurrent producers/consumers.
 *      - Independent 64B-padded enqueue_pos and dequeue_pos atomic cursors.
 *      - Acquire/release sequence stamps eliminate global locks & ABA hazards.
 *   2. mu_bip_buffer:
 *      - Bipartite zero-copy byte ring guaranteeing ONE contiguous writable
 *        span on reserve() and ONE contiguous readable span on peek(), avoiding
 *        split-buffer wrap-around copies for network/disk/telemetry packets.
 */

#include "mu_common.h"
#include "mu_atomic.h"

MU_BEGIN_EXTERN_C

/* ========================================================================= *
 * 1. Bounded Lock-Free Vyukov MPMC Queue                                    *
 * ========================================================================= */

typedef struct MU_ALIGN(MU_CACHE_LINE_SIZE) mu_mpmc_queue
{
    uint8_t* slots;
    size_t   slot_stride;
    uint32_t elem_size;
    uint32_t capacity;
    uint64_t mask;

    MU_ALIGN(MU_CACHE_LINE_SIZE) mu_atomic64_t enqueue_pos;
    uint8_t                                    _pad_enq[MU_CACHE_LINE_SIZE - sizeof(mu_atomic64_t)];

    MU_ALIGN(MU_CACHE_LINE_SIZE) mu_atomic64_t dequeue_pos;
    uint8_t                                    _pad_deq[MU_CACHE_LINE_SIZE - sizeof(mu_atomic64_t)];
} mu_mpmc_queue;

MU_INLINE bool mu_mpmc_queue_init(mu_mpmc_queue* q, uint32_t elem_size, uint32_t capacity)
{
    MU_ASSERT(q);
    MU_MEMSET(q, 0, sizeof(*q));
    if (elem_size == 0u)
        return false;

    uint32_t cap = 64u;
    while (cap < capacity)
    {
        if (cap > 0x40000000u)
            return false;
        cap <<= 1;
    }

    size_t header = sizeof(mu_atomic64_t);
    if ((size_t)elem_size > SIZE_MAX - header - 63u)
        return false;
    size_t stride = (header + (size_t)elem_size + 63u) & ~(size_t)63u;
    if ((size_t)cap > SIZE_MAX / stride)
        return false;

    uint8_t* buf = (uint8_t*)MU_CACHE_ALIGNED_MALLOC((size_t)cap * stride);
    if (!buf)
        return false;

    for (uint32_t i = 0u; i < cap; ++i)
    {
        mu_atomic64_t* seq = (mu_atomic64_t*)(void*)(buf + (size_t)i * stride);
        mu_atomic64_init(seq, (uint64_t)i);
    }

    q->slots       = buf;
    q->slot_stride = stride;
    q->elem_size   = elem_size;
    q->capacity    = cap;
    q->mask        = (uint64_t)(cap - 1u);
    mu_atomic64_init(&q->enqueue_pos, 0ull);
    mu_atomic64_init(&q->dequeue_pos, 0ull);
    return true;
}

MU_INLINE void mu_mpmc_queue_destroy(mu_mpmc_queue* q)
{
    if (!q)
        return;
    MU_CACHE_ALIGNED_FREE(q->slots);
    MU_MEMSET(q, 0, sizeof(*q));
}

MU_INLINE bool mu_mpmc_queue_push(mu_mpmc_queue* q, const void* item)
{
    MU_ASSERT(q && q->slots && item);
    uint64_t pos = mu_atomic64_load_relaxed(&q->enqueue_pos);

    for (;;)
    {
        uint8_t*       slot  = q->slots + (size_t)(pos & q->mask) * q->slot_stride;
        mu_atomic64_t* seq_p = (mu_atomic64_t*)(void*)slot;
        uint64_t       seq   = mu_atomic64_load_acquire(seq_p);

        if (seq == pos)
        {
            if (mu_atomic64_compare_exchange(&q->enqueue_pos, &pos, pos + 1ull))
            {
                MU_MEMCPY(slot + sizeof(mu_atomic64_t), item, q->elem_size);
                mu_atomic64_store_release(seq_p, pos + 1ull);
                return true;
            }
            mu_cpu_relax();
        }
        else if (seq < pos)
        {
            return false;
        }
        else
        {
            pos = mu_atomic64_load_relaxed(&q->enqueue_pos);
            mu_cpu_relax();
        }
    }
}

MU_INLINE bool mu_mpmc_queue_pop(mu_mpmc_queue* q, void* out_item)
{
    MU_ASSERT(q && q->slots && out_item);
    uint64_t pos = mu_atomic64_load_relaxed(&q->dequeue_pos);

    for (;;)
    {
        uint8_t*       slot   = q->slots + (size_t)(pos & q->mask) * q->slot_stride;
        mu_atomic64_t* seq_p  = (mu_atomic64_t*)(void*)slot;
        uint64_t       seq    = mu_atomic64_load_acquire(seq_p);
        uint64_t       target = pos + 1ull;

        if (seq == target)
        {
            if (mu_atomic64_compare_exchange(&q->dequeue_pos, &pos, target))
            {
                MU_MEMCPY(out_item, slot + sizeof(mu_atomic64_t), q->elem_size);
                mu_atomic64_store_release(seq_p, pos + q->mask + 1ull);
                return true;
            }
            mu_cpu_relax();
        }
        else if (seq < target)
        {
            return false;
        }
        else
        {
            pos = mu_atomic64_load_relaxed(&q->dequeue_pos);
            mu_cpu_relax();
        }
    }
}

MU_INLINE uint32_t mu_mpmc_queue_approx_count(const mu_mpmc_queue* q)
{
    if (!q)
        return 0u;
    uint64_t enq = mu_atomic64_load_acquire(&q->enqueue_pos);
    uint64_t deq = mu_atomic64_load_acquire(&q->dequeue_pos);
    if (enq <= deq)
        return 0u;
    uint64_t diff = enq - deq;
    return (diff > (uint64_t)q->capacity) ? q->capacity : (uint32_t)diff;
}

/* ========================================================================= *
 * 2. Simon Cooke Zero-Copy Contiguous Bip-Buffer                            *
 * ========================================================================= */

typedef struct mu_bip_buffer
{
    uint8_t* data;
    uint32_t capacity;
    uint32_t a_start;
    uint32_t a_end;
    uint32_t b_end;
    uint32_t res_start;
    uint32_t res_len;
    uint8_t  b_in_use;
} mu_bip_buffer;

MU_INLINE bool mu_bip_buffer_init(mu_bip_buffer* b, uint32_t capacity_bytes)
{
    MU_ASSERT(b);
    MU_MEMSET(b, 0, sizeof(*b));
    if (capacity_bytes == 0u)
        return false;
    b->data = (uint8_t*)MU_CACHE_ALIGNED_MALLOC((size_t)capacity_bytes);
    if (!b->data)
        return false;
    b->capacity = capacity_bytes;
    return true;
}

MU_INLINE void mu_bip_buffer_destroy(mu_bip_buffer* b)
{
    if (!b)
        return;
    MU_CACHE_ALIGNED_FREE(b->data);
    MU_MEMSET(b, 0, sizeof(*b));
}

MU_INLINE void mu_bip_buffer_clear(mu_bip_buffer* b)
{
    if (!b)
        return;
    b->a_start   = 0u;
    b->a_end     = 0u;
    b->b_end     = 0u;
    b->res_start = 0u;
    b->res_len   = 0u;
    b->b_in_use  = 0u;
}

MU_INLINE uint8_t* mu_bip_buffer_reserve(mu_bip_buffer* b, uint32_t req_bytes)
{
    if (!b || !b->data || req_bytes == 0u || b->res_len != 0u)
        return NULL;

    if (b->b_in_use)
    {
        uint32_t avail = (b->a_start > b->b_end) ? (b->a_start - b->b_end) : 0u;
        if (avail < req_bytes)
            return NULL;
        b->res_start = b->b_end;
        b->res_len   = req_bytes;
        return b->data + b->res_start;
    }

    uint32_t tail_avail = b->capacity - b->a_end;
    if (tail_avail >= req_bytes)
    {
        b->res_start = b->a_end;
        b->res_len   = req_bytes;
        return b->data + b->res_start;
    }

    if (b->a_start >= req_bytes)
    {
        b->b_in_use  = 1u;
        b->b_end     = 0u;
        b->res_start = 0u;
        b->res_len   = req_bytes;
        return b->data;
    }

    return NULL;
}

MU_INLINE bool mu_bip_buffer_commit(mu_bip_buffer* b, uint32_t bytes)
{
    if (!b || bytes > b->res_len)
        return false;
    if (bytes == 0u)
    {
        if (b->b_in_use && b->b_end == 0u)
            b->b_in_use = 0u;
        b->res_start = 0u;
        b->res_len   = 0u;
        return true;
    }

    if (b->b_in_use)
        b->b_end += bytes;
    else
        b->a_end += bytes;

    b->res_start = 0u;
    b->res_len   = 0u;
    return true;
}

MU_INLINE const uint8_t* mu_bip_buffer_peek(const mu_bip_buffer* b, uint32_t* out_bytes)
{
    if (!b || !b->data)
    {
        if (out_bytes) *out_bytes = 0u;
        return NULL;
    }
    uint32_t avail = b->a_end - b->a_start;
    if (out_bytes) *out_bytes = avail;
    return (avail > 0u) ? (b->data + b->a_start) : NULL;
}

MU_INLINE bool mu_bip_buffer_consume(mu_bip_buffer* b, uint32_t bytes)
{
    if (!b || bytes > (b->a_end - b->a_start))
        return false;

    b->a_start += bytes;
    if (b->a_start == b->a_end)
    {
        if (b->b_in_use)
        {
            b->a_start  = 0u;
            b->a_end    = b->b_end;
            b->b_end    = 0u;
            b->b_in_use = 0u;
        }
        else
        {
            b->a_start = 0u;
            b->a_end   = 0u;
        }
    }
    return true;
}

MU_INLINE uint32_t mu_bip_buffer_committed_bytes(const mu_bip_buffer* b)
{
    if (!b)
        return 0u;
    return (b->a_end - b->a_start) + (b->b_in_use ? b->b_end : 0u);
}

MU_END_EXTERN_C

#endif /* MU_MPMC_QUEUE_H */
