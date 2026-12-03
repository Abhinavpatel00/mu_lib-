#pragma once
#ifndef MU_STABLE_VEC_H
#define MU_STABLE_VEC_H

/*
 * mu_stable_vec.h -- exponential chunk-directory stable vector.
 *
 * Problem & insufficiency of existing containers:
 *   - Dynamic flat arrays invalidate every element pointer on growth.
 *   - Fixed-chunk lists either require O(k) traversal or integer division per access.
 *
 * Memory layout & complexity:
 *   - Chunk k holds (MU_STABLE_VEC_BASE_CAP << k) = (64 << k) contiguous elements
 *     allocated via MU_CACHE_ALIGNED_MALLOC.
 *   - Index -> (chunk, slot) resolves in O(1) without division or modulo using a
 *     single BSR/CLZ on (index + 64).
 *   - Zero element relocation: existing pointers remain valid across unlimited pushes.
 */

#include "mu_common.h"

MU_BEGIN_EXTERN_C

#define MU_STABLE_VEC_BASE_SHIFT 6u
#define MU_STABLE_VEC_BASE_CAP   (1u << MU_STABLE_VEC_BASE_SHIFT) /* 64 */
#define MU_STABLE_VEC_MAX_CHUNKS 28u

typedef struct mu_stable_vec
{
    void*    chunks[MU_STABLE_VEC_MAX_CHUNKS];
    uint32_t elem_size;
    uint32_t elem_align;
    uint32_t count;
    uint32_t capacity;
    uint32_t num_chunks;
} mu_stable_vec;

typedef void (*mu_stable_vec_chunk_fn)(void* chunk_ptr, uint32_t chunk_count, void* user);

MU_FORCE_INLINE uint32_t mu_sv__bsr64(uint64_t x)
{
    MU_ASSERT(x > 0ull);
#if defined(__GNUC__) || defined(__clang__)
    return (uint32_t)(63 - __builtin_clzll(x));
#elif defined(_MSC_VER) && defined(_M_X64)
    unsigned long idx = 0;
    _BitScanReverse64(&idx, x);
    return (uint32_t)idx;
#else
    uint32_t r = 0u;
    while (x >>= 1)
        ++r;
    return r;
#endif
}

MU_FORCE_INLINE void mu_sv__locate(uint32_t index, uint32_t* out_chunk, uint32_t* out_slot)
{
    uint64_t shifted = (uint64_t)index + (uint64_t)MU_STABLE_VEC_BASE_CAP;
    uint32_t bit     = mu_sv__bsr64(shifted);
    *out_chunk       = bit - MU_STABLE_VEC_BASE_SHIFT;
    *out_slot        = (uint32_t)(shifted - (UINT64_C(1) << bit));
}

MU_INLINE bool mu_stable_vec_init(mu_stable_vec* v, uint32_t elem_size, uint32_t elem_align)
{
    MU_ASSERT(v);
    if (elem_size == 0u)
        return false;
    if (elem_align == 0u)
        elem_align = MU_CACHE_LINE_SIZE;
    if ((elem_align & (elem_align - 1u)) != 0u)
        return false;
    if (elem_align < (uint32_t)sizeof(void*))
        elem_align = (uint32_t)sizeof(void*);

    MU_MEMSET(v, 0, sizeof(*v));
    v->elem_size  = elem_size;
    v->elem_align = elem_align;
    return true;
}

MU_INLINE void mu_stable_vec_destroy(mu_stable_vec* v)
{
    if (!v)
        return;
    for (uint32_t c = 0u; c < v->num_chunks; ++c)
    {
        if (v->chunks[c])
            MU_ALIGNED_FREE(v->chunks[c]);
    }
    MU_MEMSET(v, 0, sizeof(*v));
}

MU_INLINE void mu_stable_vec_clear(mu_stable_vec* v)
{
    if (!v)
        return;
    v->count = 0u;
}

MU_INLINE bool mu_stable_vec_reserve(mu_stable_vec* v, uint32_t min_capacity)
{
    MU_ASSERT(v && v->elem_size > 0u);
    while (v->capacity < min_capacity)
    {
        if (v->num_chunks >= MU_STABLE_VEC_MAX_CHUNKS)
            return false;
        uint64_t ccap64 = (uint64_t)MU_STABLE_VEC_BASE_CAP << v->num_chunks;
        if (ccap64 > (uint64_t)UINT32_MAX - (uint64_t)v->capacity)
            return false;
        if (ccap64 > (uint64_t)(SIZE_MAX / (size_t)v->elem_size))
            return false;

        size_t bytes = (size_t)ccap64 * (size_t)v->elem_size;
        void*  mem   = MU_ALIGNED_MALLOC(bytes, (size_t)v->elem_align);
        if (!mem)
            return false;

        v->chunks[v->num_chunks++] = mem;
        v->capacity += (uint32_t)ccap64;
    }
    return true;
}

MU_INLINE void* mu_stable_vec_at(mu_stable_vec* v, uint32_t index)
{
    MU_ASSERT(v && index < v->count);
    uint32_t chunk, slot;
    mu_sv__locate(index, &chunk, &slot);
    return (uint8_t*)v->chunks[chunk] + (size_t)slot * (size_t)v->elem_size;
}

MU_INLINE const void* mu_stable_vec_at_const(const mu_stable_vec* v, uint32_t index)
{
    MU_ASSERT(v && index < v->count);
    uint32_t chunk, slot;
    mu_sv__locate(index, &chunk, &slot);
    return (const uint8_t*)v->chunks[chunk] + (size_t)slot * (size_t)v->elem_size;
}

MU_INLINE void* mu_stable_vec_push(mu_stable_vec* v, const void* elem)
{
    MU_ASSERT(v);
    if (v->count >= v->capacity)
    {
        uint32_t next_need = (v->capacity == 0u) ? MU_STABLE_VEC_BASE_CAP : (v->count + 1u);
        if (!mu_stable_vec_reserve(v, next_need))
            return NULL;
    }
    uint32_t idx = v->count++;
    void*    dst = mu_stable_vec_at(v, idx);
    if (elem)
        MU_MEMCPY(dst, elem, v->elem_size);
    else
        MU_MEMSET(dst, 0, v->elem_size);
    return dst;
}

MU_INLINE void mu_stable_vec_pop(mu_stable_vec* v)
{
    if (v && v->count > 0u)
        --v->count;
}

MU_INLINE uint32_t mu_stable_vec_count(const mu_stable_vec* v)
{
    return v ? v->count : 0u;
}

MU_INLINE void mu_stable_vec_for_each_chunk(
    mu_stable_vec* v, mu_stable_vec_chunk_fn fn, void* user)
{
    if (!v || !fn || v->count == 0u)
        return;

    uint32_t rem = v->count;
    for (uint32_t c = 0u; c < v->num_chunks && rem > 0u; ++c)
    {
        uint64_t cap64 = (uint64_t)MU_STABLE_VEC_BASE_CAP << c;
        uint32_t n     = (rem < cap64) ? rem : (uint32_t)cap64;
        fn(v->chunks[c], n, user);
        rem -= n;
    }
}

MU_END_EXTERN_C

#endif /* MU_STABLE_VEC_H */
