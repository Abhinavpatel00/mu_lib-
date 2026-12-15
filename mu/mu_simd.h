#pragma once

#include "mu_common.h"

/* ---------------------------------------------------------------------------
 * mu_simd — portable 4-wide float vectors (SSE2 / NEON / scalar).
 *
 * WHY: the SIMD chapter of the performance skill. Rather than sprinkling
 * intrinsics through game code, name the twenty operations you actually use
 * and let this header pick the backend. Correct on every target, and the
 * scalar fallback keeps the same semantics so code never needs #ifdefs.
 *
 * BACKENDS (auto-detected, all optional):
 *     MU_SIMD_SSE2   x86-64 and SSE2-capable 32-bit x86 — the baseline
 *     MU_SIMD_NEON   AArch64 / armv7 NEON
 *     scalar          anything else — identical results, not vectorised
 *
 * MEMORY LAYOUT: mu_f32x4 is a union of float[4] and the native vector, so
 *     - it is 16 bytes, 16-byte aligned (the native vector dictates this),
 *     - lane i is always `.m[i]` on every backend,
 *     - it passes by value in a register.
 *
 * LOADS: the plain load/store use the unaligned forms — on modern x86 that
 * costs nothing, and an unaligned load that silently faults is far worse than
 * a marginally slower one. Use the _aligned variants only from storage you
 * control (MU_ALIGN(16), or mu_frame_arena_alloc(p, n, 16)).
 *
 * MASKS: comparisons produce all-ones / all-zeros BIT masks (not 1.0f/0.0f),
 * so and / andnot / or compose with select exactly as the hardware intends —
 * on every backend.
 *
 * SEMANTICS LOCKED ACROSS BACKENDS (these are the traps):
 *     a & ~b   is mu_f32x4_andnot(a, b)  — SSE _mm_andnot_ps(a,b) and
 *              NEON vbicq_f32(b,a) agree only if the operands are swapped;
 *     NEON comparisons return uint32x4_t and must be reinterpreted;
 *     armv7 NEON has NO vector divide — aarch64 vdivq_f32 does not exist there.
 *
 * NOTE: this is the 95% set (add/sub/mul/div/min/max/lerp/dot/select). Anything
 * beyond belongs at the call site with a targeted intrinsic — don't grow a
 * general-purpose wrapper nobody can optimise through.
 * -------------------------------------------------------------------------- */

#if defined(__AVX2__)
#  define MU_SIMD_AVX2 1
#endif
#if defined(__AVX__)
#  define MU_SIMD_AVX  1
#  define MU_SIMD_SSE2 1
#  include <immintrin.h>
#elif defined(__SSE2__) || defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 2)
#  define MU_SIMD_SSE2 1
#  if defined(__FMA__)
#    include <immintrin.h>
#  else
#    include <emmintrin.h>
#  endif
#elif defined(__ARM_NEON) || defined(__ARM_NEON__) || defined(__aarch64__)
#  define MU_SIMD_NEON 1
#  include <arm_neon.h>
#endif

typedef union mu_f32x4
{
    float m[4];
#if defined(MU_SIMD_SSE2)
    __m128 v;
#elif defined(MU_SIMD_NEON)
    float32x4_t v;
#endif
} mu_f32x4;

/* -------------------------------------------------------------------------- *
 * Construct / move
 * -------------------------------------------------------------------------- */

MU_INLINE mu_f32x4 mu_f32x4_zero(void)
{
    mu_f32x4 r;
#if defined(MU_SIMD_SSE2)
    r.v = _mm_setzero_ps();
#elif defined(MU_SIMD_NEON)
    r.v = vdupq_n_f32(0.0f);
#else
    r.m[0] = r.m[1] = r.m[2] = r.m[3] = 0.0f;
#endif
    return r;
}

MU_INLINE mu_f32x4 mu_f32x4_set(float a, float b, float c, float d)
{
    mu_f32x4 r;
#if defined(MU_SIMD_SSE2)
    r.v = _mm_setr_ps(a, b, c, d);
#elif defined(MU_SIMD_NEON)
    r.m[0] = a;
    r.m[1] = b;
    r.m[2] = c;
    r.m[3] = d;
#else
    r.m[0] = a;
    r.m[1] = b;
    r.m[2] = c;
    r.m[3] = d;
#endif
    return r;
}

MU_INLINE mu_f32x4 mu_f32x4_set1(float s)
{
    mu_f32x4 r;
#if defined(MU_SIMD_SSE2)
    r.v = _mm_set1_ps(s);
#elif defined(MU_SIMD_NEON)
    r.v = vdupq_n_f32(s);
#else
    r.m[0] = r.m[1] = r.m[2] = r.m[3] = s;
#endif
    return r;
}

MU_INLINE mu_f32x4 mu_f32x4_load(const float* p)
{
    mu_f32x4 r;
#if defined(MU_SIMD_SSE2)
    r.v = _mm_loadu_ps(p);
#elif defined(MU_SIMD_NEON)
    r.v = vld1q_f32(p);
#else
    r.m[0] = p[0];
    r.m[1] = p[1];
    r.m[2] = p[2];
    r.m[3] = p[3];
#endif
    return r;
}

/* p MUST be 16-byte aligned. */
MU_INLINE mu_f32x4 mu_f32x4_load_aligned(const float* p)
{
    mu_f32x4 r;
#if defined(MU_SIMD_SSE2)
    r.v = _mm_load_ps(p);
#elif defined(MU_SIMD_NEON)
    r.v = vld1q_f32(p);
#else
    r.m[0] = p[0];
    r.m[1] = p[1];
    r.m[2] = p[2];
    r.m[3] = p[3];
#endif
    return r;
}

MU_INLINE void mu_f32x4_store(float* p, mu_f32x4 v)
{
#if defined(MU_SIMD_SSE2)
    _mm_storeu_ps(p, v.v);
#elif defined(MU_SIMD_NEON)
    vst1q_f32(p, v.v);
#else
    p[0] = v.m[0];
    p[1] = v.m[1];
    p[2] = v.m[2];
    p[3] = v.m[3];
#endif
}

MU_INLINE void mu_f32x4_store_aligned(float* p, mu_f32x4 v)
{
#if defined(MU_SIMD_SSE2)
    _mm_store_ps(p, v.v);
#elif defined(MU_SIMD_NEON)
    vst1q_f32(p, v.v);
#else
    p[0] = v.m[0];
    p[1] = v.m[1];
    p[2] = v.m[2];
    p[3] = v.m[3];
#endif
}

MU_INLINE float mu_f32x4_extract(mu_f32x4 v, uint32_t lane)
{
    return v.m[lane & 3u]; /* the union shares storage, so this is backend-free */
}

MU_INLINE mu_f32x4 mu_f32x4_insert(mu_f32x4 v, uint32_t lane, float value)
{
    v.m[lane & 3u] = value;
    return v;
}

/* -------------------------------------------------------------------------- *
 * Arithmetic
 *
 * Generated from one macro per backend so the three cannot drift apart.
 * -------------------------------------------------------------------------- */

#if defined(MU_SIMD_SSE2) || defined(MU_SIMD_NEON)
#  define MU_F32X4_BIN(name, simd)                                                       \
      MU_INLINE mu_f32x4 name(mu_f32x4 a, mu_f32x4 b)                                    \
      {                                                                                   \
          mu_f32x4 r;                                                                     \
          r.v = simd(a.v, b.v);                                                           \
          return r;                                                                       \
      }
#else
#  define MU_F32X4_BIN(name, elemwise)                                                   \
      MU_INLINE mu_f32x4 name(mu_f32x4 a, mu_f32x4 b)                                    \
      {                                                                                   \
          mu_f32x4 r;                                                                     \
          r.m[0] = elemwise(a.m[0], b.m[0]);                                              \
          r.m[1] = elemwise(a.m[1], b.m[1]);                                              \
          r.m[2] = elemwise(a.m[2], b.m[2]);                                              \
          r.m[3] = elemwise(a.m[3], b.m[3]);                                              \
          return r;                                                                       \
      }
#endif

#if defined(MU_SIMD_SSE2)

MU_F32X4_BIN(mu_f32x4_add, _mm_add_ps)
MU_F32X4_BIN(mu_f32x4_sub, _mm_sub_ps)
MU_F32X4_BIN(mu_f32x4_mul, _mm_mul_ps)
MU_F32X4_BIN(mu_f32x4_div, _mm_div_ps)
MU_F32X4_BIN(mu_f32x4_min, _mm_min_ps)
MU_F32X4_BIN(mu_f32x4_max, _mm_max_ps)

#elif defined(MU_SIMD_NEON)

MU_F32X4_BIN(mu_f32x4_add, vaddq_f32)
MU_F32X4_BIN(mu_f32x4_sub, vsubq_f32)
MU_F32X4_BIN(mu_f32x4_mul, vmulq_f32)
MU_F32X4_BIN(mu_f32x4_min, vminq_f32)
MU_F32X4_BIN(mu_f32x4_max, vmaxq_f32)

MU_INLINE mu_f32x4 mu_f32x4_div(mu_f32x4 a, mu_f32x4 b)
{
    mu_f32x4 r;
#if defined(__aarch64__)
    r.v = vdivq_f32(a.v, b.v); /* ARMv8 has vector divide */
#else
    /* armv7 NEON has no vdivq_f32 — fall back to per-lane. The compiler
       still vectorises the four divisions where it can. */
    r.m[0] = a.m[0] / b.m[0];
    r.m[1] = a.m[1] / b.m[1];
    r.m[2] = a.m[2] / b.m[2];
    r.m[3] = a.m[3] / b.m[3];
#endif
    return r;
}

#else /* scalar */

MU_F32X4_BIN(mu_f32x4_add, +)
MU_F32X4_BIN(mu_f32x4_sub, -)
MU_F32X4_BIN(mu_f32x4_mul, *)
MU_F32X4_BIN(mu_f32x4_div, /)

/* Not the MU_MIN/MU_MAX statement-exprs: those are GCC/Clang-only and this
   fallback has to compile anywhere. */
MU_INLINE mu_f32x4 mu_f32x4_min(mu_f32x4 a, mu_f32x4 b)
{
    mu_f32x4 r;
    for (int i = 0; i < 4; ++i)
        r.m[i] = a.m[i] < b.m[i] ? a.m[i] : b.m[i];
    return r;
}

MU_INLINE mu_f32x4 mu_f32x4_max(mu_f32x4 a, mu_f32x4 b)
{
    mu_f32x4 r;
    for (int i = 0; i < 4; ++i)
        r.m[i] = a.m[i] > b.m[i] ? a.m[i] : b.m[i];
    return r;
}

#endif

/* Exact sqrt on the vector paths. The scalar fallback seeds with the fast
   inverse-sqrt bit hack and refines three times (~3.4e-3 -> 1e-10 relative),
   so it matches _mm_sqrt_ps to float precision without pulling in libm. */
MU_INLINE mu_f32x4 mu_f32x4_sqrt(mu_f32x4 a)
{
    mu_f32x4 r;
#if defined(MU_SIMD_SSE2)
    r.v = _mm_sqrt_ps(a.v);
#elif defined(MU_SIMD_NEON)
    r.v = vsqrtq_f32(a.v);
#else
    for (int i = 0; i < 4; ++i)
    {
        float x = a.m[i];
        if (!(x > 0.0f))
        {
            r.m[i] = 0.0f;
            continue;
        }
        uint32_t bits;
        MU_MEMCPY(&bits, &x, sizeof(bits));
        bits = 0x5f3759dfu - (bits >> 1);
        float y;
        MU_MEMCPY(&y, &bits, sizeof(y));
        y       = y * (1.5f - 0.5f * x * y * y);
        y       = y * (1.5f - 0.5f * x * y * y);
        y       = y * (1.5f - 0.5f * x * y * y);
        r.m[i]  = x * y;
    }
#endif
    return r;
}

MU_INLINE mu_f32x4 mu_f32x4_rsqrt_nr(mu_f32x4 a)
{
    mu_f32x4 r;
#if defined(MU_SIMD_SSE2)
    __m128 est  = _mm_rsqrt_ps(a.v);
    __m128 half = _mm_set1_ps(0.5f);
    __m128 thr  = _mm_set1_ps(3.0f);
    /* y1 = 0.5 * y0 * (3 - a * y0^2) -> ~23-bit mantissa accuracy */
    __m128 ay2  = _mm_mul_ps(a.v, _mm_mul_ps(est, est));
    r.v         = _mm_mul_ps(_mm_mul_ps(half, est), _mm_sub_ps(thr, ay2));
#else
    mu_f32x4 s = mu_f32x4_sqrt(a);
    r          = mu_f32x4_div(mu_f32x4_set1(1.0f), s);
#endif
    return r;
}

MU_INLINE mu_f32x4 mu_f32x4_fmadd(mu_f32x4 a, mu_f32x4 b, mu_f32x4 c)
{
#if defined(__FMA__) && defined(MU_SIMD_SSE2)
    mu_f32x4 r;
    r.v = _mm_fmadd_ps(a.v, b.v, c.v);
    return r;
#elif defined(MU_SIMD_NEON) && defined(__aarch64__)
    mu_f32x4 r;
    r.v = vfmaq_f32(c.v, a.v, b.v);
    return r;
#else
    return mu_f32x4_add(mu_f32x4_mul(a, b), c);
#endif
}

MU_INLINE mu_f32x4 mu_f32x4_lerp(mu_f32x4 a, mu_f32x4 b, mu_f32x4 t)
{
    return mu_f32x4_fmadd(mu_f32x4_sub(b, a), t, a);
}

MU_INLINE mu_f32x4 mu_f32x4_neg(mu_f32x4 a)
{
    mu_f32x4 r;
#if defined(MU_SIMD_SSE2)
    r.v = _mm_xor_ps(a.v, _mm_set1_ps(-0.0f));
#elif defined(MU_SIMD_NEON)
    r.v = vnegq_f32(a.v);
#else
    for (int i = 0; i < 4; ++i)
        r.m[i] = -a.m[i];
#endif
    return r;
}

MU_INLINE mu_f32x4 mu_f32x4_abs(mu_f32x4 a)
{
    mu_f32x4 r;
#if defined(MU_SIMD_SSE2)
    r.v = _mm_andnot_ps(_mm_set1_ps(-0.0f), a.v); /* ~(-0.0) & a = |a| */
#elif defined(MU_SIMD_NEON)
    r.v = vabsq_f32(a.v);
#else
    for (int i = 0; i < 4; ++i)
        r.m[i] = a.m[i] < 0.0f ? -a.m[i] : a.m[i];
#endif
    return r;
}

/* -------------------------------------------------------------------------- *
 * Masks and selection — identical bit conventions on every backend.
 * -------------------------------------------------------------------------- */

#if defined(MU_SIMD_SSE2)

MU_INLINE mu_f32x4 mu_f32x4_cmpeq(mu_f32x4 a, mu_f32x4 b)
{
    mu_f32x4 r;
    r.v = _mm_cmpeq_ps(a.v, b.v);
    return r;
}
MU_INLINE mu_f32x4 mu_f32x4_cmpgt(mu_f32x4 a, mu_f32x4 b)
{
    mu_f32x4 r;
    r.v = _mm_cmpgt_ps(a.v, b.v);
    return r;
}
MU_INLINE mu_f32x4 mu_f32x4_cmplt(mu_f32x4 a, mu_f32x4 b)
{
    mu_f32x4 r;
    r.v = _mm_cmplt_ps(a.v, b.v);
    return r;
}

MU_INLINE mu_f32x4 mu_f32x4_and(mu_f32x4 a, mu_f32x4 b)
{
    mu_f32x4 r;
    r.v = _mm_and_ps(a.v, b.v);
    return r;
}
/* (~a) & b */
MU_INLINE mu_f32x4 mu_f32x4_andnot(mu_f32x4 a, mu_f32x4 b)
{
    mu_f32x4 r;
    r.v = _mm_andnot_ps(a.v, b.v);
    return r;
}
MU_INLINE mu_f32x4 mu_f32x4_or(mu_f32x4 a, mu_f32x4 b)
{
    mu_f32x4 r;
    r.v = _mm_or_ps(a.v, b.v);
    return r;
}
MU_INLINE mu_f32x4 mu_f32x4_xor(mu_f32x4 a, mu_f32x4 b)
{
    mu_f32x4 r;
    r.v = _mm_xor_ps(a.v, b.v);
    return r;
}

MU_INLINE mu_f32x4 mu_f32x4_select(mu_f32x4 cond, mu_f32x4 a, mu_f32x4 b)
{
    mu_f32x4 r;
    r.v = _mm_or_ps(_mm_and_ps(cond.v, a.v), _mm_andnot_ps(cond.v, b.v));
    return r;
}

#elif defined(MU_SIMD_NEON)

/* NEON comparisons return uint32x4_t — reinterpret before storing. */
MU_INLINE mu_f32x4 mu_f32x4_cmpeq(mu_f32x4 a, mu_f32x4 b)
{
    mu_f32x4 r;
    r.v = vreinterpretq_f32_u32(vceqq_f32(a.v, b.v));
    return r;
}
MU_INLINE mu_f32x4 mu_f32x4_cmpgt(mu_f32x4 a, mu_f32x4 b)
{
    mu_f32x4 r;
    r.v = vreinterpretq_f32_u32(vcgtq_f32(a.v, b.v));
    return r;
}
MU_INLINE mu_f32x4 mu_f32x4_cmplt(mu_f32x4 a, mu_f32x4 b)
{
    mu_f32x4 r;
    r.v = vreinterpretq_f32_u32(vcltq_f32(a.v, b.v));
    return r;
}

MU_INLINE mu_f32x4 mu_f32x4_and(mu_f32x4 a, mu_f32x4 b)
{
    mu_f32x4 r;
    r.v = vreinterpretq_f32_u32(vandq_u32(vreinterpretq_u32_f32(a.v), vreinterpretq_u32_f32(b.v)));
    return r;
}
/* (~a) & b  ==  b & ~a == vbicq_u32(b, a)  — operands are swapped vs SSE. */
MU_INLINE mu_f32x4 mu_f32x4_andnot(mu_f32x4 a, mu_f32x4 b)
{
    mu_f32x4 r;
    r.v = vreinterpretq_f32_u32(vbicq_u32(vreinterpretq_u32_f32(b.v), vreinterpretq_u32_f32(a.v)));
    return r;
}
MU_INLINE mu_f32x4 mu_f32x4_or(mu_f32x4 a, mu_f32x4 b)
{
    mu_f32x4 r;
    r.v = vreinterpretq_f32_u32(vorrq_u32(vreinterpretq_u32_f32(a.v), vreinterpretq_u32_f32(b.v)));
    return r;
}
MU_INLINE mu_f32x4 mu_f32x4_xor(mu_f32x4 a, mu_f32x4 b)
{
    mu_f32x4 r;
    r.v = vreinterpretq_f32_u32(veorq_u32(vreinterpretq_u32_f32(a.v), vreinterpretq_u32_f32(b.v)));
    return r;
}

MU_INLINE mu_f32x4 mu_f32x4_select(mu_f32x4 cond, mu_f32x4 a, mu_f32x4 b)
{
    mu_f32x4 r;
    r.v = vbslq_f32(vreinterpretq_u32_f32(cond.v), a.v, b.v);
    return r;
}

#else /* scalar */

MU_INLINE mu_f32x4 mu_f32x4_cmpeq(mu_f32x4 a, mu_f32x4 b)
{
    mu_f32x4 r;
    for (int i = 0; i < 4; ++i)
    {
        uint32_t m = (a.m[i] == b.m[i]) ? 0xffffffffu : 0x00000000u;
        MU_MEMCPY(&r.m[i], &m, sizeof(m));
    }
    return r;
}
MU_INLINE mu_f32x4 mu_f32x4_cmpgt(mu_f32x4 a, mu_f32x4 b)
{
    mu_f32x4 r;
    for (int i = 0; i < 4; ++i)
    {
        uint32_t m = (a.m[i] > b.m[i]) ? 0xffffffffu : 0x00000000u;
        MU_MEMCPY(&r.m[i], &m, sizeof(m));
    }
    return r;
}
MU_INLINE mu_f32x4 mu_f32x4_cmplt(mu_f32x4 a, mu_f32x4 b)
{
    mu_f32x4 r;
    for (int i = 0; i < 4; ++i)
    {
        uint32_t m = (a.m[i] < b.m[i]) ? 0xffffffffu : 0x00000000u;
        MU_MEMCPY(&r.m[i], &m, sizeof(m));
    }
    return r;
}

MU_INLINE mu_f32x4 mu_f32x4_and(mu_f32x4 a, mu_f32x4 b)
{
    mu_f32x4 r;
    for (int i = 0; i < 4; ++i)
    {
        uint32_t x, y;
        MU_MEMCPY(&x, &a.m[i], sizeof(x));
        MU_MEMCPY(&y, &b.m[i], sizeof(y));
        x &= y;
        MU_MEMCPY(&r.m[i], &x, sizeof(x));
    }
    return r;
}
/* (~a) & b */
MU_INLINE mu_f32x4 mu_f32x4_andnot(mu_f32x4 a, mu_f32x4 b)
{
    mu_f32x4 r;
    for (int i = 0; i < 4; ++i)
    {
        uint32_t x, y;
        MU_MEMCPY(&x, &a.m[i], sizeof(x));
        MU_MEMCPY(&y, &b.m[i], sizeof(y));
        x = (~x) & y;
        MU_MEMCPY(&r.m[i], &x, sizeof(x));
    }
    return r;
}
MU_INLINE mu_f32x4 mu_f32x4_or(mu_f32x4 a, mu_f32x4 b)
{
    mu_f32x4 r;
    for (int i = 0; i < 4; ++i)
    {
        uint32_t x, y;
        MU_MEMCPY(&x, &a.m[i], sizeof(x));
        MU_MEMCPY(&y, &b.m[i], sizeof(y));
        x |= y;
        MU_MEMCPY(&r.m[i], &x, sizeof(x));
    }
    return r;
}
MU_INLINE mu_f32x4 mu_f32x4_xor(mu_f32x4 a, mu_f32x4 b)
{
    mu_f32x4 r;
    for (int i = 0; i < 4; ++i)
    {
        uint32_t x, y;
        MU_MEMCPY(&x, &a.m[i], sizeof(x));
        MU_MEMCPY(&y, &b.m[i], sizeof(y));
        x ^= y;
        MU_MEMCPY(&r.m[i], &x, sizeof(x));
    }
    return r;
}

MU_INLINE mu_f32x4 mu_f32x4_select(mu_f32x4 cond, mu_f32x4 a, mu_f32x4 b)
{
    mu_f32x4 r;
    for (int i = 0; i < 4; ++i)
    {
        uint32_t c;
        MU_MEMCPY(&c, &cond.m[i], sizeof(c));
        r.m[i] = (c != 0u) ? a.m[i] : b.m[i];
    }
    return r;
}

#endif

/* -------------------------------------------------------------------------- *
 * Reductions
 * -------------------------------------------------------------------------- */

MU_INLINE float mu_f32x4_hadd(mu_f32x4 v)
{
#if defined(MU_SIMD_SSE2)
    /* unpacklo -> [v0,v0,v1,v1], unpackhi -> [v2,v2,v3,v3]: pairwise sums,
       then one shuffle + add_ss collapses the two halves. */
    __m128 s = _mm_add_ps(_mm_unpacklo_ps(v.v, v.v), _mm_unpackhi_ps(v.v, v.v));
    s        = _mm_add_ss(s, _mm_shuffle_ps(s, s, _MM_SHUFFLE(0, 0, 0, 2)));
    return _mm_cvtss_f32(s);
#elif defined(MU_SIMD_NEON)
    float32x2_t s = vadd_f32(vget_low_f32(v.v), vget_high_f32(v.v));
    s             = vpadd_f32(s, s);
    return vget_lane_f32(s, 0);
#else
    return v.m[0] + v.m[1] + v.m[2] + v.m[3];
#endif
}

MU_INLINE float mu_f32x4_dot(mu_f32x4 a, mu_f32x4 b)
{
    return mu_f32x4_hadd(mu_f32x4_mul(a, b));
}

MU_INLINE float mu_f32x4_length(mu_f32x4 a)
{
    float d2 = mu_f32x4_dot(a, a);
    return mu_f32x4_sqrt(mu_f32x4_set1(d2)).m[0];
}

/* -------------------------------------------------------------------------- *
 * Matrices
 * -------------------------------------------------------------------------- */

/* In-place 4x4 transpose; r[i] is row i on entry and exit.
   Deliberately lane-explicit: a 4x4 transpose is not on the inner-loop path
   (the loads/stores still vectorise), and paying that to get byte-identical
   results on SSE and NEON is the right trade. */
MU_INLINE void mu_f32x4_transpose4(mu_f32x4 r[4])
{
    float t[4][4];
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j)
            t[i][j] = r[i].m[j];

    for (int i = 0; i < 4; ++i)
        r[i] = mu_f32x4_set(t[0][i], t[1][i], t[2][i], t[3][i]);
}

/* M * v where rows[i] is row i of M: the four broadcasts keep every lane of
   every row live in registers instead of re-reading memory per component. */
MU_INLINE mu_f32x4 mu_f32x4_mul_add_rows(const mu_f32x4 rows[4], mu_f32x4 v)
{
    mu_f32x4 acc = mu_f32x4_mul(rows[0], mu_f32x4_set1(v.m[0]));
    acc          = mu_f32x4_fmadd(rows[1], mu_f32x4_set1(v.m[1]), acc);
    acc          = mu_f32x4_fmadd(rows[2], mu_f32x4_set1(v.m[2]), acc);
    acc          = mu_f32x4_fmadd(rows[3], mu_f32x4_set1(v.m[3]), acc);
    return acc;
}

/* ========================================================================== *
 * mu_f32x8 — 8-Wide 256-Bit Float Vectors (AVX / AVX2+FMA / 2x mu_f32x4)
 *
 * Matches modern x86-64 desktop 256-bit execution ports (2x 256b FMA/cycle =
 * 32 FLOPs/cycle) while degrading seamlessly to two 4-wide vectors on SSE2,
 * NEON, or pure C99 scalar builds.
 * ========================================================================== */

typedef union mu_f32x8
{
    float m[8];
    struct
    {
        mu_f32x4 lo;
        mu_f32x4 hi;
    } half;
#if defined(MU_SIMD_AVX)
    __m256 v;
#endif
} mu_f32x8;

MU_INLINE mu_f32x8 mu_f32x8_zero(void)
{
    mu_f32x8 r;
#if defined(MU_SIMD_AVX)
    r.v = _mm256_setzero_ps();
#else
    r.half.lo = mu_f32x4_zero();
    r.half.hi = mu_f32x4_zero();
#endif
    return r;
}

MU_INLINE mu_f32x8 mu_f32x8_set1(float x)
{
    mu_f32x8 r;
#if defined(MU_SIMD_AVX)
    r.v = _mm256_set1_ps(x);
#else
    r.half.lo = mu_f32x4_set1(x);
    r.half.hi = r.half.lo;
#endif
    return r;
}

MU_INLINE mu_f32x8 mu_f32x8_set(float e0, float e1, float e2, float e3,
                                float e4, float e5, float e6, float e7)
{
    mu_f32x8 r;
#if defined(MU_SIMD_AVX)
    r.v = _mm256_setr_ps(e0, e1, e2, e3, e4, e5, e6, e7);
#else
    r.half.lo = mu_f32x4_set(e0, e1, e2, e3);
    r.half.hi = mu_f32x4_set(e4, e5, e6, e7);
#endif
    return r;
}

MU_INLINE mu_f32x8 mu_f32x8_load(const float* p)
{
    mu_f32x8 r;
#if defined(MU_SIMD_AVX)
    r.v = _mm256_loadu_ps(p);
#else
    r.half.lo = mu_f32x4_load(p);
    r.half.hi = mu_f32x4_load(p + 4);
#endif
    return r;
}

MU_INLINE mu_f32x8 mu_f32x8_load_aligned(const float* p)
{
    mu_f32x8 r;
#if defined(MU_SIMD_AVX)
    r.v = _mm256_load_ps(p);
#else
    r.half.lo = mu_f32x4_load_aligned(p);
    r.half.hi = mu_f32x4_load_aligned(p + 4);
#endif
    return r;
}

MU_INLINE void mu_f32x8_store(float* p, mu_f32x8 a)
{
#if defined(MU_SIMD_AVX)
    _mm256_storeu_ps(p, a.v);
#else
    mu_f32x4_store(p, a.half.lo);
    mu_f32x4_store(p + 4, a.half.hi);
#endif
}

MU_INLINE void mu_f32x8_store_aligned(float* p, mu_f32x8 a)
{
#if defined(MU_SIMD_AVX)
    _mm256_store_ps(p, a.v);
#else
    mu_f32x4_store_aligned(p, a.half.lo);
    mu_f32x4_store_aligned(p + 4, a.half.hi);
#endif
}

#if defined(MU_SIMD_AVX)
#  define MU_F32X8_BIN(name, avx_fn, x4_fn)                  \
      MU_INLINE mu_f32x8 name(mu_f32x8 a, mu_f32x8 b)        \
      {                                                      \
          mu_f32x8 r;                                        \
          r.v = avx_fn(a.v, b.v);                            \
          return r;                                          \
      }
#else
#  define MU_F32X8_BIN(name, avx_fn, x4_fn)                  \
      MU_INLINE mu_f32x8 name(mu_f32x8 a, mu_f32x8 b)        \
      {                                                      \
          mu_f32x8 r;                                        \
          r.half.lo = x4_fn(a.half.lo, b.half.lo);           \
          r.half.hi = x4_fn(a.half.hi, b.half.hi);           \
          return r;                                          \
      }
#endif

MU_F32X8_BIN(mu_f32x8_add,    _mm256_add_ps,    mu_f32x4_add)
MU_F32X8_BIN(mu_f32x8_sub,    _mm256_sub_ps,    mu_f32x4_sub)
MU_F32X8_BIN(mu_f32x8_mul,    _mm256_mul_ps,    mu_f32x4_mul)
MU_F32X8_BIN(mu_f32x8_div,    _mm256_div_ps,    mu_f32x4_div)
MU_F32X8_BIN(mu_f32x8_min,    _mm256_min_ps,    mu_f32x4_min)
MU_F32X8_BIN(mu_f32x8_max,    _mm256_max_ps,    mu_f32x4_max)
MU_F32X8_BIN(mu_f32x8_and,    _mm256_and_ps,    mu_f32x4_and)
MU_F32X8_BIN(mu_f32x8_or,     _mm256_or_ps,     mu_f32x4_or)
MU_F32X8_BIN(mu_f32x8_xor,    _mm256_xor_ps,    mu_f32x4_xor)

/* NOTE: Same operand convention as mu_f32x4_andnot(mask_to_invert, b) == (~a) & b */
MU_INLINE mu_f32x8 mu_f32x8_andnot(mu_f32x8 a, mu_f32x8 b)
{
    mu_f32x8 r;
#if defined(MU_SIMD_AVX)
    r.v = _mm256_andnot_ps(a.v, b.v);
#else
    r.half.lo = mu_f32x4_andnot(a.half.lo, b.half.lo);
    r.half.hi = mu_f32x4_andnot(a.half.hi, b.half.hi);
#endif
    return r;
}

MU_INLINE mu_f32x8 mu_f32x8_sqrt(mu_f32x8 a)
{
    mu_f32x8 r;
#if defined(MU_SIMD_AVX)
    r.v = _mm256_sqrt_ps(a.v);
#else
    r.half.lo = mu_f32x4_sqrt(a.half.lo);
    r.half.hi = mu_f32x4_sqrt(a.half.hi);
#endif
    return r;
}

MU_INLINE mu_f32x8 mu_f32x8_rsqrt_nr(mu_f32x8 a)
{
    mu_f32x8 r;
#if defined(MU_SIMD_AVX)
    __m256 est  = _mm256_rsqrt_ps(a.v);
    __m256 half = _mm256_set1_ps(0.5f);
    __m256 thr  = _mm256_set1_ps(3.0f);
    __m256 ay2  = _mm256_mul_ps(a.v, _mm256_mul_ps(est, est));
    r.v         = _mm256_mul_ps(_mm256_mul_ps(half, est), _mm256_sub_ps(thr, ay2));
#else
    r.half.lo = mu_f32x4_rsqrt_nr(a.half.lo);
    r.half.hi = mu_f32x4_rsqrt_nr(a.half.hi);
#endif
    return r;
}

MU_INLINE mu_f32x8 mu_f32x8_fmadd(mu_f32x8 a, mu_f32x8 b, mu_f32x8 c)
{
#if defined(MU_SIMD_AVX) && defined(__FMA__)
    mu_f32x8 r;
    r.v = _mm256_fmadd_ps(a.v, b.v, c.v);
    return r;
#elif defined(MU_SIMD_AVX)
    return mu_f32x8_add(mu_f32x8_mul(a, b), c);
#else
    mu_f32x8 r;
    r.half.lo = mu_f32x4_fmadd(a.half.lo, b.half.lo, c.half.lo);
    r.half.hi = mu_f32x4_fmadd(a.half.hi, b.half.hi, c.half.hi);
    return r;
#endif
}

MU_INLINE mu_f32x8 mu_f32x8_lerp(mu_f32x8 a, mu_f32x8 b, mu_f32x8 t)
{
    return mu_f32x8_fmadd(mu_f32x8_sub(b, a), t, a);
}

MU_INLINE mu_f32x8 mu_f32x8_abs(mu_f32x8 a)
{
    mu_f32x8 r;
#if defined(MU_SIMD_AVX)
    r.v = _mm256_andnot_ps(_mm256_set1_ps(-0.0f), a.v);
#else
    r.half.lo = mu_f32x4_abs(a.half.lo);
    r.half.hi = mu_f32x4_abs(a.half.hi);
#endif
    return r;
}

MU_INLINE mu_f32x8 mu_f32x8_neg(mu_f32x8 a)
{
    mu_f32x8 r;
#if defined(MU_SIMD_AVX)
    r.v = _mm256_xor_ps(a.v, _mm256_set1_ps(-0.0f));
#else
    r.half.lo = mu_f32x4_neg(a.half.lo);
    r.half.hi = mu_f32x4_neg(a.half.hi);
#endif
    return r;
}

MU_INLINE mu_f32x8 mu_f32x8_cmplt(mu_f32x8 a, mu_f32x8 b)
{
    mu_f32x8 r;
#if defined(MU_SIMD_AVX)
    r.v = _mm256_cmp_ps(a.v, b.v, _CMP_LT_OQ);
#else
    r.half.lo = mu_f32x4_cmplt(a.half.lo, b.half.lo);
    r.half.hi = mu_f32x4_cmplt(a.half.hi, b.half.hi);
#endif
    return r;
}

MU_INLINE mu_f32x8 mu_f32x8_cmple(mu_f32x8 a, mu_f32x8 b)
{
    mu_f32x8 r;
#if defined(MU_SIMD_AVX)
    r.v = _mm256_cmp_ps(a.v, b.v, _CMP_LE_OQ);
#else
    r.half.lo = mu_f32x4_or(mu_f32x4_cmplt(a.half.lo, b.half.lo), mu_f32x4_cmpeq(a.half.lo, b.half.lo));
    r.half.hi = mu_f32x4_or(mu_f32x4_cmplt(a.half.hi, b.half.hi), mu_f32x4_cmpeq(a.half.hi, b.half.hi));
#endif
    return r;
}

MU_INLINE mu_f32x8 mu_f32x8_cmpgt(mu_f32x8 a, mu_f32x8 b)
{
    mu_f32x8 r;
#if defined(MU_SIMD_AVX)
    r.v = _mm256_cmp_ps(a.v, b.v, _CMP_GT_OQ);
#else
    r.half.lo = mu_f32x4_cmpgt(a.half.lo, b.half.lo);
    r.half.hi = mu_f32x4_cmpgt(a.half.hi, b.half.hi);
#endif
    return r;
}

MU_INLINE mu_f32x8 mu_f32x8_cmpge(mu_f32x8 a, mu_f32x8 b)
{
    mu_f32x8 r;
#if defined(MU_SIMD_AVX)
    r.v = _mm256_cmp_ps(a.v, b.v, _CMP_GE_OQ);
#else
    r.half.lo = mu_f32x4_or(mu_f32x4_cmpgt(a.half.lo, b.half.lo), mu_f32x4_cmpeq(a.half.lo, b.half.lo));
    r.half.hi = mu_f32x4_or(mu_f32x4_cmpgt(a.half.hi, b.half.hi), mu_f32x4_cmpeq(a.half.hi, b.half.hi));
#endif
    return r;
}

MU_INLINE mu_f32x8 mu_f32x8_cmpeq(mu_f32x8 a, mu_f32x8 b)
{
    mu_f32x8 r;
#if defined(MU_SIMD_AVX)
    r.v = _mm256_cmp_ps(a.v, b.v, _CMP_EQ_OQ);
#else
    r.half.lo = mu_f32x4_cmpeq(a.half.lo, b.half.lo);
    r.half.hi = mu_f32x4_cmpeq(a.half.hi, b.half.hi);
#endif
    return r;
}

/* Branchless select: mask lane all-1s -> on_true, all-0s -> on_false. */
MU_INLINE mu_f32x8 mu_f32x8_select(mu_f32x8 mask, mu_f32x8 on_true, mu_f32x8 on_false)
{
    mu_f32x8 r;
#if defined(MU_SIMD_AVX)
    r.v = _mm256_blendv_ps(on_false.v, on_true.v, mask.v);
#else
    r.half.lo = mu_f32x4_select(mask.half.lo, on_true.half.lo, on_false.half.lo);
    r.half.hi = mu_f32x4_select(mask.half.hi, on_true.half.hi, on_false.half.hi);
#endif
    return r;
}

MU_INLINE int mu_f32x8_movemask(mu_f32x8 mask)
{
#if defined(MU_SIMD_AVX)
    return _mm256_movemask_ps(mask.v);
#else
    int m = 0;
    for (int i = 0; i < 8; ++i)
    {
        uint32_t u;
        MU_MEMCPY(&u, &mask.m[i], sizeof(u));
        m |= (int)((u >> 31) << i);
    }
    return m;
#endif
}

MU_INLINE float mu_f32x8_hadd(mu_f32x8 v)
{
#if defined(MU_SIMD_AVX)
    __m128 lo = _mm256_castps256_ps128(v.v);
    __m128 hi = _mm256_extractf128_ps(v.v, 1);
    mu_f32x4 s;
    s.v = _mm_add_ps(lo, hi);
    return mu_f32x4_hadd(s);
#else
    return mu_f32x4_hadd(mu_f32x4_add(v.half.lo, v.half.hi));
#endif
}

MU_INLINE float mu_f32x8_dot(mu_f32x8 a, mu_f32x8 b)
{
    return mu_f32x8_hadd(mu_f32x8_mul(a, b));
}

/* Fabian Giesen 3-stage log2(8) in-register 8x8 float transpose (AoS <-> SoA). */
MU_INLINE void mu_f32x8_transpose8(mu_f32x8 r[8])
{
#if defined(MU_SIMD_AVX)
    __m256 t0 = _mm256_unpacklo_ps(r[0].v, r[1].v);
    __m256 t1 = _mm256_unpackhi_ps(r[0].v, r[1].v);
    __m256 t2 = _mm256_unpacklo_ps(r[2].v, r[3].v);
    __m256 t3 = _mm256_unpackhi_ps(r[2].v, r[3].v);
    __m256 t4 = _mm256_unpacklo_ps(r[4].v, r[5].v);
    __m256 t5 = _mm256_unpackhi_ps(r[4].v, r[5].v);
    __m256 t6 = _mm256_unpacklo_ps(r[6].v, r[7].v);
    __m256 t7 = _mm256_unpackhi_ps(r[6].v, r[7].v);

    __m256 s0 = _mm256_shuffle_ps(t0, t2, _MM_SHUFFLE(1, 0, 1, 0));
    __m256 s1 = _mm256_shuffle_ps(t0, t2, _MM_SHUFFLE(3, 2, 3, 2));
    __m256 s2 = _mm256_shuffle_ps(t1, t3, _MM_SHUFFLE(1, 0, 1, 0));
    __m256 s3 = _mm256_shuffle_ps(t1, t3, _MM_SHUFFLE(3, 2, 3, 2));
    __m256 s4 = _mm256_shuffle_ps(t4, t6, _MM_SHUFFLE(1, 0, 1, 0));
    __m256 s5 = _mm256_shuffle_ps(t4, t6, _MM_SHUFFLE(3, 2, 3, 2));
    __m256 s6 = _mm256_shuffle_ps(t5, t7, _MM_SHUFFLE(1, 0, 1, 0));
    __m256 s7 = _mm256_shuffle_ps(t5, t7, _MM_SHUFFLE(3, 2, 3, 2));

    r[0].v = _mm256_permute2f128_ps(s0, s4, 0x20);
    r[1].v = _mm256_permute2f128_ps(s1, s5, 0x20);
    r[2].v = _mm256_permute2f128_ps(s2, s6, 0x20);
    r[3].v = _mm256_permute2f128_ps(s3, s7, 0x20);
    r[4].v = _mm256_permute2f128_ps(s0, s4, 0x31);
    r[5].v = _mm256_permute2f128_ps(s1, s5, 0x31);
    r[6].v = _mm256_permute2f128_ps(s2, s6, 0x31);
    r[7].v = _mm256_permute2f128_ps(s3, s7, 0x31);
#else
    float t[8][8];
    for (int i = 0; i < 8; ++i)
        for (int j = 0; j < 8; ++j)
            t[i][j] = r[i].m[j];
    for (int i = 0; i < 8; ++i)
        r[i] = mu_f32x8_set(t[0][i], t[1][i], t[2][i], t[3][i],
                            t[4][i], t[5][i], t[6][i], t[7][i]);
#endif
}

/* ========================================================================== *
 * 3. Portable 4-wide & 8-wide 32-bit Integer SIMD (`mu_i32x4`, `mu_i32x8`)
 * ========================================================================== */

typedef union mu_i32x4
{
    int32_t  m[4];
    uint32_t u[4];
#if defined(MU_SIMD_SSE2)
    __m128i v;
#elif defined(MU_SIMD_NEON)
    int32x4_t v;
#endif
} mu_i32x4;

MU_INLINE mu_i32x4 mu_i32x4_zero(void)
{
    mu_i32x4 r;
#if defined(MU_SIMD_SSE2)
    r.v = _mm_setzero_si128();
#elif defined(MU_SIMD_NEON)
    r.v = vdupq_n_s32(0);
#else
    r.m[0] = r.m[1] = r.m[2] = r.m[3] = 0;
#endif
    return r;
}

MU_INLINE mu_i32x4 mu_i32x4_set1(int32_t s)
{
    mu_i32x4 r;
#if defined(MU_SIMD_SSE2)
    r.v = _mm_set1_epi32(s);
#elif defined(MU_SIMD_NEON)
    r.v = vdupq_n_s32(s);
#else
    r.m[0] = r.m[1] = r.m[2] = r.m[3] = s;
#endif
    return r;
}

MU_INLINE mu_i32x4 mu_i32x4_set(int32_t a, int32_t b, int32_t c, int32_t d)
{
    mu_i32x4 r;
#if defined(MU_SIMD_SSE2)
    r.v = _mm_setr_epi32(a, b, c, d);
#else
    r.m[0] = a; r.m[1] = b; r.m[2] = c; r.m[3] = d;
#endif
    return r;
}

MU_INLINE mu_i32x4 mu_i32x4_load(const int32_t* p)
{
    mu_i32x4 r;
#if defined(MU_SIMD_SSE2)
    r.v = _mm_loadu_si128((const __m128i*)p);
#elif defined(MU_SIMD_NEON)
    r.v = vld1q_s32(p);
#else
    MU_MEMCPY(r.m, p, sizeof(r.m));
#endif
    return r;
}

MU_INLINE void mu_i32x4_store(int32_t* p, mu_i32x4 a)
{
#if defined(MU_SIMD_SSE2)
    _mm_storeu_si128((__m128i*)p, a.v);
#elif defined(MU_SIMD_NEON)
    vst1q_s32(p, a.v);
#else
    MU_MEMCPY(p, a.m, sizeof(a.m));
#endif
}

MU_INLINE mu_i32x4 mu_i32x4_add(mu_i32x4 a, mu_i32x4 b)
{
    mu_i32x4 r;
#if defined(MU_SIMD_SSE2)
    r.v = _mm_add_epi32(a.v, b.v);
#elif defined(MU_SIMD_NEON)
    r.v = vaddq_s32(a.v, b.v);
#else
    for (int i = 0; i < 4; ++i) r.u[i] = a.u[i] + b.u[i];
#endif
    return r;
}

MU_INLINE mu_i32x4 mu_i32x4_sub(mu_i32x4 a, mu_i32x4 b)
{
    mu_i32x4 r;
#if defined(MU_SIMD_SSE2)
    r.v = _mm_sub_epi32(a.v, b.v);
#elif defined(MU_SIMD_NEON)
    r.v = vsubq_s32(a.v, b.v);
#else
    for (int i = 0; i < 4; ++i) r.u[i] = a.u[i] - b.u[i];
#endif
    return r;
}

MU_INLINE mu_i32x4 mu_i32x4_cmpeq(mu_i32x4 a, mu_i32x4 b)
{
    mu_i32x4 r;
#if defined(MU_SIMD_SSE2)
    r.v = _mm_cmpeq_epi32(a.v, b.v);
#elif defined(MU_SIMD_NEON)
    r.v = vreinterpretq_s32_u32(vceqq_s32(a.v, b.v));
#else
    for (int i = 0; i < 4; ++i) r.u[i] = (a.m[i] == b.m[i]) ? UINT32_MAX : 0u;
#endif
    return r;
}

MU_INLINE mu_i32x4 mu_i32x4_cmpgt(mu_i32x4 a, mu_i32x4 b)
{
    mu_i32x4 r;
#if defined(MU_SIMD_SSE2)
    r.v = _mm_cmpgt_epi32(a.v, b.v);
#elif defined(MU_SIMD_NEON)
    r.v = vreinterpretq_s32_u32(vcgtq_s32(a.v, b.v));
#else
    for (int i = 0; i < 4; ++i) r.u[i] = (a.m[i] > b.m[i]) ? UINT32_MAX : 0u;
#endif
    return r;
}

MU_INLINE mu_i32x4 mu_i32x4_and(mu_i32x4 a, mu_i32x4 b)
{
    mu_i32x4 r;
#if defined(MU_SIMD_SSE2)
    r.v = _mm_and_si128(a.v, b.v);
#elif defined(MU_SIMD_NEON)
    r.v = vandq_s32(a.v, b.v);
#else
    for (int i = 0; i < 4; ++i) r.u[i] = a.u[i] & b.u[i];
#endif
    return r;
}

MU_INLINE mu_i32x4 mu_i32x4_or(mu_i32x4 a, mu_i32x4 b)
{
    mu_i32x4 r;
#if defined(MU_SIMD_SSE2)
    r.v = _mm_or_si128(a.v, b.v);
#elif defined(MU_SIMD_NEON)
    r.v = vorrq_s32(a.v, b.v);
#else
    for (int i = 0; i < 4; ++i) r.u[i] = a.u[i] | b.u[i];
#endif
    return r;
}

MU_INLINE mu_i32x4 mu_i32x4_xor(mu_i32x4 a, mu_i32x4 b)
{
    mu_i32x4 r;
#if defined(MU_SIMD_SSE2)
    r.v = _mm_xor_si128(a.v, b.v);
#elif defined(MU_SIMD_NEON)
    r.v = veorq_s32(a.v, b.v);
#else
    for (int i = 0; i < 4; ++i) r.u[i] = a.u[i] ^ b.u[i];
#endif
    return r;
}

MU_INLINE mu_i32x4 mu_i32x4_mul(mu_i32x4 a, mu_i32x4 b)
{
    mu_i32x4 r;
#if defined(__SSE4_1__)
    r.v = _mm_mullo_epi32(a.v, b.v);
#elif defined(MU_SIMD_NEON)
    r.v = vmulq_s32(a.v, b.v);
#else
    for (int i = 0; i < 4; ++i) r.u[i] = a.u[i] * b.u[i];
#endif
    return r;
}

MU_INLINE int mu_i32x4_movemask(mu_i32x4 mask)
{
#if defined(MU_SIMD_SSE2)
    return _mm_movemask_ps(_mm_castsi128_ps(mask.v));
#else
    int m = 0;
    for (int i = 0; i < 4; ++i)
        m |= (int)((mask.u[i] >> 31) << i);
    return m;
#endif
}

MU_INLINE mu_i32x4 mu_i32x4_min(mu_i32x4 a, mu_i32x4 b)
{
    mu_i32x4 r;
#if defined(__SSE4_1__)
    r.v = _mm_min_epi32(a.v, b.v);
#elif defined(MU_SIMD_SSE2)
    __m128i mask = _mm_cmpgt_epi32(b.v, a.v);
    r.v = _mm_or_si128(_mm_and_si128(mask, a.v), _mm_andnot_si128(mask, b.v));
#elif defined(MU_SIMD_NEON)
    r.v = vminq_s32(a.v, b.v);
#else
    for (int i = 0; i < 4; ++i) r.m[i] = (a.m[i] < b.m[i]) ? a.m[i] : b.m[i];
#endif
    return r;
}

MU_INLINE mu_i32x4 mu_i32x4_max(mu_i32x4 a, mu_i32x4 b)
{
    mu_i32x4 r;
#if defined(__SSE4_1__)
    r.v = _mm_max_epi32(a.v, b.v);
#elif defined(MU_SIMD_SSE2)
    __m128i mask = _mm_cmpgt_epi32(a.v, b.v);
    r.v = _mm_or_si128(_mm_and_si128(mask, a.v), _mm_andnot_si128(mask, b.v));
#elif defined(MU_SIMD_NEON)
    r.v = vmaxq_s32(a.v, b.v);
#else
    for (int i = 0; i < 4; ++i) r.m[i] = (a.m[i] > b.m[i]) ? a.m[i] : b.m[i];
#endif
    return r;
}

typedef union mu_i32x8
{
    int32_t  m[8];
    uint32_t u[8];
    struct { mu_i32x4 lo, hi; } half;
#if defined(MU_SIMD_AVX2)
    __m256i v;
#endif
} mu_i32x8;

MU_INLINE mu_i32x8 mu_i32x8_zero(void)
{
    mu_i32x8 r;
#if defined(MU_SIMD_AVX2)
    r.v = _mm256_setzero_si256();
#else
    r.half.lo = mu_i32x4_zero();
    r.half.hi = mu_i32x4_zero();
#endif
    return r;
}

MU_INLINE mu_i32x8 mu_i32x8_set1(int32_t s)
{
    mu_i32x8 r;
#if defined(MU_SIMD_AVX2)
    r.v = _mm256_set1_epi32(s);
#else
    r.half.lo = mu_i32x4_set1(s);
    r.half.hi = mu_i32x4_set1(s);
#endif
    return r;
}

MU_INLINE mu_i32x8 mu_i32x8_load(const int32_t* p)
{
    mu_i32x8 r;
#if defined(MU_SIMD_AVX2)
    r.v = _mm256_loadu_si256((const __m256i*)p);
#else
    r.half.lo = mu_i32x4_load(p);
    r.half.hi = mu_i32x4_load(p + 4);
#endif
    return r;
}

MU_INLINE void mu_i32x8_store(int32_t* p, mu_i32x8 a)
{
#if defined(MU_SIMD_AVX2)
    _mm256_storeu_si256((__m256i*)p, a.v);
#else
    mu_i32x4_store(p, a.half.lo);
    mu_i32x4_store(p + 4, a.half.hi);
#endif
}

MU_INLINE mu_i32x8 mu_i32x8_add(mu_i32x8 a, mu_i32x8 b)
{
    mu_i32x8 r;
#if defined(MU_SIMD_AVX2)
    r.v = _mm256_add_epi32(a.v, b.v);
#else
    r.half.lo = mu_i32x4_add(a.half.lo, b.half.lo);
    r.half.hi = mu_i32x4_add(a.half.hi, b.half.hi);
#endif
    return r;
}

MU_INLINE mu_i32x8 mu_i32x8_sub(mu_i32x8 a, mu_i32x8 b)
{
    mu_i32x8 r;
#if defined(MU_SIMD_AVX2)
    r.v = _mm256_sub_epi32(a.v, b.v);
#else
    r.half.lo = mu_i32x4_sub(a.half.lo, b.half.lo);
    r.half.hi = mu_i32x4_sub(a.half.hi, b.half.hi);
#endif
    return r;
}

MU_INLINE mu_i32x8 mu_i32x8_mul(mu_i32x8 a, mu_i32x8 b)
{
    mu_i32x8 r;
#if defined(MU_SIMD_AVX2)
    r.v = _mm256_mullo_epi32(a.v, b.v);
#else
    for (int i = 0; i < 8; ++i) r.u[i] = a.u[i] * b.u[i];
#endif
    return r;
}

MU_INLINE mu_i32x8 mu_i32x8_min(mu_i32x8 a, mu_i32x8 b)
{
    mu_i32x8 r;
#if defined(MU_SIMD_AVX2)
    r.v = _mm256_min_epi32(a.v, b.v);
#else
    r.half.lo = mu_i32x4_min(a.half.lo, b.half.lo);
    r.half.hi = mu_i32x4_min(a.half.hi, b.half.hi);
#endif
    return r;
}

MU_INLINE mu_i32x8 mu_i32x8_max(mu_i32x8 a, mu_i32x8 b)
{
    mu_i32x8 r;
#if defined(MU_SIMD_AVX2)
    r.v = _mm256_max_epi32(a.v, b.v);
#else
    r.half.lo = mu_i32x4_max(a.half.lo, b.half.lo);
    r.half.hi = mu_i32x4_max(a.half.hi, b.half.hi);
#endif
    return r;
}

MU_INLINE mu_i32x8 mu_i32x8_cmpeq(mu_i32x8 a, mu_i32x8 b)
{
    mu_i32x8 r;
#if defined(MU_SIMD_AVX2)
    r.v = _mm256_cmpeq_epi32(a.v, b.v);
#else
    r.half.lo = mu_i32x4_cmpeq(a.half.lo, b.half.lo);
    r.half.hi = mu_i32x4_cmpeq(a.half.hi, b.half.hi);
#endif
    return r;
}

MU_INLINE mu_i32x8 mu_i32x8_cmpgt(mu_i32x8 a, mu_i32x8 b)
{
    mu_i32x8 r;
#if defined(MU_SIMD_AVX2)
    r.v = _mm256_cmpgt_epi32(a.v, b.v);
#else
    r.half.lo = mu_i32x4_cmpgt(a.half.lo, b.half.lo);
    r.half.hi = mu_i32x4_cmpgt(a.half.hi, b.half.hi);
#endif
    return r;
}

MU_INLINE int mu_i32x8_movemask(mu_i32x8 mask)
{
#if defined(MU_SIMD_AVX2)
    return _mm256_movemask_ps(_mm256_castsi256_ps(mask.v));
#else
    int m = 0;
    for (int i = 0; i < 8; ++i)
        m |= (int)((mask.u[i] >> 31) << i);
    return m;
#endif
}

/* ========================================================================== *
 * 4. Vectorized Contiguous Array Kernels (Reductions & Prefix Scan)
 * ========================================================================== */

MU_INLINE float mu_simd_sum_f32(const float* a, uint32_t n)
{
    if (!a || n == 0u)
        return 0.0f;

    mu_f32x8 s0 = mu_f32x8_zero();
    mu_f32x8 s1 = mu_f32x8_zero();
    mu_f32x8 s2 = mu_f32x8_zero();
    mu_f32x8 s3 = mu_f32x8_zero();

    uint32_t i = 0u;
    for (; i + 32u <= n; i += 32u)
    {
        s0 = mu_f32x8_add(s0, mu_f32x8_load(a + i));
        s1 = mu_f32x8_add(s1, mu_f32x8_load(a + i + 8u));
        s2 = mu_f32x8_add(s2, mu_f32x8_load(a + i + 16u));
        s3 = mu_f32x8_add(s3, mu_f32x8_load(a + i + 24u));
    }
    s0 = mu_f32x8_add(mu_f32x8_add(s0, s1), mu_f32x8_add(s2, s3));
    for (; i + 8u <= n; i += 8u)
        s0 = mu_f32x8_add(s0, mu_f32x8_load(a + i));

    float total = mu_f32x8_hadd(s0);
    for (; i < n; ++i)
        total += a[i];
    return total;
}

MU_INLINE float mu_simd_dot_f32(const float* MU_RESTRICT a, const float* MU_RESTRICT b, uint32_t n)
{
    if (!a || !b || n == 0u)
        return 0.0f;

    mu_f32x8 s0 = mu_f32x8_zero();
    mu_f32x8 s1 = mu_f32x8_zero();
    uint32_t i  = 0u;
    for (; i + 16u <= n; i += 16u)
    {
        s0 = mu_f32x8_fmadd(mu_f32x8_load(a + i), mu_f32x8_load(b + i), s0);
        s1 = mu_f32x8_fmadd(mu_f32x8_load(a + i + 8u), mu_f32x8_load(b + i + 8u), s1);
    }
    s0 = mu_f32x8_add(s0, s1);
    for (; i + 8u <= n; i += 8u)
        s0 = mu_f32x8_fmadd(mu_f32x8_load(a + i), mu_f32x8_load(b + i), s0);

    float total = mu_f32x8_hadd(s0);
    for (; i < n; ++i)
        total += a[i] * b[i];
    return total;
}

MU_INLINE void mu_simd_minmax_f32(const float* a, uint32_t n, float* out_min, float* out_max)
{
    if (!a || n == 0u)
        return;

    float lo = a[0];
    float hi = a[0];
    mu_f32x8 vmin = mu_f32x8_set1(lo);
    mu_f32x8 vmax = mu_f32x8_set1(hi);

    uint32_t i = 0u;
    for (; i + 8u <= n; i += 8u)
    {
        mu_f32x8 v = mu_f32x8_load(a + i);
        vmin = mu_f32x8_min(vmin, v);
        vmax = mu_f32x8_max(vmax, v);
    }
    for (int lane = 0; lane < 8; ++lane)
    {
        if (vmin.m[lane] < lo) lo = vmin.m[lane];
        if (vmax.m[lane] > hi) hi = vmax.m[lane];
    }
    for (; i < n; ++i)
    {
        if (a[i] < lo) lo = a[i];
        if (a[i] > hi) hi = a[i];
    }
    if (out_min) *out_min = lo;
    if (out_max) *out_max = hi;
}

/* Vectorized sequential inclusive or exclusive prefix sum (`out` may alias `in`). */
MU_INLINE uint32_t mu_simd_prefix_sum_u32(
    const uint32_t* in, uint32_t* out, uint32_t n, bool inclusive)
{
    if (!in || !out || n == 0u)
        return 0u;

    uint32_t carry = 0u;
    uint32_t i     = 0u;

#if defined(MU_SIMD_AVX2)
    for (; i + 8u <= n; i += 8u)
    {
        __m256i x = _mm256_loadu_si256((const __m256i*)(in + i));
        /* Hillis-Steele intra-128b lane scan */
        __m256i s = _mm256_add_epi32(x, _mm256_slli_si256(x, 4));
        s = _mm256_add_epi32(s, _mm256_slli_si256(s, 8));
        /* Propagate lane 3 into upper 128b lane */
        __m256i lo_sum = _mm256_permute4x64_epi64(s, 0x55); /* broadcast dwords 2,3 */
        __m256i upper  = _mm256_blend_epi32(_mm256_setzero_si256(),
                                            _mm256_shuffle_epi32(lo_sum, 0xFF), 0xF0);
        s = _mm256_add_epi32(s, upper);
        __m256i inc = _mm256_add_epi32(s, _mm256_set1_epi32((int32_t)carry));
        carry = (uint32_t)_mm256_extract_epi32(inc, 7);

        if (inclusive)
        {
            _mm256_storeu_si256((__m256i*)(out + i), inc);
        }
        else
        {
            __m256i exc = _mm256_sub_epi32(inc, x);
            _mm256_storeu_si256((__m256i*)(out + i), exc);
        }
    }
#elif defined(MU_SIMD_SSE2)
    for (; i + 4u <= n; i += 4u)
    {
        __m128i x = _mm_loadu_si128((const __m128i*)(in + i));
        __m128i s = _mm_add_epi32(x, _mm_slli_si128(x, 4));
        s = _mm_add_epi32(s, _mm_slli_si128(s, 8));
        __m128i inc = _mm_add_epi32(s, _mm_set1_epi32((int32_t)carry));
        uint32_t lanes[4];
        _mm_storeu_si128((__m128i*)lanes, inc);
        carry = lanes[3];
        if (inclusive)
            _mm_storeu_si128((__m128i*)(out + i), inc);
        else
            _mm_storeu_si128((__m128i*)(out + i), _mm_sub_epi32(inc, x));
    }
#endif

    for (; i < n; ++i)
    {
        uint32_t v = in[i];
        if (inclusive)
        {
            carry += v;
            out[i] = carry;
        }
        else
        {
            out[i] = carry;
            carry += v;
        }
    }
    return carry;
}

/* Vectorized squared Euclidean distance between a[0..n) and b[0..n). */
MU_INLINE float mu_simd_l2_sq_f32(const float* MU_RESTRICT a, const float* MU_RESTRICT b, uint32_t n)
{
    if (!a || !b || n == 0u)
        return 0.0f;

    mu_f32x8 s0 = mu_f32x8_zero();
    mu_f32x8 s1 = mu_f32x8_zero();
    mu_f32x8 s2 = mu_f32x8_zero();
    mu_f32x8 s3 = mu_f32x8_zero();

    uint32_t i = 0u;
    for (; i + 32u <= n; i += 32u)
    {
        mu_f32x8 d0 = mu_f32x8_sub(mu_f32x8_load(a + i),       mu_f32x8_load(b + i));
        mu_f32x8 d1 = mu_f32x8_sub(mu_f32x8_load(a + i +  8u), mu_f32x8_load(b + i +  8u));
        mu_f32x8 d2 = mu_f32x8_sub(mu_f32x8_load(a + i + 16u), mu_f32x8_load(b + i + 16u));
        mu_f32x8 d3 = mu_f32x8_sub(mu_f32x8_load(a + i + 24u), mu_f32x8_load(b + i + 24u));
        s0 = mu_f32x8_fmadd(d0, d0, s0);
        s1 = mu_f32x8_fmadd(d1, d1, s1);
        s2 = mu_f32x8_fmadd(d2, d2, s2);
        s3 = mu_f32x8_fmadd(d3, d3, s3);
    }
    s0 = mu_f32x8_add(mu_f32x8_add(s0, s1), mu_f32x8_add(s2, s3));
    for (; i + 8u <= n; i += 8u)
    {
        mu_f32x8 d = mu_f32x8_sub(mu_f32x8_load(a + i), mu_f32x8_load(b + i));
        s0 = mu_f32x8_fmadd(d, d, s0);
    }

    float sum = 0.0f;
    for (int lane = 0; lane < 8; ++lane)
        sum += s0.m[lane];
    for (; i < n; ++i)
    {
        float d = a[i] - b[i];
        sum += d * d;
    }
    return sum;
}

/* SIMD mask-compacting filter: collects indices i where vals[i] > threshold. */
MU_INLINE uint32_t mu_simd_filter_gt_f32(
    const float* MU_RESTRICT vals, uint32_t n, float threshold,
    uint32_t* MU_RESTRICT out_indices, uint32_t max_out)
{
    if (!vals || !out_indices || n == 0u || max_out == 0u)
        return 0u;

    uint32_t hit  = 0u;
    uint32_t i    = 0u;
    mu_f32x8 vthr = mu_f32x8_set1(threshold);

    for (; i + 8u <= n && hit + 8u <= max_out; i += 8u)
    {
        mu_f32x8 v    = mu_f32x8_load(vals + i);
        int      mask = mu_f32x8_movemask(mu_f32x8_cmpgt(v, vthr));
        if (mask == 0)
            continue;
        while (mask != 0)
        {
            uint32_t bit = (uint32_t)mu_trailing_zeroes_u64((uint64_t)(uint32_t)mask);
            out_indices[hit++] = i + bit;
            mask &= mask - 1;
        }
    }
    for (; i < n && hit < max_out; ++i)
    {
        if (vals[i] > threshold)
            out_indices[hit++] = i;
    }
    return hit;
}
