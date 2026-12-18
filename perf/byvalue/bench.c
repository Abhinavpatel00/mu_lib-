/* bench.c — hot structs passed by value vs by const pointer.
 *
 * Rule under test (AGENTS.md): "Hot structs <= 16 B by value; larger by const T*."
 * On x86-64 System V, structs <= 16 bytes are passed in registers and larger
 * ones on the stack. The benchmark calls non-inlined callees (separate TU) so
 * the ABI boundary is real. Caller loops are interleaved per repetition so
 * frequency drift affects all sizes similarly.
 *
 * Build:
 *   cc -std=c11 -O2 -march=native -Wall -Wextra -Werror -c kernels.c
 *   cc -std=c11 -O2 -march=native -Wall -Wextra -Werror -c bench.c
 *   cc -o bench bench.o kernels.o
 * Run:
 *   taskset -c 0 ./bench
 */
#define _GNU_SOURCE
#include <sched.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include "kernels.h"

#define N 65536u
#define REPS 101
#define NV 10
#define NOINLINE __attribute__((noinline))

static uint8_t g_buf[N * 64u] __attribute__((aligned(64)));
static double g_times[NV][REPS];
static uint64_t g_checks[NV];
static volatile uint64_t g_sink;

static double now_s(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC_RAW, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

#define DEF_CALL(SZ)                                                       \
    NOINLINE static uint64_t call_##SZ##_val(void) {                       \
        const S##SZ *a = (const S##SZ *)(const void *)g_buf;               \
        uint64_t acc = 0;                                                  \
        for (size_t i = 0; i < N; i++) acc += use##SZ##_val(a[i]);         \
        return acc;                                                        \
    }                                                                      \
    NOINLINE static uint64_t call_##SZ##_ptr(void) {                       \
        const S##SZ *a = (const S##SZ *)(const void *)g_buf;               \
        uint64_t acc = 0;                                                  \
        for (size_t i = 0; i < N; i++) acc += use##SZ##_ptr(&a[i]);        \
        return acc;                                                        \
    }

DEF_CALL(8)
DEF_CALL(16)
DEF_CALL(24)
DEF_CALL(32)
DEF_CALL(64)

static uint64_t (*const g_fns[NV])(void) = {
    call_8_val, call_8_ptr,
    call_16_val, call_16_ptr,
    call_24_val, call_24_ptr,
    call_32_val, call_32_ptr,
    call_64_val, call_64_ptr,
};

static const char *const g_names[NV] = {
    "S8 val", "S8 ptr",
    "S16 val", "S16 ptr",
    "S24 val", "S24 ptr",
    "S32 val", "S32 ptr",
    "S64 val", "S64 ptr",
};

static int cmp_double(const void *a, const void *b) {
    double x = *(const double *)a, y = *(const double *)b;
    return (x > y) - (x < y);
}

int main(void) {
    cpu_set_t set;
    CPU_ZERO(&set);
    CPU_SET(0, &set);
    sched_setaffinity(0, sizeof(set), &set);

    for (size_t i = 0; i < sizeof(g_buf); i++) g_buf[i] = (uint8_t)(i * 131u + 17u);

    for (int w = 0; w < 3; w++)
        for (int v = 0; v < NV; v++) g_sink ^= g_fns[v]();

    for (int r = 0; r < REPS; r++) {
        for (int v = 0; v < NV; v++) {
            double t0 = now_s();
            uint64_t c = g_fns[v]();
            double t1 = now_s();
            g_times[v][r] = (t1 - t0) * 1e9 / (double)N;
            g_checks[v] = c;
        }
    }

    printf("N=%u calls/rep  reps=%d  (median ns/call; values are 64-bit fields summed per call)\n",
           N, REPS);
    for (int v = 0; v < NV; v++) {
        qsort(g_times[v], REPS, sizeof(double), cmp_double);
        printf("  %-8s median %7.3f  p95 %7.3f  min %7.3f  check %llu\n",
               g_names[v], g_times[v][REPS / 2],
               g_times[v][(int)((double)(REPS - 1) * 0.95)], g_times[v][0],
               (unsigned long long)g_checks[v]);
    }

    for (int v = 0; v < NV; v += 2) {
        if (g_checks[v] != g_checks[v + 1]) {
            fprintf(stderr, "checksum mismatch for %s vs %s\n", g_names[v], g_names[v + 1]);
            return 1;
        }
    }
    (void)g_sink;
    return 0;
}
