#pragma once
#ifndef MU_COLUMNAR_H
#define MU_COLUMNAR_H

/*
 * mu_columnar.h -- typed Struct-of-Arrays (SoA) columnar table for analytical & ECS scans.
 *
 * Problem & insufficiency of existing components:
 *   - AoS arrays waste cache lines when kernels read only 1 or 2 hot columns.
 *   - mu_ecs_transform_store hardcodes transform fields; mu_bulk_storage stores
 *     only single untyped blobs per instance.
 *
 * Memory layout & design:
 *   - Up to MU_COL_MAX_COLS (16) independent columns backed by ONE 64B-aligned
 *     slab (MU_CACHE_ALIGNED_MALLOC) where every column starts on a 64-byte boundary.
 *   - Single heap allocation/reallocation amortizes allocator cost across all
 *     columns and keeps column pages adjacent for lower TLB pressure.
 *   - O(1) swap-remove maintains dense packing; mu_simd kernels accelerate scans.
 */

#include "mu_common.h"
#include "mu_simd.h"

MU_BEGIN_EXTERN_C

#define MU_COL_MAX_COLS 16u

typedef struct mu_col_desc
{
    uint32_t    elem_size;
    const char* name;
} mu_col_desc;

typedef struct mu_col_table
{
    uint8_t* slab;
    size_t   slab_bytes;
    void*    cols[MU_COL_MAX_COLS];
    uint32_t elem_sizes[MU_COL_MAX_COLS];
    uint32_t col_count;
    uint32_t count;
    uint32_t capacity;
} mu_col_table;

MU_FORCE_INLINE size_t mu_col__align64(size_t v)
{
    return (v + 63u) & ~(size_t)63u;
}

MU_INLINE bool mu_col_table_reserve(mu_col_table* t, uint32_t min_cap)
{
    MU_ASSERT(t && t->col_count > 0u && t->col_count <= MU_COL_MAX_COLS);
    if (min_cap <= t->capacity)
        return true;

    uint32_t new_cap = (t->capacity == 0u) ? 64u : t->capacity;
    while (new_cap < min_cap)
    {
        if (new_cap > UINT32_MAX / 2u)
        {
            new_cap = min_cap;
            break;
        }
        new_cap *= 2u;
    }

    size_t total = 0u;
    size_t offsets[MU_COL_MAX_COLS];
    for (uint32_t c = 0u; c < t->col_count; ++c)
    {
        size_t es = (size_t)t->elem_sizes[c];
        if ((size_t)new_cap > (SIZE_MAX - 63u) / es)
            return false;
        size_t span = mu_col__align64((size_t)new_cap * es);
        if (span > SIZE_MAX - total)
            return false;
        offsets[c] = total;
        total += span;
    }

    uint8_t* new_slab = (uint8_t*)MU_CACHE_ALIGNED_MALLOC(total > 0u ? total : 64u);
    if (!new_slab)
        return false;

    if (t->slab && t->count > 0u)
    {
        for (uint32_t c = 0u; c < t->col_count; ++c)
            MU_MEMCPY(new_slab + offsets[c], t->cols[c],
                      (size_t)t->count * (size_t)t->elem_sizes[c]);
    }

    MU_CACHE_ALIGNED_FREE(t->slab);
    t->slab       = new_slab;
    t->slab_bytes = total;
    t->capacity   = new_cap;
    for (uint32_t c = 0u; c < t->col_count; ++c)
        t->cols[c] = new_slab + offsets[c];
    return true;
}

MU_INLINE bool mu_col_table_init(
    mu_col_table* t, const mu_col_desc* descs, uint32_t col_count, uint32_t initial_cap)
{
    MU_ASSERT(t);
    if (!descs || col_count == 0u || col_count > MU_COL_MAX_COLS)
        return false;

    MU_MEMSET(t, 0, sizeof(*t));
    for (uint32_t c = 0u; c < col_count; ++c)
    {
        if (descs[c].elem_size == 0u)
            return false;
        t->elem_sizes[c] = descs[c].elem_size;
    }
    t->col_count = col_count;
    return mu_col_table_reserve(t, (initial_cap < 16u) ? 16u : initial_cap);
}

MU_INLINE void mu_col_table_destroy(mu_col_table* t)
{
    if (!t)
        return;
    MU_CACHE_ALIGNED_FREE(t->slab);
    MU_MEMSET(t, 0, sizeof(*t));
}

MU_INLINE void mu_col_table_clear(mu_col_table* t)
{
    if (t)
        t->count = 0u;
}

MU_INLINE uint32_t mu_col_table_count(const mu_col_table* t)
{
    return t ? t->count : 0u;
}

MU_FORCE_INLINE void* mu_col_table_col(mu_col_table* t, uint32_t col_idx)
{
    MU_ASSERT(t && col_idx < t->col_count);
    return t->cols[col_idx];
}

MU_FORCE_INLINE const void* mu_col_table_col_const(const mu_col_table* t, uint32_t col_idx)
{
    MU_ASSERT(t && col_idx < t->col_count);
    return t->cols[col_idx];
}

MU_INLINE bool mu_col_table_push_row(
    mu_col_table* t, const void* const* col_vals, uint32_t* out_row)
{
    MU_ASSERT(t);
    if (t->count >= t->capacity)
    {
        if (t->capacity == UINT32_MAX || !mu_col_table_reserve(t, t->count + 1u))
            return false;
    }
    uint32_t row = t->count++;
    for (uint32_t c = 0u; c < t->col_count; ++c)
    {
        uint32_t es  = t->elem_sizes[c];
        uint8_t* dst = (uint8_t*)t->cols[c] + (size_t)row * (size_t)es;
        if (col_vals && col_vals[c])
            MU_MEMCPY(dst, col_vals[c], es);
        else
            MU_MEMSET(dst, 0, es);
    }
    if (out_row)
        *out_row = row;
    return true;
}

MU_INLINE bool mu_col_table_push_batch(
    mu_col_table* t, const void* const* col_arrays, uint32_t n)
{
    MU_ASSERT(t);
    if (n == 0u)
        return true;
    if (n > UINT32_MAX - t->count)
        return false;
    if (!mu_col_table_reserve(t, t->count + n))
        return false;

    uint32_t base = t->count;
    for (uint32_t c = 0u; c < t->col_count; ++c)
    {
        uint32_t es  = t->elem_sizes[c];
        uint8_t* dst = (uint8_t*)t->cols[c] + (size_t)base * (size_t)es;
        if (col_arrays && col_arrays[c])
            MU_MEMCPY(dst, col_arrays[c], (size_t)n * (size_t)es);
        else
            MU_MEMSET(dst, 0, (size_t)n * (size_t)es);
    }
    t->count += n;
    return true;
}

MU_INLINE bool mu_col_table_swap_remove(mu_col_table* t, uint32_t row)
{
    if (!t || row >= t->count)
        return false;
    uint32_t last = --t->count;
    if (row != last)
    {
        for (uint32_t c = 0u; c < t->col_count; ++c)
        {
            uint32_t es   = t->elem_sizes[c];
            uint8_t* base = (uint8_t*)t->cols[c];
            MU_MEMCPY(base + (size_t)row * (size_t)es,
                      base + (size_t)last * (size_t)es, es);
        }
    }
    return true;
}

MU_INLINE float mu_col_table_sum_f32(const mu_col_table* t, uint32_t col_idx)
{
    MU_ASSERT(t && col_idx < t->col_count && t->elem_sizes[col_idx] == sizeof(float));
    return mu_simd_sum_f32((const float*)t->cols[col_idx], t->count);
}

MU_INLINE void mu_col_table_minmax_f32(
    const mu_col_table* t, uint32_t col_idx, float* out_min, float* out_max)
{
    MU_ASSERT(t && col_idx < t->col_count && t->elem_sizes[col_idx] == sizeof(float));
    mu_simd_minmax_f32((const float*)t->cols[col_idx], t->count, out_min, out_max);
}

MU_INLINE uint32_t mu_col_table_filter_u32_range(
    const mu_col_table* t,
    uint32_t            col_idx,
    uint32_t            lo_inclusive,
    uint32_t            hi_inclusive,
    uint32_t*           out_rows,
    uint32_t            max_out)
{
    MU_ASSERT(t && col_idx < t->col_count && t->elem_sizes[col_idx] == sizeof(uint32_t));
    if (!out_rows || max_out == 0u)
        return 0u;
    const uint32_t* col = (const uint32_t*)t->cols[col_idx];
    uint32_t        hit = 0u;
    for (uint32_t i = 0u; i < t->count; ++i)
    {
        uint32_t v = col[i];
        if (v >= lo_inclusive && v <= hi_inclusive)
        {
            out_rows[hit++] = i;
            if (hit == max_out)
                break;
        }
    }
    return hit;
}

MU_INLINE uint32_t mu_col_table_filter_f32_gt(
    const mu_col_table* t,
    uint32_t            col_idx,
    float               threshold,
    uint32_t*           out_rows,
    uint32_t            max_out)
{
    MU_ASSERT(t && col_idx < t->col_count && t->elem_sizes[col_idx] == sizeof(float));
    if (!out_rows || max_out == 0u)
        return 0u;
    const float* col = (const float*)t->cols[col_idx];
    uint32_t     hit = 0u;
    for (uint32_t i = 0u; i < t->count; ++i)
    {
        if (col[i] > threshold)
        {
            out_rows[hit++] = i;
            if (hit == max_out)
                break;
        }
    }
    return hit;
}

MU_END_EXTERN_C

#endif /* MU_COLUMNAR_H */
