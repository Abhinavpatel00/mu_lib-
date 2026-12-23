#pragma once

/* POSIX feature test: clock_gettime / mkstemp / mmap are hidden behind
 * -std=c99 unless asked for, and the define has to come before any system
 * header. Ask only if the user has not chosen already. */
#if !defined(_POSIX_C_SOURCE) && !defined(_DEFAULT_SOURCE) && !defined(__cplusplus) && !defined(_WIN32)
#  define _POSIX_C_SOURCE 200809L
#endif

#include "mu_common.h"
#if defined(_WIN32)
#include <windows.h>

MU_INLINE uint64_t mu_time_now()
{
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return (uint64_t)t.QuadPart;
}

MU_INLINE double mu_time_freq()
{
    static double freq = 0;
    if(!freq)
    {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        freq = (double)f.QuadPart;
    }
    return freq;
}

#else
#include <time.h>

MU_INLINE uint64_t mu_time_now(void)
{
#if defined(CLOCK_MONOTONIC)
    struct timespec t;
    if (clock_gettime(CLOCK_MONOTONIC, &t) != 0)
        return 0u;
    return (uint64_t)t.tv_sec * 1000000000ull + (uint64_t)t.tv_nsec;
#else
    clock_t c = clock();
    if (c == (clock_t)-1)
        return 0u;
    return (uint64_t)(((double)c * 1000000000.0) / (double)CLOCKS_PER_SEC);
#endif
}

MU_INLINE double mu_time_freq(void)
{
    return 1e9;  // nanoseconds
}
#endif

MU_INLINE uint64_t mu_perf_rdtsc(void)
{
#if defined(_MSC_VER) && (defined(_M_X64) || defined(_M_IX86))
    return __rdtsc();
#elif defined(__GNUC__) || defined(__clang__)
#  if defined(__x86_64__) || defined(__i386__)
    uint32_t lo, hi;
    __asm__ __volatile__("rdtsc" : "=a"(lo), "=d"(hi));
    return ((uint64_t)hi << 32) | (uint64_t)lo;
#  elif defined(__aarch64__)
    uint64_t cnt = 0;
    __asm__ __volatile__("mrs %0, cntvct_el0" : "=r"(cnt));
    return cnt;
#  else
    return mu_time_now();
#  endif
#else
    return mu_time_now();
#endif
}

MU_INLINE uint64_t mu_perf_rdtsc_fenced(void)
{
#if defined(_MSC_VER) && (defined(_M_X64) || defined(_M_IX86))
    _mm_lfence();
    return __rdtsc();
#elif (defined(__GNUC__) || defined(__clang__)) && (defined(__x86_64__) || defined(__SSE2__))
    uint32_t lo, hi;
    __asm__ __volatile__("lfence\n\trdtsc" : "=a"(lo), "=d"(hi) : : "memory");
    return ((uint64_t)hi << 32) | (uint64_t)lo;
#elif (defined(__GNUC__) || defined(__clang__)) && defined(__aarch64__)
    uint64_t cnt = 0;
    __asm__ __volatile__("isb\n\tmrs %0, cntvct_el0" : "=r"(cnt) : : "memory");
    return cnt;
#else
    return mu_perf_rdtsc();
#endif
}

#define MU_SCOPE_TIMER(name)                                                                                           \
    for(uint64_t __start = mu_time_now(), __once                                                   = 1; __once;        \
        printf("%s: %.3f ms\n", name, (mu_time_now() - __start) * 1000.0 / mu_time_freq()), __once = 0)


