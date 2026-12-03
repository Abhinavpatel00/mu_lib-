#pragma once
#ifndef MU_SWISS_MAP_H
#define MU_SWISS_MAP_H

#include "mu_hash_table.h"

MU_BEGIN_EXTERN_C

/* ---------------------------------------------------------------------------
 * mu_swiss_map & mu_dense_map — SIMD H2 Control-Byte Flat Hash Tables.
 *
 * Built on the SwissTable group primitives in mu_hash_table.h (x86 SSE2,
 * ARM NEON, and portable 64-bit SWAR fallback):
 *
 * 1. `mu_swiss_map` (Abseil flat_hash_map style, uint64 -> uint64):
 *    - Single contiguous allocation (`ctrl + keys + values`) when owning, plus
 *      `mu_swiss_map_init_static()` for caller-owned static buffers
 *    - 1-byte `ctrl[]` metadata array (0x80 EMPTY, 0xFE DELETED, 0x00..0x7F H2)
 *    - Accepts ANY uint64_t key (including 0 and UINT64_MAX — no reserved key!)
 *    - Single-pass lookup+insert, `was_never_full` tombstone avoidance, and
 *      per-table randomized seed with 64-bit wyhash-style `mu_hash_u64`
 *    - For arbitrary key/value types, sets, destructors, entry API, or custom
 *      allocators, use `MU_HT_DEFINE_MAP` / `MU_HT_DEFINE_SET` in mu_hash_table.h
 *
 * 2. `mu_dense_map` (ankerl::unordered_dense style, uint64 -> uint64):
 *    - Stores keys & values densely in `keys[0..count)` and `values[0..count)`
 *    - SIMD H2 control table stores `uint32_t` indices into the dense arrays
 *    - O(1) swap-and-pop removal + unit-stride SoA iteration
 * --------------------------------------------------------------------------- */

MU_INLINE uint32_t mu_swiss__round_cap(uint32_t min_cap)
{
    uint32_t cap = MU_HT_GROUP_WIDTH;
    while (cap < min_cap)
    {
        if (cap > 0x40000000u)
            return 0u;
        cap <<= 1;
    }
    return cap;
}

/* ========================================================================== *
 * 1. mu_swiss_map — Flat SIMD Control-Byte Hash Table
 * ========================================================================== */

typedef struct mu_swiss_map
{
    uint8_t*  ctrl;        /* size: capacity + MU_HT_GROUP_WIDTH (single alloc if owned) */
    uint64_t* keys;        /* size: capacity                                             */
    uint64_t* values;      /* size: capacity                                             */
    uint32_t  capacity;    /* power of two >= MU_HT_GROUP_WIDTH                          */
    uint32_t  mask;
    uint32_t  count;       /* live entries                                               */
    uint32_t  growth_left; /* remaining EMPTY slots before rehash                        */
    uint64_t  seed;        /* per-table hash seed                                        */
    uint32_t  owned;
} mu_swiss_map;

MU_INLINE bool mu_swiss_map__init_cap_with_seed(mu_swiss_map* m, uint32_t cap, uint64_t seed)
{
    MU_ASSERT(m);
    MU_MEMSET(m, 0, sizeof(*m));

    cap = mu_swiss__round_cap(cap < MU_HT_GROUP_WIDTH ? MU_HT_GROUP_WIDTH : cap);
    if (cap == 0u)
        return false;

    size_t ctrl_bytes = mu_ht__align_up((size_t)cap + MU_HT_GROUP_WIDTH, MU_CACHE_LINE_SIZE);
    size_t keys_off   = ctrl_bytes;
    if ((size_t)cap > (SIZE_MAX - keys_off) / (2u * sizeof(uint64_t)))
        return false;
    size_t vals_off   = mu_ht__align_up(keys_off + (size_t)cap * sizeof(uint64_t), MU_CACHE_LINE_SIZE);
    if ((size_t)cap > (SIZE_MAX - vals_off) / sizeof(uint64_t))
        return false;
    size_t total      = vals_off + (size_t)cap * sizeof(uint64_t);

    uint8_t* mem = (uint8_t*)MU_CACHE_ALIGNED_MALLOC(total);
    if (!mem)
        return false;

    MU_MEMSET(mem, MU_HT_CTRL_EMPTY, (size_t)cap + MU_HT_GROUP_WIDTH);
    m->ctrl        = mem;
    m->keys        = (uint64_t*)(mem + keys_off);
    m->values      = (uint64_t*)(mem + vals_off);
    m->capacity    = cap;
    m->mask        = cap - 1u;
    m->count       = 0u;
    m->growth_left = (cap * 7u) / 8u; /* 87.5% max load factor */
    m->seed        = seed;
    m->owned       = 1u;
    return true;
}

MU_INLINE bool mu_swiss_map_init_with_capacity(mu_swiss_map* m, uint32_t cap)
{
    return mu_swiss_map__init_cap_with_seed(m, cap, mu_hash_default_seed());
}

MU_INLINE bool mu_swiss_map_init(mu_swiss_map* m, uint32_t expected_items)
{
    uint64_t need = ((uint64_t)(expected_items ? expected_items : 16u) * 8ull + 6ull) / 7ull;
    if (need > 0x40000000ull)
        return false;
    return mu_swiss_map_init_with_capacity(m, (uint32_t)need);
}

/* `ctrl_buf` MUST have at least `capacity + 16` bytes; `capacity` power of 2 >= 16. */
MU_INLINE bool mu_swiss_map_init_static(
    mu_swiss_map* m,
    uint8_t*      ctrl_buf,
    uint64_t*     keys_buf,
    uint64_t*     values_buf,
    uint32_t      capacity)
{
    MU_ASSERT(m);
    MU_MEMSET(m, 0, sizeof(*m));

    if (!ctrl_buf || !keys_buf || !values_buf)
        return false;
    if (capacity < 16u || (capacity & (capacity - 1u)) != 0u)
        return false;

    MU_MEMSET(ctrl_buf, MU_HT_CTRL_EMPTY, (size_t)capacity + MU_HT_GROUP_WIDTH);
    m->ctrl        = ctrl_buf;
    m->keys        = keys_buf;
    m->values      = values_buf;
    m->capacity    = capacity;
    m->mask        = capacity - 1u;
    m->count       = 0u;
    m->growth_left = (capacity * 7u) / 8u;
    m->seed        = mu_hash_default_seed();
    m->owned       = 0u;
    return true;
}

MU_INLINE void mu_swiss_map_destroy(mu_swiss_map* m)
{
    if (!m)
        return;
    if (m->owned)
        MU_CACHE_ALIGNED_FREE(m->ctrl);
    MU_MEMSET(m, 0, sizeof(*m));
}

MU_INLINE void mu_swiss_map_clear(mu_swiss_map* m)
{
    MU_ASSERT(m && m->ctrl);
    MU_MEMSET(m->ctrl, MU_HT_CTRL_EMPTY, (size_t)m->capacity + MU_HT_GROUP_WIDTH);
    m->count       = 0u;
    m->growth_left = (m->capacity * 7u) / 8u;
}

MU_INLINE bool mu_swiss_map_get(const mu_swiss_map* m, uint64_t key, uint64_t* out_val)
{
    if (!m || m->count == 0u)
        return false;

    uint64_t h    = mu_hash_u64(key, m->seed);
    uint8_t  h2   = mu_ht__h2(h);
    uint32_t mask = m->mask;
    uint32_t pos  = (uint32_t)mu_ht__h1(h) & mask;
    uint32_t step = 0u;

    for (;;)
    {
        mu_ht__group_t g     = mu_ht__group_load(m->ctrl + pos);
        MU_PREFETCH_READ(&m->keys[pos], 3);
        mu_ht_mask_t   match = mu_ht__group_match(g, h2);
        while (match != 0u)
        {
            uint32_t slot = (pos + mu_ht__mask_next(&match)) & mask;
            if (MU_LIKELY(m->keys[slot] == key))
            {
                if (out_val)
                    *out_val = m->values[slot];
                return true;
            }
        }
        if (MU_LIKELY(mu_ht__group_match_empty(g) != 0u))
            return false;

        step += MU_HT_GROUP_WIDTH;
        pos   = (pos + step) & mask;
    }
}

MU_INLINE uint32_t mu_swiss_map__find_first_empty(const mu_swiss_map* m, uint64_t h)
{
    uint32_t mask = m->mask;
    uint32_t pos  = (uint32_t)mu_ht__h1(h) & mask;
    uint32_t step = 0u;
    for (;;)
    {
        mu_ht__group_t g     = mu_ht__group_load(m->ctrl + pos);
        mu_ht_mask_t   avail = mu_ht__group_match_empty(g);
        if (avail != 0u)
            return (pos + mu_ht__mask_next(&avail)) & mask;
        step += MU_HT_GROUP_WIDTH;
        pos   = (pos + step) & mask;
    }
}

MU_INLINE bool mu_swiss_map_rehash(mu_swiss_map* m, uint32_t new_cap)
{
    if (!m->owned)
        return false;

    mu_swiss_map next;
    if (!mu_swiss_map__init_cap_with_seed(&next, new_cap, m->seed))
        return false;

    if (m->count > 0u)
    {
        for (uint32_t i = 0; i < m->capacity; ++i)
        {
            if (mu_ht__ctrl_is_full(m->ctrl[i]))
            {
                uint64_t k    = m->keys[i];
                uint64_t h    = mu_hash_u64(k, next.seed);
                uint32_t slot = mu_swiss_map__find_first_empty(&next, h);
                mu_ht__set_ctrl(next.ctrl, next.capacity, slot, mu_ht__h2(h));
                next.keys[slot]   = k;
                next.values[slot] = m->values[i];
                ++next.count;
                --next.growth_left;
            }
        }
    }

    mu_swiss_map_destroy(m);
    *m = next;
    return true;
}

MU_INLINE bool mu_swiss_map_set(mu_swiss_map* m, uint64_t key, uint64_t value)
{
    MU_ASSERT(m);
    if (m->capacity == 0u && !mu_swiss_map_init(m, 16u))
        return false;

    uint64_t h             = mu_hash_u64(key, m->seed);
    uint8_t  h2            = mu_ht__h2(h);
    uint32_t mask          = m->mask;
    uint32_t pos           = (uint32_t)mu_ht__h1(h) & mask;
    uint32_t step          = 0u;
    uint32_t first_deleted = UINT32_MAX;

    for (;;)
    {
        mu_ht__group_t g     = mu_ht__group_load(m->ctrl + pos);
        MU_PREFETCH_READ(&m->keys[pos], 3);
        mu_ht_mask_t   match = mu_ht__group_match(g, h2);
        while (match != 0u)
        {
            uint32_t slot = (pos + mu_ht__mask_next(&match)) & mask;
            if (MU_LIKELY(m->keys[slot] == key))
            {
                m->values[slot] = value;
                return true;
            }
        }
        if (first_deleted == UINT32_MAX)
        {
            mu_ht_mask_t md = mu_ht__group_match_empty_or_deleted(g);
            if (md != 0u)
                first_deleted = (pos + mu_ht__mask_next(&md)) & mask;
        }
        mu_ht_mask_t me = mu_ht__group_match_empty(g);
        if (MU_LIKELY(me != 0u))
        {
            uint32_t target    = (first_deleted != UINT32_MAX)
                               ? first_deleted
                               : ((pos + mu_ht__mask_next(&me)) & mask);
            bool     was_empty = (m->ctrl[target] == MU_HT_CTRL_EMPTY);
            if (MU_UNLIKELY(m->growth_left == 0u && was_empty))
            {
                bool same_cap = (m->count * 2u < m->capacity);
                if (!same_cap && m->capacity > 0x20000000u)
                    return false;
                uint32_t next_cap = same_cap ? m->capacity : (m->capacity * 2u);
                if (!mu_swiss_map_rehash(m, next_cap))
                    return false;
                target    = mu_swiss_map__find_first_empty(m, h);
                was_empty = true;
            }
            if (was_empty)
                --m->growth_left;
            mu_ht__set_ctrl(m->ctrl, m->capacity, target, h2);
            m->keys[target]   = key;
            m->values[target] = value;
            ++m->count;
            return true;
        }

        step += MU_HT_GROUP_WIDTH;
        pos   = (pos + step) & mask;
    }
}

MU_INLINE bool mu_swiss_map_remove(mu_swiss_map* m, uint64_t key)
{
    if (!m || m->count == 0u)
        return false;

    uint64_t h    = mu_hash_u64(key, m->seed);
    uint8_t  h2   = mu_ht__h2(h);
    uint32_t mask = m->mask;
    uint32_t pos  = (uint32_t)mu_ht__h1(h) & mask;
    uint32_t step = 0u;

    for (;;)
    {
        mu_ht__group_t g     = mu_ht__group_load(m->ctrl + pos);
        mu_ht_mask_t   match = mu_ht__group_match(g, h2);
        while (match != 0u)
        {
            uint32_t slot = (pos + mu_ht__mask_next(&match)) & mask;
            if (MU_LIKELY(m->keys[slot] == key))
            {
                bool    can_empty = mu_ht__was_never_full(m->ctrl, m->capacity, slot);
                uint8_t mark      = can_empty ? MU_HT_CTRL_EMPTY : MU_HT_CTRL_DELETED;
                if (can_empty)
                    ++m->growth_left;
                mu_ht__set_ctrl(m->ctrl, m->capacity, slot, mark);
                --m->count;
                return true;
            }
        }
        if (MU_LIKELY(mu_ht__group_match_empty(g) != 0u))
            return false;

        step += MU_HT_GROUP_WIDTH;
        pos   = (pos + step) & mask;
    }
}

/* ========================================================================== *
 * 2. mu_dense_map — Contiguous SoA Arrays + SIMD H2 Index (`unordered_dense`)
 *
 * Iterate directly with zero branches or empty-slot skips:
 *   for (uint32_t i = 0; i < map.count; ++i) { use(map.keys[i], map.values[i]); }
 * ========================================================================== */

typedef struct mu_dense_map
{
    uint8_t*  ctrl;           /* size: bucket_cap + MU_HT_GROUP_WIDTH */
    uint32_t* slots;          /* size: bucket_cap                     */
    uint64_t* keys;           /* dense [0 .. count)                   */
    uint64_t* values;         /* dense [0 .. count)                   */
    uint32_t  bucket_cap;     /* power of two >= MU_HT_GROUP_WIDTH    */
    uint32_t  bucket_mask;
    uint32_t  dense_cap;
    uint32_t  count;
    uint32_t  growth_left;
    uint64_t  seed;
    uint32_t  owned;
} mu_dense_map;

MU_INLINE bool mu_dense_map_init(mu_dense_map* m, uint32_t expected_items)
{
    MU_ASSERT(m);
    MU_MEMSET(m, 0, sizeof(*m));

    uint64_t need_b = ((uint64_t)(expected_items ? expected_items : 16u) * 8ull + 6ull) / 7ull;
    if (need_b > 0x40000000ull)
        return false;

    uint32_t bcap = mu_swiss__round_cap((uint32_t)need_b);
    uint32_t dcap = (bcap * 7u) / 8u;

    size_t ctrl_bytes = mu_ht__align_up((size_t)bcap + MU_HT_GROUP_WIDTH, MU_CACHE_LINE_SIZE);
    if ((size_t)bcap > (SIZE_MAX - ctrl_bytes) / sizeof(uint32_t))
        return false;
    uint8_t*  meta  = (uint8_t*)MU_CACHE_ALIGNED_MALLOC(ctrl_bytes + (size_t)bcap * sizeof(uint32_t));
    uint64_t* keys  = (uint64_t*)MU_CACHE_ALIGNED_MALLOC((size_t)dcap * sizeof(uint64_t));
    uint64_t* vals  = (uint64_t*)MU_CACHE_ALIGNED_MALLOC((size_t)dcap * sizeof(uint64_t));
    if (!meta || !keys || !vals)
    {
        MU_CACHE_ALIGNED_FREE(meta);
        MU_CACHE_ALIGNED_FREE(keys);
        MU_CACHE_ALIGNED_FREE(vals);
        return false;
    }

    MU_MEMSET(meta, MU_HT_CTRL_EMPTY, (size_t)bcap + MU_HT_GROUP_WIDTH);
    m->ctrl        = meta;
    m->slots       = (uint32_t*)(meta + ctrl_bytes);
    m->keys        = keys;
    m->values      = vals;
    m->bucket_cap  = bcap;
    m->bucket_mask = bcap - 1u;
    m->dense_cap   = dcap;
    m->count       = 0u;
    m->growth_left = dcap;
    m->seed        = mu_hash_default_seed();
    m->owned       = 1u;
    return true;
}

MU_INLINE bool mu_dense_map_init_static(
    mu_dense_map* m,
    uint8_t*      ctrl_buf,   /* >= bucket_cap + 16 */
    uint32_t*     slots_buf,  /* >= bucket_cap      */
    uint64_t*     keys_buf,   /* >= dense_cap       */
    uint64_t*     values_buf, /* >= dense_cap       */
    uint32_t      bucket_cap,
    uint32_t      dense_cap)
{
    MU_ASSERT(m);
    MU_MEMSET(m, 0, sizeof(*m));

    if (!ctrl_buf || !slots_buf || !keys_buf || !values_buf)
        return false;
    if (bucket_cap < 16u || (bucket_cap & (bucket_cap - 1u)) != 0u)
        return false;

    uint32_t max_load = (bucket_cap * 7u) / 8u;
    if (dense_cap == 0u || dense_cap > max_load)
        dense_cap = max_load;

    MU_MEMSET(ctrl_buf, MU_HT_CTRL_EMPTY, (size_t)bucket_cap + MU_HT_GROUP_WIDTH);
    m->ctrl        = ctrl_buf;
    m->slots       = slots_buf;
    m->keys        = keys_buf;
    m->values      = values_buf;
    m->bucket_cap  = bucket_cap;
    m->bucket_mask = bucket_cap - 1u;
    m->dense_cap   = dense_cap;
    m->count       = 0u;
    m->growth_left = dense_cap;
    m->seed        = mu_hash_default_seed();
    m->owned       = 0u;
    return true;
}

MU_INLINE void mu_dense_map_destroy(mu_dense_map* m)
{
    if (!m)
        return;
    if (m->owned)
    {
        MU_CACHE_ALIGNED_FREE(m->ctrl);
        MU_CACHE_ALIGNED_FREE(m->keys);
        MU_CACHE_ALIGNED_FREE(m->values);
    }
    MU_MEMSET(m, 0, sizeof(*m));
}

MU_INLINE void mu_dense_map_clear(mu_dense_map* m)
{
    MU_ASSERT(m && m->ctrl);
    MU_MEMSET(m->ctrl, MU_HT_CTRL_EMPTY, (size_t)m->bucket_cap + MU_HT_GROUP_WIDTH);
    m->count       = 0u;
    m->growth_left = m->dense_cap;
}

MU_INLINE bool mu_dense_map_get(const mu_dense_map* m, uint64_t key, uint64_t* out_val)
{
    if (!m || m->count == 0u)
        return false;

    uint64_t h    = mu_hash_u64(key, m->seed);
    uint8_t  h2   = mu_ht__h2(h);
    uint32_t mask = m->bucket_mask;
    uint32_t pos  = (uint32_t)mu_ht__h1(h) & mask;
    uint32_t step = 0u;

    for (;;)
    {
        mu_ht__group_t g     = mu_ht__group_load(m->ctrl + pos);
        MU_PREFETCH_READ(&m->slots[pos], 3);
        mu_ht_mask_t   match = mu_ht__group_match(g, h2);
        while (match != 0u)
        {
            uint32_t bslot = (pos + mu_ht__mask_next(&match)) & mask;
            uint32_t didx  = m->slots[bslot];
            if (MU_LIKELY(m->keys[didx] == key))
            {
                if (out_val)
                    *out_val = m->values[didx];
                return true;
            }
        }
        if (MU_LIKELY(mu_ht__group_match_empty(g) != 0u))
            return false;

        step += MU_HT_GROUP_WIDTH;
        pos   = (pos + step) & mask;
    }
}

MU_INLINE uint32_t mu_dense_map__find_empty(const mu_dense_map* m, uint64_t h)
{
    uint32_t mask = m->bucket_mask;
    uint32_t pos  = (uint32_t)mu_ht__h1(h) & mask;
    uint32_t step = 0u;
    for (;;)
    {
        mu_ht__group_t g     = mu_ht__group_load(m->ctrl + pos);
        mu_ht_mask_t   avail = mu_ht__group_match_empty(g);
        if (avail != 0u)
            return (pos + mu_ht__mask_next(&avail)) & mask;
        step += MU_HT_GROUP_WIDTH;
        pos   = (pos + step) & mask;
    }
}

MU_INLINE bool mu_dense_map_rehash(mu_dense_map* m, uint32_t new_bcap)
{
    if (!m->owned)
        return false;

    uint32_t bcap = mu_swiss__round_cap(new_bcap);
    if (bcap == 0u)
        return false;
    uint32_t dcap = (bcap * 7u) / 8u;

    size_t ctrl_bytes = mu_ht__align_up((size_t)bcap + MU_HT_GROUP_WIDTH, MU_CACHE_LINE_SIZE);
    if ((size_t)bcap > (SIZE_MAX - ctrl_bytes) / sizeof(uint32_t))
        return false;
    uint8_t* nmeta = (uint8_t*)MU_CACHE_ALIGNED_MALLOC(ctrl_bytes + (size_t)bcap * sizeof(uint32_t));
    if (!nmeta)
        return false;

    if (dcap > m->dense_cap)
    {
        uint64_t* nkeys = (uint64_t*)MU_CACHE_ALIGNED_MALLOC((size_t)dcap * sizeof(uint64_t));
        uint64_t* nvals = (uint64_t*)MU_CACHE_ALIGNED_MALLOC((size_t)dcap * sizeof(uint64_t));
        if (!nkeys || !nvals)
        {
            MU_CACHE_ALIGNED_FREE(nkeys);
            MU_CACHE_ALIGNED_FREE(nvals);
            MU_CACHE_ALIGNED_FREE(nmeta);
            return false;
        }
        if (m->count > 0u)
        {
            MU_MEMCPY(nkeys, m->keys, (size_t)m->count * sizeof(uint64_t));
            MU_MEMCPY(nvals, m->values, (size_t)m->count * sizeof(uint64_t));
        }
        MU_CACHE_ALIGNED_FREE(m->keys);
        MU_CACHE_ALIGNED_FREE(m->values);
        m->keys      = nkeys;
        m->values    = nvals;
        m->dense_cap = dcap;
    }

    MU_MEMSET(nmeta, MU_HT_CTRL_EMPTY, (size_t)bcap + MU_HT_GROUP_WIDTH);
    MU_CACHE_ALIGNED_FREE(m->ctrl);
    m->ctrl        = nmeta;
    m->slots       = (uint32_t*)(nmeta + ctrl_bytes);
    m->bucket_cap  = bcap;
    m->bucket_mask = bcap - 1u;
    m->growth_left = m->dense_cap - m->count;

    /* Sequential re-index over dense keys[0..count) */
    for (uint32_t i = 0; i < m->count; ++i)
    {
        uint64_t h     = mu_hash_u64(m->keys[i], m->seed);
        uint32_t bslot = mu_dense_map__find_empty(m, h);
        mu_ht__set_ctrl(m->ctrl, m->bucket_cap, bslot, mu_ht__h2(h));
        m->slots[bslot] = i;
    }
    return true;
}

MU_INLINE bool mu_dense_map_set(mu_dense_map* m, uint64_t key, uint64_t value)
{
    MU_ASSERT(m);
    if (m->bucket_cap == 0u && !mu_dense_map_init(m, 16u))
        return false;

    uint64_t h             = mu_hash_u64(key, m->seed);
    uint8_t  h2            = mu_ht__h2(h);
    uint32_t mask          = m->bucket_mask;
    uint32_t pos           = (uint32_t)mu_ht__h1(h) & mask;
    uint32_t step          = 0u;
    uint32_t first_deleted = UINT32_MAX;

    for (;;)
    {
        mu_ht__group_t g     = mu_ht__group_load(m->ctrl + pos);
        mu_ht_mask_t   match = mu_ht__group_match(g, h2);
        while (match != 0u)
        {
            uint32_t bslot = (pos + mu_ht__mask_next(&match)) & mask;
            uint32_t didx  = m->slots[bslot];
            if (MU_LIKELY(m->keys[didx] == key))
            {
                m->values[didx] = value;
                return true;
            }
        }
        if (first_deleted == UINT32_MAX)
        {
            mu_ht_mask_t md = mu_ht__group_match_empty_or_deleted(g);
            if (md != 0u)
                first_deleted = (pos + mu_ht__mask_next(&md)) & mask;
        }
        mu_ht_mask_t me = mu_ht__group_match_empty(g);
        if (MU_LIKELY(me != 0u))
        {
            uint32_t bslot     = (first_deleted != UINT32_MAX)
                               ? first_deleted
                               : ((pos + mu_ht__mask_next(&me)) & mask);
            bool     was_empty = (m->ctrl[bslot] == MU_HT_CTRL_EMPTY);
            if (MU_UNLIKELY(m->count >= m->dense_cap || (m->growth_left == 0u && was_empty)))
            {
                bool same_cap = (m->count * 2u < m->bucket_cap);
                if (!same_cap && m->bucket_cap > 0x20000000u)
                    return false;
                uint32_t next_bcap = same_cap ? m->bucket_cap : (m->bucket_cap * 2u);
                if (!mu_dense_map_rehash(m, next_bcap))
                    return false;
                bslot     = mu_dense_map__find_empty(m, h);
                was_empty = true;
            }
            if (was_empty)
                --m->growth_left;

            uint32_t didx     = m->count++;
            m->keys[didx]     = key;
            m->values[didx]   = value;
            m->slots[bslot]   = didx;
            mu_ht__set_ctrl(m->ctrl, m->bucket_cap, bslot, h2);
            return true;
        }

        step += MU_HT_GROUP_WIDTH;
        pos   = (pos + step) & mask;
    }
}

MU_INLINE bool mu_dense_map_remove(mu_dense_map* m, uint64_t key)
{
    if (!m || m->count == 0u)
        return false;

    uint64_t h    = mu_hash_u64(key, m->seed);
    uint8_t  h2   = mu_ht__h2(h);
    uint32_t mask = m->bucket_mask;
    uint32_t pos  = (uint32_t)mu_ht__h1(h) & mask;
    uint32_t step = 0u;

    for (;;)
    {
        mu_ht__group_t g     = mu_ht__group_load(m->ctrl + pos);
        mu_ht_mask_t   match = mu_ht__group_match(g, h2);
        while (match != 0u)
        {
            uint32_t bslot = (pos + mu_ht__mask_next(&match)) & mask;
            uint32_t didx  = m->slots[bslot];
            if (MU_LIKELY(m->keys[didx] == key))
            {
                bool can_empty = mu_ht__was_never_full(m->ctrl, m->bucket_cap, bslot);
                if (can_empty)
                    ++m->growth_left;
                mu_ht__set_ctrl(m->ctrl, m->bucket_cap, bslot, can_empty ? MU_HT_CTRL_EMPTY : MU_HT_CTRL_DELETED);

                uint32_t last = --m->count;
                if (didx != last)
                {
                    uint64_t moved_k = m->keys[last];
                    m->keys[didx]    = moved_k;
                    m->values[didx]  = m->values[last];

                    /* Update moved element's slot index in O(1): */
                    uint64_t mh    = mu_hash_u64(moved_k, m->seed);
                    uint8_t  mh2   = mu_ht__h2(mh);
                    uint32_t mpos  = (uint32_t)mu_ht__h1(mh) & mask;
                    uint32_t mstep = 0u;
                    for (;;)
                    {
                        mu_ht__group_t mg = mu_ht__group_load(m->ctrl + mpos);
                        mu_ht_mask_t   mm = mu_ht__group_match(mg, mh2);
                        while (mm != 0u)
                        {
                            uint32_t mslot = (mpos + mu_ht__mask_next(&mm)) & mask;
                            if (m->slots[mslot] == last)
                            {
                                m->slots[mslot] = didx;
                                return true;
                            }
                        }
                        if (MU_UNLIKELY(mu_ht__group_match_empty(mg) != 0u))
                            break;
                        mstep += MU_HT_GROUP_WIDTH;
                        mpos   = (mpos + mstep) & mask;
                    }
                }
                return true;
            }
        }
        if (MU_LIKELY(mu_ht__group_match_empty(g) != 0u))
            return false;

        step += MU_HT_GROUP_WIDTH;
        pos   = (pos + step) & mask;
    }
}

/* ========================================================================== *
 * 3. mu_swiss_set — Flat SIMD H2 Control-Byte Hash Set (No values[] array)
 * ========================================================================== */

typedef struct mu_swiss_set
{
    uint8_t*  ctrl;        /* size: capacity + MU_HT_GROUP_WIDTH (single alloc if owned) */
    uint64_t* keys;        /* size: capacity                                             */
    uint32_t  capacity;    /* power of two >= MU_HT_GROUP_WIDTH                          */
    uint32_t  mask;
    uint32_t  count;       /* live entries                                               */
    uint32_t  growth_left; /* remaining EMPTY slots before rehash                        */
    uint64_t  seed;
    uint32_t  owned;
} mu_swiss_set;

MU_INLINE bool mu_swiss_set__init_cap_with_seed(mu_swiss_set* s, uint32_t cap, uint64_t seed)
{
    MU_ASSERT(s);
    MU_MEMSET(s, 0, sizeof(*s));

    cap = mu_swiss__round_cap(cap < MU_HT_GROUP_WIDTH ? MU_HT_GROUP_WIDTH : cap);
    if (cap == 0u)
        return false;

    size_t ctrl_bytes = mu_ht__align_up((size_t)cap + MU_HT_GROUP_WIDTH, MU_CACHE_LINE_SIZE);
    size_t keys_off   = ctrl_bytes;
    if ((size_t)cap > (SIZE_MAX - keys_off) / sizeof(uint64_t))
        return false;
    size_t total      = keys_off + (size_t)cap * sizeof(uint64_t);

    uint8_t* mem = (uint8_t*)MU_CACHE_ALIGNED_MALLOC(total);
    if (!mem)
        return false;

    MU_MEMSET(mem, MU_HT_CTRL_EMPTY, (size_t)cap + MU_HT_GROUP_WIDTH);
    s->ctrl        = mem;
    s->keys        = (uint64_t*)(mem + keys_off);
    s->capacity    = cap;
    s->mask        = cap - 1u;
    s->count       = 0u;
    s->growth_left = (cap * 7u) / 8u;
    s->seed        = seed;
    s->owned       = 1u;
    return true;
}

MU_INLINE bool mu_swiss_set_init_with_capacity(mu_swiss_set* s, uint32_t cap)
{
    return mu_swiss_set__init_cap_with_seed(s, cap, mu_hash_default_seed());
}

MU_INLINE bool mu_swiss_set_init(mu_swiss_set* s, uint32_t expected_items)
{
    uint64_t need = ((uint64_t)(expected_items ? expected_items : 16u) * 8ull + 6ull) / 7ull;
    if (need > 0x40000000ull)
        return false;
    return mu_swiss_set_init_with_capacity(s, (uint32_t)need);
}

MU_INLINE bool mu_swiss_set_init_static(
    mu_swiss_set* s,
    uint8_t*      ctrl_buf,
    uint64_t*     keys_buf,
    uint32_t      capacity)
{
    MU_ASSERT(s);
    MU_MEMSET(s, 0, sizeof(*s));

    if (!ctrl_buf || !keys_buf || capacity < 16u || (capacity & (capacity - 1u)) != 0u)
        return false;

    MU_MEMSET(ctrl_buf, MU_HT_CTRL_EMPTY, (size_t)capacity + MU_HT_GROUP_WIDTH);
    s->ctrl        = ctrl_buf;
    s->keys        = keys_buf;
    s->capacity    = capacity;
    s->mask        = capacity - 1u;
    s->count       = 0u;
    s->growth_left = (capacity * 7u) / 8u;
    s->seed        = mu_hash_default_seed();
    s->owned       = 0u;
    return true;
}

MU_INLINE void mu_swiss_set_destroy(mu_swiss_set* s)
{
    if (!s)
        return;
    if (s->owned)
        MU_CACHE_ALIGNED_FREE(s->ctrl);
    MU_MEMSET(s, 0, sizeof(*s));
}

MU_INLINE void mu_swiss_set_clear(mu_swiss_set* s)
{
    MU_ASSERT(s && s->ctrl);
    MU_MEMSET(s->ctrl, MU_HT_CTRL_EMPTY, (size_t)s->capacity + MU_HT_GROUP_WIDTH);
    s->count       = 0u;
    s->growth_left = (s->capacity * 7u) / 8u;
}

MU_INLINE bool mu_swiss_set_contains(const mu_swiss_set* s, uint64_t key)
{
    if (!s || s->count == 0u)
        return false;

    uint64_t h    = mu_hash_u64(key, s->seed);
    uint8_t  h2   = mu_ht__h2(h);
    uint32_t mask = s->mask;
    uint32_t pos  = (uint32_t)mu_ht__h1(h) & mask;
    uint32_t step = 0u;

    for (;;)
    {
        mu_ht__group_t g     = mu_ht__group_load(s->ctrl + pos);
        MU_PREFETCH_READ(&s->keys[pos], 3);
        mu_ht_mask_t   match = mu_ht__group_match(g, h2);
        while (match != 0u)
        {
            uint32_t slot = (pos + mu_ht__mask_next(&match)) & mask;
            if (MU_LIKELY(s->keys[slot] == key))
                return true;
        }
        if (MU_LIKELY(mu_ht__group_match_empty(g) != 0u))
            return false;

        step += MU_HT_GROUP_WIDTH;
        pos   = (pos + step) & mask;
    }
}

MU_INLINE uint32_t mu_swiss_set__find_first_empty(const mu_swiss_set* s, uint64_t h)
{
    uint32_t mask = s->mask;
    uint32_t pos  = (uint32_t)mu_ht__h1(h) & mask;
    uint32_t step = 0u;
    for (;;)
    {
        mu_ht__group_t g     = mu_ht__group_load(s->ctrl + pos);
        mu_ht_mask_t   avail = mu_ht__group_match_empty(g);
        if (avail != 0u)
            return (pos + mu_ht__mask_next(&avail)) & mask;
        step += MU_HT_GROUP_WIDTH;
        pos   = (pos + step) & mask;
    }
}

MU_INLINE bool mu_swiss_set_rehash(mu_swiss_set* s, uint32_t new_cap)
{
    if (!s->owned)
        return false;

    mu_swiss_set next;
    if (!mu_swiss_set__init_cap_with_seed(&next, new_cap, s->seed))
        return false;

    if (s->count > 0u)
    {
        for (uint32_t i = 0; i < s->capacity; ++i)
        {
            if (mu_ht__ctrl_is_full(s->ctrl[i]))
            {
                uint64_t k    = s->keys[i];
                uint64_t h    = mu_hash_u64(k, next.seed);
                uint32_t slot = mu_swiss_set__find_first_empty(&next, h);
                mu_ht__set_ctrl(next.ctrl, next.capacity, slot, mu_ht__h2(h));
                next.keys[slot] = k;
                ++next.count;
                --next.growth_left;
            }
        }
    }

    mu_swiss_set_destroy(s);
    *s = next;
    return true;
}

MU_INLINE bool mu_swiss_set_insert_ex(mu_swiss_set* s, uint64_t key, bool* out_inserted)
{
    MU_ASSERT(s);
    if (out_inserted)
        *out_inserted = false;
    if (s->capacity == 0u && !mu_swiss_set_init(s, 16u))
        return false;

    uint64_t h             = mu_hash_u64(key, s->seed);
    uint8_t  h2            = mu_ht__h2(h);
    uint32_t mask          = s->mask;
    uint32_t pos           = (uint32_t)mu_ht__h1(h) & mask;
    uint32_t step          = 0u;
    uint32_t first_deleted = UINT32_MAX;

    for (;;)
    {
        mu_ht__group_t g     = mu_ht__group_load(s->ctrl + pos);
        MU_PREFETCH_READ(&s->keys[pos], 3);
        mu_ht_mask_t   match = mu_ht__group_match(g, h2);
        while (match != 0u)
        {
            uint32_t slot = (pos + mu_ht__mask_next(&match)) & mask;
            if (MU_LIKELY(s->keys[slot] == key))
                return true;
        }
        if (first_deleted == UINT32_MAX)
        {
            mu_ht_mask_t md = mu_ht__group_match_empty_or_deleted(g);
            if (md != 0u)
                first_deleted = (pos + mu_ht__mask_next(&md)) & mask;
        }
        mu_ht_mask_t me = mu_ht__group_match_empty(g);
        if (MU_LIKELY(me != 0u))
        {
            uint32_t target    = (first_deleted != UINT32_MAX)
                               ? first_deleted
                               : ((pos + mu_ht__mask_next(&me)) & mask);
            bool     was_empty = (s->ctrl[target] == MU_HT_CTRL_EMPTY);
            if (MU_UNLIKELY(s->growth_left == 0u && was_empty))
            {
                bool same_cap = (s->count * 2u < s->capacity);
                if (!same_cap && s->capacity > 0x20000000u)
                    return false;
                uint32_t next_cap = same_cap ? s->capacity : (s->capacity * 2u);
                if (!mu_swiss_set_rehash(s, next_cap))
                    return false;
                target    = mu_swiss_set__find_first_empty(s, h);
                was_empty = true;
            }
            if (was_empty)
                --s->growth_left;
            mu_ht__set_ctrl(s->ctrl, s->capacity, target, h2);
            s->keys[target] = key;
            ++s->count;
            if (out_inserted)
                *out_inserted = true;
            return true;
        }

        step += MU_HT_GROUP_WIDTH;
        pos   = (pos + step) & mask;
    }
}

MU_INLINE bool mu_swiss_set_insert(mu_swiss_set* s, uint64_t key)
{
    return mu_swiss_set_insert_ex(s, key, NULL);
}

MU_INLINE bool mu_swiss_set_remove(mu_swiss_set* s, uint64_t key)
{
    if (!s || s->count == 0u)
        return false;

    uint64_t h    = mu_hash_u64(key, s->seed);
    uint8_t  h2   = mu_ht__h2(h);
    uint32_t mask = s->mask;
    uint32_t pos  = (uint32_t)mu_ht__h1(h) & mask;
    uint32_t step = 0u;

    for (;;)
    {
        mu_ht__group_t g     = mu_ht__group_load(s->ctrl + pos);
        mu_ht_mask_t   match = mu_ht__group_match(g, h2);
        while (match != 0u)
        {
            uint32_t slot = (pos + mu_ht__mask_next(&match)) & mask;
            if (MU_LIKELY(s->keys[slot] == key))
            {
                bool    can_empty = mu_ht__was_never_full(s->ctrl, s->capacity, slot);
                uint8_t mark      = can_empty ? MU_HT_CTRL_EMPTY : MU_HT_CTRL_DELETED;
                if (can_empty)
                    ++s->growth_left;
                mu_ht__set_ctrl(s->ctrl, s->capacity, slot, mark);
                --s->count;
                return true;
            }
        }
        if (MU_LIKELY(mu_ht__group_match_empty(g) != 0u))
            return false;

        step += MU_HT_GROUP_WIDTH;
        pos   = (pos + step) & mask;
    }
}

MU_END_EXTERN_C

#endif /* MU_SWISS_MAP_H */
