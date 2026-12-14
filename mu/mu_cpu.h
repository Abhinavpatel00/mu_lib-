#pragma once
#ifndef MU_CPU_H
#define MU_CPU_H

/*
 * mu_cpu.h — startup CPU capability probe for coarse batch runtime dispatch.
 *
 * Usage:
 *   uint64_t caps = mu_cpu_caps(); // call once at startup, never per-element
 *   my_dot_fn = (caps & MU_CPU_AVX2) && (caps & MU_CPU_FMA) ? dot_avx2 : dot_scalar;
 *   // tag variants with: MU_CPU_TARGET("avx2,fma") static float dot_avx2(...)
 */

#include "mu_macros.h"

MU_BEGIN_EXTERN_C

enum {
    MU_CPU_SSE2            = 1ULL << 0,
    MU_CPU_SSE42           = 1ULL << 1,
    MU_CPU_POPCNT          = 1ULL << 2,
    MU_CPU_AES             = 1ULL << 3,
    MU_CPU_PCLMUL          = 1ULL << 4,
    MU_CPU_FMA             = 1ULL << 5,
    MU_CPU_AVX2            = 1ULL << 6,
    MU_CPU_BMI1            = 1ULL << 7,
    MU_CPU_BMI2            = 1ULL << 8,
    MU_CPU_LZCNT           = 1ULL << 9,
    MU_CPU_AVX512F         = 1ULL << 10,
    MU_CPU_AVX512BW        = 1ULL << 11,
    MU_CPU_AVX512VL        = 1ULL << 12,
    MU_CPU_AVX512_VNNI     = 1ULL << 13,
    MU_CPU_AVX512_BITALG   = 1ULL << 14,
    MU_CPU_AVX512_VPOPCNTDQ= 1ULL << 15,
    MU_CPU_VPCLMUL         = 1ULL << 16,
    MU_CPU_GFNI            = 1ULL << 17,
    MU_CPU_NEON            = 1ULL << 24,
    MU_CPU_ARM_FP16        = 1ULL << 25,
    MU_CPU_ARM_DOTPROD     = 1ULL << 26,
    MU_CPU_ARM_SVE         = 1ULL << 27
};

#if defined(__GNUC__) || defined(__clang__)
#  define MU_CPU_TARGET(spec) __attribute__((target(spec)))
#else
#  define MU_CPU_TARGET(spec)
#endif

typedef struct mu_cpu_info {
    uint64_t caps;
    uint32_t l1d_bytes;
    uint32_t l2_bytes;
} mu_cpu_info;

#if defined(__x86_64__) || defined(_M_X64) || defined(__i386__) || defined(_M_IX86)

#  if defined(_MSC_VER) && !defined(__clang__)
#    include <intrin.h>
MU_INLINE void mu_cpu__cpuidex(uint32_t leaf, uint32_t sub, uint32_t out[4])
{
    int r[4];
    __cpuidex(r, (int)leaf, (int)sub);
    out[0] = (uint32_t)r[0]; out[1] = (uint32_t)r[1];
    out[2] = (uint32_t)r[2]; out[3] = (uint32_t)r[3];
}
MU_INLINE uint64_t mu_cpu__xgetbv0(void) { return _xgetbv(0); }
#  else
#    include <cpuid.h>
MU_INLINE void mu_cpu__cpuidex(uint32_t leaf, uint32_t sub, uint32_t out[4])
{
    __cpuid_count(leaf, sub, out[0], out[1], out[2], out[3]);
}
MU_INLINE uint64_t mu_cpu__xgetbv0(void)
{
    uint32_t lo = 0u, hi = 0u;
    __asm__ __volatile__("xgetbv" : "=a"(lo), "=d"(hi) : "c"(0u));
    return ((uint64_t)hi << 32) | lo;
}
#  endif

MU_INLINE mu_cpu_info mu_cpu_probe(void)
{
    mu_cpu_info info = { 0u, 32768u, 262144u };
    uint32_t r[4] = { 0u, 0u, 0u, 0u };
    mu_cpu__cpuidex(0u, 0u, r);
    uint32_t max_leaf = r[0];
    if (max_leaf < 1u) return info;

    mu_cpu__cpuidex(1u, 0u, r);
    if (r[3] & (1u << 26)) info.caps |= MU_CPU_SSE2;
    if (r[2] & (1u << 1))  info.caps |= MU_CPU_PCLMUL;
    if (r[2] & (1u << 20)) info.caps |= MU_CPU_SSE42;
    if (r[2] & (1u << 23)) info.caps |= MU_CPU_POPCNT;
    if (r[2] & (1u << 25)) info.caps |= MU_CPU_AES;

    int osxsave = (r[2] & (1u << 27)) != 0u;
    int cpu_avx = (r[2] & (1u << 28)) != 0u;
    int cpu_fma = (r[2] & (1u << 12)) != 0u;
    uint64_t xcr0 = (osxsave && cpu_avx) ? mu_cpu__xgetbv0() : 0u;
    int os_avx    = (xcr0 & 0x6u) == 0x6u;
    int os_avx512 = (xcr0 & 0xE6u) == 0xE6u;

    if (os_avx && cpu_fma) info.caps |= MU_CPU_FMA;

    if (max_leaf >= 7u) {
        mu_cpu__cpuidex(7u, 0u, r);
        if (r[1] & (1u << 3)) info.caps |= MU_CPU_BMI1;
        if (r[1] & (1u << 8)) info.caps |= MU_CPU_BMI2;
        if (os_avx) {
            if (r[1] & (1u << 5))  info.caps |= MU_CPU_AVX2;
            if (r[2] & (1u << 8))  info.caps |= MU_CPU_GFNI;
            if (r[2] & (1u << 10)) info.caps |= MU_CPU_VPCLMUL;
        }
        if (os_avx512) {
            if (r[1] & (1u << 16)) info.caps |= MU_CPU_AVX512F;
            if (r[1] & (1u << 30)) info.caps |= MU_CPU_AVX512BW;
            if (r[1] & (1u << 31)) info.caps |= MU_CPU_AVX512VL;
            if (r[2] & (1u << 11)) info.caps |= MU_CPU_AVX512_VNNI;
            if (r[2] & (1u << 12)) info.caps |= MU_CPU_AVX512_BITALG;
            if (r[2] & (1u << 14)) info.caps |= MU_CPU_AVX512_VPOPCNTDQ;
        }
    }

    mu_cpu__cpuidex(0x80000000u, 0u, r);
    if (r[0] >= 0x80000001u) {
        mu_cpu__cpuidex(0x80000001u, 0u, r);
        if (r[2] & (1u << 5)) info.caps |= MU_CPU_LZCNT;
    }

    /* Probe L1d / L2 deterministic cache sizes (leaf 4; AMD falls back to defaults). */
    if (max_leaf >= 4u) {
        for (uint32_t sub = 0u; sub < 8u; ++sub) {
            mu_cpu__cpuidex(4u, sub, r);
            uint32_t ctype = r[0] & 0x1Fu;
            if (ctype == 0u) break;
            uint32_t level = (r[0] >> 5) & 0x7u;
            uint32_t line  = (r[1] & 0xFFFu) + 1u;
            uint32_t parts = ((r[1] >> 12) & 0x3FFu) + 1u;
            uint32_t ways  = ((r[1] >> 22) & 0x3FFu) + 1u;
            uint32_t sets  = r[2] + 1u;
            uint32_t bytes = line * parts * ways * sets;
            if (level == 1u && ctype == 1u) info.l1d_bytes = bytes;
            if (level == 2u && ctype == 3u) info.l2_bytes  = bytes;
        }
    }
    return info;
}

#elif defined(__aarch64__) || defined(_M_ARM64)

#  if defined(__linux__) || defined(__ANDROID__)
#    include <sys/auxv.h>
#  endif

MU_INLINE mu_cpu_info mu_cpu_probe(void)
{
    mu_cpu_info info = { MU_CPU_NEON, 32768u, 262144u };
#  if defined(__linux__) || defined(__ANDROID__)
    unsigned long hw = getauxval(AT_HWCAP);
    if (hw & (1UL << 10)) info.caps |= MU_CPU_ARM_FP16;
    if (hw & (1UL << 20)) info.caps |= MU_CPU_ARM_DOTPROD;
    if (hw & (1UL << 22)) info.caps |= MU_CPU_ARM_SVE;
#  endif
    return info;
}

#else

MU_INLINE mu_cpu_info mu_cpu_probe(void)
{
    mu_cpu_info info = { 0u, 32768u, 262144u };
    return info;
}

#endif

MU_INLINE uint64_t mu_cpu_caps(void)
{
    return mu_cpu_probe().caps;
}

MU_END_EXTERN_C

#endif /* MU_CPU_H */
