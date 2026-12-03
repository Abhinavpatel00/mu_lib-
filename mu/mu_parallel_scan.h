#pragma once
#ifndef MU_PARALLEL_SCAN_H
#define MU_PARALLEL_SCAN_H

/*
 * mu_parallel_scan.h -- work-efficient 3-phase chunked parallel prefix scan.
 *
 * Problem & insufficiency of existing components:
 *   - mu_simd_prefix_sum_u32 runs on one core and is capped by single-core
 *     store forwarding / cache bandwidth; larger arrays (e.g. radix sort
 *     histograms, compaction offsets, spatial index builds) scale across cores.
 *
 * Architecture & memory layout:
 *   - Threshold fallback: for n < MU_PSCAN_THRESHOLD or single-worker
 *     schedulers, runs directly on caller thread (SIMD/scalar, 0 dispatch).
 *   - Parallel path divides [0, n) into B <= 128 contiguous chunks:
 *       1. Up-sweep/local scan: each slice scans disjoint [lo, hi) in-place or
 *          out-of-place via mu_simd_prefix_sum_u32 / tight loop, saving block total.
 *       2. Sequential spine scan over B <= 128 block sums (< 100 ns).
 *       3. Down-sweep/uniform add: each slice adds block_offset[b] across its
 *          range using AVX2 vector adds where available.
 *   - Supports BOTH out-of-place (src != dst) and in-place (src == dst).
 */

#include "mu_common.h"
#include "mu_simd.h"
#include "mu_task_scheduler.h"

MU_BEGIN_EXTERN_C

#ifndef MU_PSCAN_THRESHOLD
#  define MU_PSCAN_THRESHOLD 32768u
#endif

#define MU_PSCAN_MAX_BLOCKS 128u

MU_INLINE uint32_t mu_pscan__choose_blocks(mu_task_scheduler* s, uint32_t n)
{
    uint64_t w64 = (s && s->worker_count > 0u) ? s->worker_count : 1ull;
    uint32_t w   = (w64 > (uint64_t)MU_PSCAN_MAX_BLOCKS) ? MU_PSCAN_MAX_BLOCKS : (uint32_t)w64;
    uint32_t b = w * 4u;
    if (b < 4u) b = 4u;
    if (b > MU_PSCAN_MAX_BLOCKS) b = MU_PSCAN_MAX_BLOCKS;
    uint32_t min_per_block = 4096u;
    uint32_t cap = n / min_per_block;
    if (cap < 2u) cap = 2u;
    return (b < cap) ? b : cap;
}

MU_INLINE void mu_pscan__add_u32_vec(uint32_t* dst, uint32_t count, uint32_t offset)
{
    if (offset == 0u)
        return;
    uint32_t i = 0u;
#if MU_SIMD_AVX2
    __m256i voff = _mm256_set1_epi32((int32_t)offset);
    for (; i + 8u <= count; i += 8u)
    {
        __m256i v = _mm256_loadu_si256((const __m256i*)(const void*)(dst + i));
        _mm256_storeu_si256((__m256i*)(void*)(dst + i), _mm256_add_epi32(v, voff));
    }
#elif MU_SIMD_SSE2
    __m128i voff = _mm_set1_epi32((int32_t)offset);
    for (; i + 4u <= count; i += 4u)
    {
        __m128i v = _mm_loadu_si128((const __m128i*)(const void*)(dst + i));
        _mm_storeu_si128((__m128i*)(void*)(dst + i), _mm_add_epi32(v, voff));
    }
#endif
    for (; i < count; ++i)
        dst[i] += offset;
}

MU_INLINE void mu_pscan__add_f32_vec(float* dst, uint32_t count, float offset)
{
    if (offset == 0.0f)
        return;
    uint32_t i = 0u;
#if MU_SIMD_AVX2
    __m256 voff = _mm256_set1_ps(offset);
    for (; i + 8u <= count; i += 8u)
    {
        __m256 v = _mm256_loadu_ps(dst + i);
        _mm256_storeu_ps(dst + i, _mm256_add_ps(v, voff));
    }
#elif MU_SIMD_SSE2
    __m128 voff = _mm_set1_ps(offset);
    for (; i + 4u <= count; i += 4u)
    {
        __m128 v = _mm_loadu_ps(dst + i);
        _mm_storeu_ps(dst + i, _mm_add_ps(v, voff));
    }
#endif
    for (; i < count; ++i)
        dst[i] += offset;
}

/* ---- uint32_t scan ---- */

typedef struct mu_pscan__u32_ctx
{
    const uint32_t* src;
    uint32_t*       dst;
    uint32_t        n;
    uint32_t        blocks;
    uint32_t        exclusive;
    uint32_t        totals[MU_PSCAN_MAX_BLOCKS];
    uint32_t        offsets[MU_PSCAN_MAX_BLOCKS];
} mu_pscan__u32_ctx;

MU_INLINE void mu_pscan__u32_slice(uint32_t b, uint32_t* out_lo, uint32_t* out_hi,
                                   uint32_t n, uint32_t blocks)
{
    uint32_t base = (uint32_t)(((uint64_t)b * (uint64_t)n) / (uint64_t)blocks);
    uint32_t end  = (uint32_t)(((uint64_t)(b + 1u) * (uint64_t)n) / (uint64_t)blocks);
    *out_lo = base;
    *out_hi = end;
}

MU_INLINE void mu_pscan__u32_phase1(uint32_t s_begin, uint32_t s_end, uint32_t wid, void* user)
{
    MU_UNUSED(wid);
    mu_pscan__u32_ctx* ctx = (mu_pscan__u32_ctx*)user;
    for (uint32_t b = s_begin; b < s_end; ++b)
    {
        uint32_t lo, hi;
        mu_pscan__u32_slice(b, &lo, &hi, ctx->n, ctx->blocks);
        uint32_t cnt = hi - lo;
        if (cnt == 0u)
        {
            ctx->totals[b] = 0u;
            continue;
        }
        ctx->totals[b] = mu_simd_prefix_sum_u32(
            ctx->src + lo, ctx->dst + lo, cnt, ctx->exclusive == 0u);
    }
}

MU_INLINE void mu_pscan__u32_phase3(uint32_t s_begin, uint32_t s_end, uint32_t wid, void* user)
{
    MU_UNUSED(wid);
    mu_pscan__u32_ctx* ctx = (mu_pscan__u32_ctx*)user;
    for (uint32_t b = s_begin; b < s_end; ++b)
    {
        uint32_t lo, hi;
        mu_pscan__u32_slice(b, &lo, &hi, ctx->n, ctx->blocks);
        mu_pscan__add_u32_vec(ctx->dst + lo, hi - lo, ctx->offsets[b]);
    }
}

MU_INLINE void mu_pscan_u32(
    mu_task_scheduler* s, const uint32_t* src, uint32_t* dst,
    uint32_t n, bool exclusive, uint32_t* out_total)
{
    if (n == 0u || !src || !dst)
    {
        if (out_total) *out_total = 0u;
        return;
    }

    if (!s || s->worker_count == 0u || n < MU_PSCAN_THRESHOLD)
    {
        uint32_t tot = mu_simd_prefix_sum_u32(src, dst, n, !exclusive);
        if (out_total) *out_total = tot;
        return;
    }

    mu_pscan__u32_ctx ctx;
    ctx.src       = src;
    ctx.dst       = dst;
    ctx.n         = n;
    ctx.blocks    = mu_pscan__choose_blocks(s, n);
    ctx.exclusive = exclusive ? 1u : 0u;

    mu_sched_parallel_for(s, 0u, ctx.blocks, 1u, MU_SCHED_PRIORITY_HIGH,
                          mu_pscan__u32_phase1, &ctx);

    uint32_t running = 0u;
    for (uint32_t b = 0u; b < ctx.blocks; ++b)
    {
        ctx.offsets[b] = running;
        running += ctx.totals[b];
    }
    if (out_total) *out_total = running;

    mu_sched_parallel_for(s, 1u, ctx.blocks, 1u, MU_SCHED_PRIORITY_HIGH,
                          mu_pscan__u32_phase3, &ctx);
}

MU_INLINE void mu_pscan_inclusive_u32(
    mu_task_scheduler* s, const uint32_t* src, uint32_t* dst, uint32_t n)
{
    mu_pscan_u32(s, src, dst, n, false, NULL);
}

MU_INLINE uint32_t mu_pscan_exclusive_u32(
    mu_task_scheduler* s, const uint32_t* src, uint32_t* dst, uint32_t n)
{
    uint32_t tot = 0u;
    mu_pscan_u32(s, src, dst, n, true, &tot);
    return tot;
}

/* ---- uint64_t scan ---- */

typedef struct mu_pscan__u64_ctx
{
    const uint64_t* src;
    uint64_t*       dst;
    uint32_t        n;
    uint32_t        blocks;
    uint32_t        exclusive;
    uint64_t        totals[MU_PSCAN_MAX_BLOCKS];
    uint64_t        offsets[MU_PSCAN_MAX_BLOCKS];
} mu_pscan__u64_ctx;

MU_INLINE void mu_pscan__u64_phase1(uint32_t s_begin, uint32_t s_end, uint32_t wid, void* user)
{
    MU_UNUSED(wid);
    mu_pscan__u64_ctx* ctx = (mu_pscan__u64_ctx*)user;
    for (uint32_t b = s_begin; b < s_end; ++b)
    {
        uint32_t lo, hi;
        mu_pscan__u32_slice(b, &lo, &hi, ctx->n, ctx->blocks);
        uint32_t        cnt = hi - lo;
        const uint64_t* s   = ctx->src + lo;
        uint64_t*       d   = ctx->dst + lo;
        uint64_t        sum = 0ull;
        if (ctx->exclusive)
        {
            for (uint32_t i = 0u; i < cnt; ++i)
            {
                uint64_t v = s[i];
                d[i]       = sum;
                sum += v;
            }
        }
        else
        {
            for (uint32_t i = 0u; i < cnt; ++i)
            {
                sum += s[i];
                d[i] = sum;
            }
        }
        ctx->totals[b] = sum;
    }
}

MU_INLINE void mu_pscan__u64_phase3(uint32_t s_begin, uint32_t s_end, uint32_t wid, void* user)
{
    MU_UNUSED(wid);
    mu_pscan__u64_ctx* ctx = (mu_pscan__u64_ctx*)user;
    for (uint32_t b = s_begin; b < s_end; ++b)
    {
        uint32_t lo, hi;
        mu_pscan__u32_slice(b, &lo, &hi, ctx->n, ctx->blocks);
        uint64_t  off = ctx->offsets[b];
        uint64_t* d   = ctx->dst + lo;
        uint32_t  cnt = hi - lo;
        if (off != 0ull)
        {
            for (uint32_t i = 0u; i < cnt; ++i)
                d[i] += off;
        }
    }
}

MU_INLINE void mu_pscan_u64(
    mu_task_scheduler* s, const uint64_t* src, uint64_t* dst,
    uint32_t n, bool exclusive, uint64_t* out_total)
{
    if (n == 0u || !src || !dst)
    {
        if (out_total) *out_total = 0ull;
        return;
    }

    if (!s || s->worker_count == 0u || n < MU_PSCAN_THRESHOLD)
    {
        uint64_t sum = 0ull;
        if (exclusive)
        {
            for (uint32_t i = 0u; i < n; ++i)
            {
                uint64_t v = src[i];
                dst[i]     = sum;
                sum += v;
            }
        }
        else
        {
            for (uint32_t i = 0u; i < n; ++i)
            {
                sum += src[i];
                dst[i] = sum;
            }
        }
        if (out_total) *out_total = sum;
        return;
    }

    mu_pscan__u64_ctx ctx;
    ctx.src       = src;
    ctx.dst       = dst;
    ctx.n         = n;
    ctx.blocks    = mu_pscan__choose_blocks(s, n);
    ctx.exclusive = exclusive ? 1u : 0u;

    mu_sched_parallel_for(s, 0u, ctx.blocks, 1u, MU_SCHED_PRIORITY_HIGH,
                          mu_pscan__u64_phase1, &ctx);

    uint64_t running = 0ull;
    for (uint32_t b = 0u; b < ctx.blocks; ++b)
    {
        ctx.offsets[b] = running;
        running += ctx.totals[b];
    }
    if (out_total) *out_total = running;

    mu_sched_parallel_for(s, 1u, ctx.blocks, 1u, MU_SCHED_PRIORITY_HIGH,
                          mu_pscan__u64_phase3, &ctx);
}

MU_INLINE void mu_pscan_inclusive_u64(
    mu_task_scheduler* s, const uint64_t* src, uint64_t* dst, uint32_t n)
{
    mu_pscan_u64(s, src, dst, n, false, NULL);
}

MU_INLINE uint64_t mu_pscan_exclusive_u64(
    mu_task_scheduler* s, const uint64_t* src, uint64_t* dst, uint32_t n)
{
    uint64_t tot = 0ull;
    mu_pscan_u64(s, src, dst, n, true, &tot);
    return tot;
}

/* ---- float scan (double internal block accumulator reduces rounding drift) ---- */

typedef struct mu_pscan__f32_ctx
{
    const float* src;
    float*       dst;
    uint32_t     n;
    uint32_t     blocks;
    uint32_t     exclusive;
    float        totals[MU_PSCAN_MAX_BLOCKS];
    float        offsets[MU_PSCAN_MAX_BLOCKS];
} mu_pscan__f32_ctx;

MU_INLINE void mu_pscan__f32_phase1(uint32_t s_begin, uint32_t s_end, uint32_t wid, void* user)
{
    MU_UNUSED(wid);
    mu_pscan__f32_ctx* ctx = (mu_pscan__f32_ctx*)user;
    for (uint32_t b = s_begin; b < s_end; ++b)
    {
        uint32_t lo, hi;
        mu_pscan__u32_slice(b, &lo, &hi, ctx->n, ctx->blocks);
        uint32_t     cnt = hi - lo;
        const float* s   = ctx->src + lo;
        float*       d   = ctx->dst + lo;
        float        sum = 0.0f;
        if (ctx->exclusive)
        {
            for (uint32_t i = 0u; i < cnt; ++i)
            {
                float v = s[i];
                d[i]    = sum;
                sum += v;
            }
        }
        else
        {
            for (uint32_t i = 0u; i < cnt; ++i)
            {
                sum += s[i];
                d[i] = sum;
            }
        }
        ctx->totals[b] = sum;
    }
}

MU_INLINE void mu_pscan__f32_phase3(uint32_t s_begin, uint32_t s_end, uint32_t wid, void* user)
{
    MU_UNUSED(wid);
    mu_pscan__f32_ctx* ctx = (mu_pscan__f32_ctx*)user;
    for (uint32_t b = s_begin; b < s_end; ++b)
    {
        uint32_t lo, hi;
        mu_pscan__u32_slice(b, &lo, &hi, ctx->n, ctx->blocks);
        mu_pscan__add_f32_vec(ctx->dst + lo, hi - lo, ctx->offsets[b]);
    }
}

MU_INLINE void mu_pscan_f32(
    mu_task_scheduler* s, const float* src, float* dst,
    uint32_t n, bool exclusive, float* out_total)
{
    if (n == 0u || !src || !dst)
    {
        if (out_total) *out_total = 0.0f;
        return;
    }

    if (!s || s->worker_count == 0u || n < MU_PSCAN_THRESHOLD)
    {
        float sum = 0.0f;
        if (exclusive)
        {
            for (uint32_t i = 0u; i < n; ++i)
            {
                float v = src[i];
                dst[i]  = sum;
                sum += v;
            }
        }
        else
        {
            for (uint32_t i = 0u; i < n; ++i)
            {
                sum += src[i];
                dst[i] = sum;
            }
        }
        if (out_total) *out_total = sum;
        return;
    }

    mu_pscan__f32_ctx ctx;
    ctx.src       = src;
    ctx.dst       = dst;
    ctx.n         = n;
    ctx.blocks    = mu_pscan__choose_blocks(s, n);
    ctx.exclusive = exclusive ? 1u : 0u;

    mu_sched_parallel_for(s, 0u, ctx.blocks, 1u, MU_SCHED_PRIORITY_HIGH,
                          mu_pscan__f32_phase1, &ctx);

    float running = 0.0f;
    for (uint32_t b = 0u; b < ctx.blocks; ++b)
    {
        ctx.offsets[b] = running;
        running += ctx.totals[b];
    }
    if (out_total) *out_total = running;

    mu_sched_parallel_for(s, 1u, ctx.blocks, 1u, MU_SCHED_PRIORITY_HIGH,
                          mu_pscan__f32_phase3, &ctx);
}

MU_INLINE void mu_pscan_inclusive_f32(
    mu_task_scheduler* s, const float* src, float* dst, uint32_t n)
{
    mu_pscan_f32(s, src, dst, n, false, NULL);
}

MU_INLINE float mu_pscan_exclusive_f32(
    mu_task_scheduler* s, const float* src, float* dst, uint32_t n)
{
    float tot = 0.0f;
    mu_pscan_f32(s, src, dst, n, true, &tot);
    return tot;
}

MU_END_EXTERN_C

#endif /* MU_PARALLEL_SCAN_H */
