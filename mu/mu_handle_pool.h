#pragma once
#ifndef MU_HANDLE_POOL_H
#define MU_HANDLE_POOL_H

/*
 * mu_handle_pool.h -- generational handle registry with dense backing & FIFO quarantine.
 *
 * Problem & insufficiency of existing components:
 *   - mu_id_pool.h allocates raw indices without ABA generation validation or
 *     contiguous dense iteration over live objects.
 *
 * Memory layout & design:
 *   - Sparse metadata (hot-for-lookup):
 *       uint32_t* gens           -- 64B-aligned generation array (never 0)
 *       uint32_t* slot_to_dense  -- slot -> dense index (MU_INVALID_INDEX when free)
 *   - Dense storage (hot-for-iteration):
 *       uint32_t* dense_to_slot  -- contiguous active slot indices [0..count-1]
 *       uint8_t*  dense_data     -- optional 64B-aligned element payload [0..count-1]
 *                                   (omitted when elem_size == 0 for pure handle sets)
 *   - FIFO quarantine ring: consumes all fresh slots before recycling freed slots
 *     in FIFO order, maximizing temporal separation before generation wrap.
 */

#include "mu_common.h"

MU_BEGIN_EXTERN_C

typedef uint64_t mu_handle_t;
#define MU_HANDLE_INVALID UINT64_C(0)

MU_FORCE_INLINE mu_handle_t mu_handle_make(uint32_t index, uint32_t gen)
{
    return (((uint64_t)gen) << 32) | (uint64_t)index;
}

MU_FORCE_INLINE uint32_t mu_handle_index(mu_handle_t h)
{
    return (uint32_t)(h & UINT32_C(0xFFFFFFFF));
}

MU_FORCE_INLINE uint32_t mu_handle_gen(mu_handle_t h)
{
    return (uint32_t)(h >> 32);
}

typedef struct mu_handle_pool
{
    uint32_t* gens;
    uint32_t* slot_to_dense;
    uint32_t* dense_to_slot;
    uint32_t* free_ring;
    uint8_t*  dense_data;
    uint32_t  elem_size;
    uint32_t  count;
    uint32_t  capacity;
    uint32_t  next_fresh;
    uint32_t  free_head;
    uint32_t  free_tail;
    uint32_t  free_count;
} mu_handle_pool;

MU_INLINE bool mu_handle_pool_reserve(mu_handle_pool* p, uint32_t min_cap)
{
    MU_ASSERT(p);
    if (min_cap <= p->capacity)
        return true;

    uint32_t new_cap = (p->capacity == 0u) ? 64u : p->capacity;
    while (new_cap < min_cap)
    {
        if (new_cap > UINT32_MAX / 2u)
        {
            new_cap = min_cap;
            break;
        }
        new_cap *= 2u;
    }

#if SIZE_MAX <= UINT32_MAX
    if ((size_t)new_cap > SIZE_MAX / sizeof(uint32_t))
        return false;
    if (p->elem_size > 0u && (size_t)new_cap > SIZE_MAX / (size_t)p->elem_size)
        return false;
#endif

    uint32_t* new_gens   = (uint32_t*)MU_CACHE_ALIGNED_MALLOC((size_t)new_cap * sizeof(uint32_t));
    uint32_t* new_s2d    = (uint32_t*)MU_CACHE_ALIGNED_MALLOC((size_t)new_cap * sizeof(uint32_t));
    uint32_t* new_d2s    = (uint32_t*)MU_CACHE_ALIGNED_MALLOC((size_t)new_cap * sizeof(uint32_t));
    uint32_t* new_ring   = (uint32_t*)MU_CACHE_ALIGNED_MALLOC((size_t)new_cap * sizeof(uint32_t));
    uint8_t*  new_data   = (p->elem_size > 0u)
                               ? (uint8_t*)MU_CACHE_ALIGNED_MALLOC((size_t)new_cap * (size_t)p->elem_size)
                               : NULL;

    if (!new_gens || !new_s2d || !new_d2s || !new_ring || (p->elem_size > 0u && !new_data))
    {
        MU_CACHE_ALIGNED_FREE(new_gens);
        MU_CACHE_ALIGNED_FREE(new_s2d);
        MU_CACHE_ALIGNED_FREE(new_d2s);
        MU_CACHE_ALIGNED_FREE(new_ring);
        MU_CACHE_ALIGNED_FREE(new_data);
        return false;
    }

    for (uint32_t i = p->capacity; i < new_cap; ++i)
    {
        new_gens[i] = 1u;
        new_s2d[i]  = MU_INVALID_INDEX;
    }

    if (p->capacity > 0u)
    {
        MU_MEMCPY(new_gens, p->gens, (size_t)p->capacity * sizeof(uint32_t));
        MU_MEMCPY(new_s2d, p->slot_to_dense, (size_t)p->capacity * sizeof(uint32_t));
    }
    if (p->count > 0u)
    {
        MU_MEMCPY(new_d2s, p->dense_to_slot, (size_t)p->count * sizeof(uint32_t));
        if (p->elem_size > 0u)
            MU_MEMCPY(new_data, p->dense_data, (size_t)p->count * (size_t)p->elem_size);
    }

    /* Unwrap FIFO ring linearly into new buffer. */
    for (uint32_t i = 0u; i < p->free_count; ++i)
        new_ring[i] = p->free_ring[(p->free_head + i) % p->capacity];

    MU_CACHE_ALIGNED_FREE(p->gens);
    MU_CACHE_ALIGNED_FREE(p->slot_to_dense);
    MU_CACHE_ALIGNED_FREE(p->dense_to_slot);
    MU_CACHE_ALIGNED_FREE(p->free_ring);
    MU_CACHE_ALIGNED_FREE(p->dense_data);

    p->gens          = new_gens;
    p->slot_to_dense = new_s2d;
    p->dense_to_slot = new_d2s;
    p->free_ring     = new_ring;
    p->dense_data    = new_data;
    p->capacity      = new_cap;
    p->free_head     = 0u;
    p->free_tail     = p->free_count;
    return true;
}

MU_INLINE bool mu_handle_pool_init(mu_handle_pool* p, uint32_t elem_size, uint32_t initial_cap)
{
    MU_ASSERT(p);
    MU_MEMSET(p, 0, sizeof(*p));
    p->elem_size = elem_size;
    return mu_handle_pool_reserve(p, (initial_cap < 16u) ? 16u : initial_cap);
}

MU_INLINE void mu_handle_pool_destroy(mu_handle_pool* p)
{
    if (!p)
        return;
    MU_CACHE_ALIGNED_FREE(p->gens);
    MU_CACHE_ALIGNED_FREE(p->slot_to_dense);
    MU_CACHE_ALIGNED_FREE(p->dense_to_slot);
    MU_CACHE_ALIGNED_FREE(p->free_ring);
    MU_CACHE_ALIGNED_FREE(p->dense_data);
    MU_MEMSET(p, 0, sizeof(*p));
}

MU_INLINE void mu_handle_pool_clear(mu_handle_pool* p)
{
    MU_ASSERT(p);
    for (uint32_t d = 0u; d < p->count; ++d)
    {
        uint32_t slot = p->dense_to_slot[d];
        uint32_t g    = p->gens[slot] + 1u;
        p->gens[slot]          = (g == 0u) ? 1u : g;
        p->slot_to_dense[slot] = MU_INVALID_INDEX;
    }
    p->count      = 0u;
    p->next_fresh = 0u;
    p->free_head  = 0u;
    p->free_tail  = 0u;
    p->free_count = 0u;
}

MU_INLINE mu_handle_t mu_handle_pool_alloc(mu_handle_pool* p, const void* init_elem)
{
    MU_ASSERT(p);
    uint32_t slot;
    if (p->next_fresh < p->capacity)
    {
        slot = p->next_fresh++;
    }
    else if (p->free_count > 0u)
    {
        slot         = p->free_ring[p->free_head];
        p->free_head = (p->free_head + 1u) % p->capacity;
        --p->free_count;
    }
    else
    {
        if (p->capacity == UINT32_MAX || !mu_handle_pool_reserve(p, p->capacity + 1u))
            return MU_HANDLE_INVALID;
        slot = p->next_fresh++;
    }

    uint32_t dense        = p->count++;
    p->slot_to_dense[slot] = dense;
    p->dense_to_slot[dense] = slot;

    if (p->elem_size > 0u)
    {
        uint8_t* dst = p->dense_data + (size_t)dense * (size_t)p->elem_size;
        if (init_elem)
            MU_MEMCPY(dst, init_elem, p->elem_size);
        else
            MU_MEMSET(dst, 0, p->elem_size);
    }

    return mu_handle_make(slot, p->gens[slot]);
}

MU_FORCE_INLINE uint32_t mu_handle_pool_resolve(const mu_handle_pool* p, mu_handle_t h)
{
    if (!p || h == MU_HANDLE_INVALID)
        return MU_INVALID_INDEX;
    uint32_t slot = mu_handle_index(h);
    uint32_t gen  = mu_handle_gen(h);
    if (gen == 0u || slot >= p->capacity || p->gens[slot] != gen)
        return MU_INVALID_INDEX;
    return p->slot_to_dense[slot];
}

MU_INLINE bool mu_handle_pool_valid(const mu_handle_pool* p, mu_handle_t h)
{
    uint32_t d = mu_handle_pool_resolve(p, h);
    return p != NULL && d < p->count;
}

MU_INLINE void* mu_handle_pool_get(mu_handle_pool* p, mu_handle_t h)
{
    uint32_t d = mu_handle_pool_resolve(p, h);
    if (d >= (p ? p->count : 0u) || p->elem_size == 0u)
        return NULL;
    return p->dense_data + (size_t)d * (size_t)p->elem_size;
}

MU_INLINE const void* mu_handle_pool_get_const(const mu_handle_pool* p, mu_handle_t h)
{
    uint32_t d = mu_handle_pool_resolve(p, h);
    if (d >= (p ? p->count : 0u) || p->elem_size == 0u)
        return NULL;
    return p->dense_data + (size_t)d * (size_t)p->elem_size;
}

MU_INLINE bool mu_handle_pool_free(mu_handle_pool* p, mu_handle_t h)
{
    uint32_t d = mu_handle_pool_resolve(p, h);
    if (!p || d >= p->count)
        return false;

    uint32_t slot = mu_handle_index(h);
    uint32_t last = --p->count;

    if (d != last)
    {
        uint32_t moved_slot        = p->dense_to_slot[last];
        p->dense_to_slot[d]        = moved_slot;
        p->slot_to_dense[moved_slot] = d;
        if (p->elem_size > 0u)
        {
            MU_MEMCPY(p->dense_data + (size_t)d * (size_t)p->elem_size,
                      p->dense_data + (size_t)last * (size_t)p->elem_size,
                      p->elem_size);
        }
    }

    uint32_t next_gen    = p->gens[slot] + 1u;
    p->gens[slot]        = (next_gen == 0u) ? 1u : next_gen;
    p->slot_to_dense[slot] = MU_INVALID_INDEX;

    p->free_ring[p->free_tail] = slot;
    p->free_tail               = (p->free_tail + 1u) % p->capacity;
    ++p->free_count;
    return true;
}

MU_INLINE uint32_t mu_handle_pool_count(const mu_handle_pool* p)
{
    return p ? p->count : 0u;
}

MU_INLINE mu_handle_t mu_handle_pool_dense_handle(const mu_handle_pool* p, uint32_t dense_idx)
{
    MU_ASSERT(p && dense_idx < p->count);
    uint32_t slot = p->dense_to_slot[dense_idx];
    return mu_handle_make(slot, p->gens[slot]);
}

MU_END_EXTERN_C

#endif /* MU_HANDLE_POOL_H */
