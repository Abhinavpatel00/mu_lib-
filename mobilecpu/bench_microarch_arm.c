/*
 * bench_microarch_arm.c — AArch64 port of perf_test/bench_microarch.c
 * for on-device mobile measurements (Cortex-A75 / Cortex-A55).
 *
 * Build with NDK clang, e.g.:
 *   aarch64-linux-android30-clang -O3 -mcpu=cortex-a75 \
 *       -std=c11 -D_POSIX_C_SOURCE=200809L -Wall -Wextra -Werror \
 *       bench_microarch_arm.c -o bench_microarch_arm
 * Run pinned: taskset 40 ./bench_microarch_arm   (core 6, A75)
 *             taskset 1  ./bench_microarch_arm   (core 0, A55)
 */
#define _GNU_SOURCE
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/mman.h>
#include <unistd.h>
#include <arm_neon.h>

#define BENCH_NOINLINE __attribute__((noinline))
#define REPS 7

typedef struct {
    uint64_t ns;
    uint64_t tick;
    uint64_t chk;
} Result;

static inline uint64_t now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * UINT64_C(1000000000) + (uint64_t)ts.tv_nsec;
}

static inline uint64_t cnt_start(void)
{
    uint64_t t;
    __asm__ volatile("isb\n\tmrs %0, cntvct_el0" : "=r"(t));
    return t;
}

static inline uint64_t cnt_end(void)
{
    uint64_t t;
    __asm__ volatile("mrs %0, cntvct_el0\n\tisb" : "=r"(t));
    return t;
}

static inline void res_take(Result *r, uint64_t ns, uint64_t tick, uint64_t chk, bool first)
{
    if (first || ns < r->ns) r->ns = ns;
    if (first || tick < r->tick) r->tick = tick;
    if (first) r->chk = chk;
    else if (r->chk != chk) r->chk ^= chk;
}

static void print_result(const char *variant, Result r, size_t ops, double base_ns)
{
    double ns_op = (double)r.ns / (double)ops;
    double tick_op = (double)r.tick / (double)ops;
    double speedup = base_ns > 0.0 ? base_ns / (double)r.ns : 1.0;
    printf("  %-46s %10.4f %10.4f %8.2fx  0x%llx\n",
           variant, ns_op, tick_op, speedup, (unsigned long long)r.chk);
}

static inline void *bench_alloc_aligned(size_t alignment, size_t size)
{
    size_t padded = (size + alignment - 1u) & ~(alignment - 1u);
    void *p = aligned_alloc(alignment, padded);
    if (!p) { perror("aligned_alloc"); exit(1); }
    return p;
}

static inline uint64_t splitmix64(uint64_t *state)
{
    uint64_t z = (*state += UINT64_C(0x9e3779b97f4a7c15));
    z = (z ^ (z >> 30)) * UINT64_C(0xbf58476d1ce4e5b9);
    z = (z ^ (z >> 27)) * UINT64_C(0x94d049bb133111eb);
    return z ^ (z >> 31);
}

/* =========================================================================
 * 1. STLF: exact, offset, partial overlap, and narrow-store/wide-load
 * ========================================================================= */
BENCH_NOINLINE static uint64_t stlf_u64_u64(void *ps, void *pl, uint32_t n, uint64_t x)
{
    uint64_t k = n;
    __asm__ volatile(
        "1:\n\t"
        "str %[x], [%[ps]]\n\t"
        "ldr %[x], [%[pl]]\n\t"
        "add %[x], %[x], #1\n\t"
        "subs %[n], %[n], #1\n\t"
        "b.ne 1b\n\t"
        : [x] "+&r"(x), [n] "+&r"(k)
        : [ps] "r"(ps), [pl] "r"(pl)
        : "memory");
    return x;
}

BENCH_NOINLINE static uint64_t stlf_u32_u64(void *ps, void *pl, uint32_t n, uint64_t x)
{
    uint64_t k = n;
    __asm__ volatile(
        "1:\n\t"
        "str %w[x], [%[ps]]\n\t"
        "ldr %[x], [%[pl]]\n\t"
        "add %[x], %[x], #1\n\t"
        "subs %[n], %[n], #1\n\t"
        "b.ne 1b\n\t"
        : [x] "+&r"(x), [n] "+&r"(k)
        : [ps] "r"(ps), [pl] "r"(pl)
        : "memory");
    return x;
}

BENCH_NOINLINE static uint32_t stlf_u32_u32(void *ps, void *pl, uint32_t n, uint32_t x)
{
    uint64_t k = n;
    __asm__ volatile(
        "1:\n\t"
        "str %w[x], [%[ps]]\n\t"
        "ldr %w[x], [%[pl]]\n\t"
        "add %w[x], %w[x], #1\n\t"
        "subs %[n], %[n], #1\n\t"
        "b.ne 1b\n\t"
        : [x] "+&r"(x), [n] "+&r"(k)
        : [ps] "r"(ps), [pl] "r"(pl)
        : "memory");
    return x;
}

static void run_stlf(void)
{
    uint8_t *buf = (uint8_t *)bench_alloc_aligned(4096, 4096);
    memset(buf, 0, 4096);
    const uint32_t ITERS = 1000000u;
    printf("\nSTLF: u64 store -> u64 load at same address, cache-line offsets\n");
    printf("  %-46s %10s %10s\n", "variant", "ns/op", "cnt/op");
    double base = 0.0;
    for (uint32_t off = 0; off < 64; off += 8) {
        Result r = {0}; bool first = true;
        for (int rep = 0; rep < REPS; ++rep) {
            uint64_t t0 = now_ns(), c0 = cnt_start();
            uint64_t chk = stlf_u64_u64(buf + off, buf + off, ITERS, 1);
            uint64_t t1 = now_ns(), c1 = cnt_end();
            res_take(&r, t1 - t0, c1 - c0, chk, first); first = false;
        }
        if (off == 0) base = (double)r.ns;
        char name[64]; snprintf(name, sizeof(name), "u64/u64 same addr off +%u", off);
        print_result(name, r, ITERS, base);
    }
    printf("\nSTLF: u64 store @+0 -> u64 load @+d (partial overlap, bytes)\n");
    for (uint32_t d = 1; d <= 8; ++d) {
        Result r = {0}; bool first = true;
        for (int rep = 0; rep < REPS; ++rep) {
            uint64_t t0 = now_ns(), c0 = cnt_start();
            uint64_t chk = stlf_u64_u64(buf, buf + d, ITERS, 1);
            uint64_t t1 = now_ns(), c1 = cnt_end();
            res_take(&r, t1 - t0, c1 - c0, chk, first); first = false;
        }
        char name[64]; snprintf(name, sizeof(name), "u64 store +0 -> u64 load +%u", d);
        print_result(name, r, ITERS, base);
    }
    printf("\nSTLF: u32 store -> u32/u64 wide load (same address)\n");
    {
        Result r = {0}; bool first = true;
        for (int rep = 0; rep < REPS; ++rep) {
            uint64_t t0 = now_ns(), c0 = cnt_start();
            uint32_t chk = stlf_u32_u32(buf, buf, ITERS, 1);
            uint64_t t1 = now_ns(), c1 = cnt_end();
            res_take(&r, t1 - t0, c1 - c0, chk, first); first = false;
        }
        print_result("u32/u32 same addr off +0", r, ITERS, base);
    }
    for (uint32_t off = 0; off <= 4; off += 4) {
        Result r = {0}; bool first = true;
        for (int rep = 0; rep < REPS; ++rep) {
            uint64_t t0 = now_ns(), c0 = cnt_start();
            uint64_t chk = stlf_u32_u64(buf + off, buf + off, ITERS, 1);
            uint64_t t1 = now_ns(), c1 = cnt_end();
            res_take(&r, t1 - t0, c1 - c0, chk, first); first = false;
        }
        char name[64]; snprintf(name, sizeof(name), "u32 store -> u64 load off +%u", off);
        print_result(name, r, ITERS, base);
    }
    free(buf);
}

/* =========================================================================
 * 2. Dependent FP chain latency / bypass
 * ========================================================================= */
#define FPREP100(X) ".rept 100\n\t" X "\n\t.endr\n\t"
BENCH_NOINLINE static double fp_add_chain(uint32_t n, double x)
{
    double o = 1.0;
    uint64_t k = n;
    __asm__ volatile(
        "1:\n\t" FPREP100("fadd %d[x], %d[x], %d[o]")
        "subs %[n], %[n], #1\n\t"
        "b.ne 1b\n\t"
        : [x] "+&w"(x), [n] "+&r"(k)
        : [o] "w"(o));
    return x;
}
BENCH_NOINLINE static double fp_mul_chain(uint32_t n, double x)
{
    double c = 1.0000001;
    uint64_t k = n;
    __asm__ volatile(
        "1:\n\t" FPREP100("fmul %d[x], %d[x], %d[c]")
        "subs %[n], %[n], #1\n\t"
        "b.ne 1b\n\t"
        : [x] "+&w"(x), [n] "+&r"(k)
        : [c] "w"(c));
    return x;
}
BENCH_NOINLINE static double fp_sqrt_chain(uint32_t n, double x)
{
    uint64_t k = n;
    __asm__ volatile(
        "1:\n\t" FPREP100("fsqrt %d[x], %d[x]")
        "subs %[n], %[n], #1\n\t"
        "b.ne 1b\n\t"
        : [x] "+&w"(x), [n] "+&r"(k));
    return x;
}
BENCH_NOINLINE static double fp_add_mul_chain(uint32_t n, double x)
{
    double c = 1.0000001, o = 1.0;
    uint64_t k = n;
    __asm__ volatile(
        "1:\n\t"
        ".rept 50\n\t"
        "fadd %d[x], %d[x], %d[o]\n\t"
        "fmul %d[x], %d[x], %d[c]\n\t"
        ".endr\n\t"
        "subs %[n], %[n], #1\n\t"
        "b.ne 1b\n\t"
        : [x] "+&w"(x), [n] "+&r"(k)
        : [c] "w"(c), [o] "w"(o));
    return x;
}
BENCH_NOINLINE static double fp_add_sqrt_chain(uint32_t n, double x)
{
    double o = 1.0;
    uint64_t k = n;
    __asm__ volatile(
        "1:\n\t"
        ".rept 50\n\t"
        "fadd %d[x], %d[x], %d[o]\n\t"
        "fsqrt %d[x], %d[x]\n\t"
        ".endr\n\t"
        "subs %[n], %[n], #1\n\t"
        "b.ne 1b\n\t"
        : [x] "+&w"(x), [n] "+&r"(k)
        : [o] "w"(o));
    return x;
}

static void run_bypass(void)
{
    const uint32_t ITERS = 20000u;
    printf("\nBypass: dependent-chain latency (ns/instr; cnt/op at 13 MHz)\n");
    printf("  %-46s %10s %10s\n", "variant", "ns/op", "cnt/op");
    struct { const char *name; double (*fn)(uint32_t, double); } cases[] = {
        {"fadd chain", fp_add_chain},
        {"fmul chain", fp_mul_chain},
        {"fsqrt chain", fp_sqrt_chain},
        {"fadd+fmul pair (per instr)", fp_add_mul_chain},
        {"fadd+fsqrt pair (per instr)", fp_add_sqrt_chain},
    };
    double ns[5] = {0}, tick[5] = {0};
    for (int c = 0; c < 5; ++c) {
        Result r = {0}; bool first = true;
        for (int rep = 0; rep < REPS; ++rep) {
            uint64_t t0 = now_ns(), c0 = cnt_start();
            double v = cases[c].fn(ITERS, 1.5);
            uint64_t chk = (uint64_t)(v * 1e6) + 1;
            uint64_t t1 = now_ns(), c1 = cnt_end();
            res_take(&r, t1 - t0, c1 - c0, chk, first); first = false;
        }
        ns[c] = (double)r.ns / (ITERS * 100.0);
        tick[c] = (double)r.tick / (ITERS * 100.0);
        print_result(cases[c].name, r, ITERS * 100u, 0.0);
    }
    printf("  fadd+fmul: pair %.4f ns, sum of parts %.4f ns (ratio %.3f)\n",
           2.0 * ns[3], ns[0] + ns[1], (2.0 * ns[3]) / (ns[0] + ns[1]));
    printf("  fadd+fsqrt: pair %.4f ns, sum of parts %.4f ns (ratio %.3f)\n",
           2.0 * ns[4], ns[0] + ns[2], (2.0 * ns[4]) / (ns[0] + ns[2]));
    (void)tick;
}

/* =========================================================================
 * 3. Load ports: aligned vs cache-line-split
 * ========================================================================= */
#define LOAD8_BODY(O0, O1, O2, O3, O4, O5, O6, O7) \
    __asm__ volatile( \
        "1:\n\t" \
        "ldr %[v0], [%[p], " O0 "]\n\t" \
        "ldr %[v1], [%[p], " O1 "]\n\t" \
        "ldr %[v2], [%[p], " O2 "]\n\t" \
        "ldr %[v3], [%[p], " O3 "]\n\t" \
        "ldr %[v4], [%[p], " O4 "]\n\t" \
        "ldr %[v5], [%[p], " O5 "]\n\t" \
        "ldr %[v6], [%[p], " O6 "]\n\t" \
        "ldr %[v7], [%[p], " O7 "]\n\t" \
        "subs %[n], %[n], #1\n\t" \
        "b.ne 1b\n\t" \
        : [v0] "=&r"(v0), [v1] "=&r"(v1), [v2] "=&r"(v2), [v3] "=&r"(v3), \
          [v4] "=&r"(v4), [v5] "=&r"(v5), [v6] "=&r"(v6), [v7] "=&r"(v7), \
          [n] "+&r"(k) \
        : [p] "r"(p) \
        : "memory")

BENCH_NOINLINE static uint64_t loads_aligned_sameline(const uint8_t *base, uint32_t n)
{
    const uint8_t *p = base;
    uint64_t k = n, v0, v1, v2, v3, v4, v5, v6, v7;
    LOAD8_BODY("#0", "#8", "#16", "#24", "#32", "#40", "#48", "#56");
    return v0 ^ v1 ^ v2 ^ v3 ^ v4 ^ v5 ^ v6 ^ v7;
}
BENCH_NOINLINE static uint64_t loads_aligned_lines(const uint8_t *base, uint32_t n)
{
    const uint8_t *p = base;
    uint64_t k = n, v0, v1, v2, v3, v4, v5, v6, v7;
    LOAD8_BODY("#0", "#64", "#128", "#192", "#256", "#320", "#384", "#448");
    return v0 ^ v1 ^ v2 ^ v3 ^ v4 ^ v5 ^ v6 ^ v7;
}
BENCH_NOINLINE static uint64_t loads_split_lines(const uint8_t *base, uint32_t n)
{
    const uint8_t *p = base + 63;
    uint64_t k = n, v0, v1, v2, v3, v4, v5, v6, v7;
    LOAD8_BODY("#0", "#64", "#128", "#192", "#256", "#320", "#384", "#448");
    return v0 ^ v1 ^ v2 ^ v3 ^ v4 ^ v5 ^ v6 ^ v7;
}

static void run_ports(void)
{
    uint8_t *buf = (uint8_t *)bench_alloc_aligned(4096, 4096);
    for (size_t i = 0; i < 4096; ++i) buf[i] = (uint8_t)(i * 17u + 3u);
    const uint32_t ITERS = 2000000u;
    printf("\nLoad ports: 8 independent 8B loads per iteration\n");
    printf("  %-46s %10s %10s\n", "variant", "ns/load", "cnt/load");
    struct { const char *name; uint64_t (*fn)(const uint8_t *, uint32_t); } cases[] = {
        {"aligned, same cache line (0..56)", loads_aligned_sameline},
        {"aligned, 8 separate lines", loads_aligned_lines},
        {"unaligned, every load crosses a line", loads_split_lines},
    };
    double base = 0.0;
    for (int c = 0; c < 3; ++c) {
        Result r = {0}; bool first = true;
        for (int rep = 0; rep < REPS; ++rep) {
            uint64_t t0 = now_ns(), c0 = cnt_start();
            uint64_t chk = cases[c].fn(buf, ITERS);
            uint64_t t1 = now_ns(), c1 = cnt_end();
            res_take(&r, t1 - t0, c1 - c0, chk, first); first = false;
        }
        if (c == 0) base = (double)r.ns;
        print_result(cases[c].name, r, ITERS * 8u, base);
    }
    free(buf);
}

/* =========================================================================
 * 4. Mid-end/OoO capacity cliff: cold load - N adds - cold load
 * ========================================================================= */
BENCH_NOINLINE static uint64_t rob_probe(int n, const void *p1, const void *p2)
{
    uint64_t a = 0, b = 0;
    switch (n) {
#define ROB_CASE(N) \
    case N: __asm__ volatile( \
        "ldr %[a], [%[p1]]\n\t" \
        "mov x9, #0\n\t" \
        ".rept " #N "\n\t" \
        "add x9, x9, #1\n\t" \
        ".endr\n\t" \
        "ldr %[b], [%[p2]]\n\t" \
        : [a] "=&r"(a), [b] "=&r"(b) \
        : [p1] "r"(p1), [p2] "r"(p2) \
        : "x9", "memory"); break;
        ROB_CASE(0) ROB_CASE(16) ROB_CASE(32) ROB_CASE(48) ROB_CASE(64)
        ROB_CASE(80) ROB_CASE(96) ROB_CASE(112) ROB_CASE(128)
        ROB_CASE(144) ROB_CASE(160) ROB_CASE(192) ROB_CASE(224)
        ROB_CASE(256) ROB_CASE(320) ROB_CASE(384) ROB_CASE(512)
        ROB_CASE(768)
#undef ROB_CASE
        default: break;
    }
    return a ^ b;
}

static inline void flush_line(const void *p)
{
    __asm__ volatile("dc civac, %0" :: "r"(p) : "memory");
}

static int cmp_u64(const void *a, const void *b)
{
    uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b;
    return (x > y) - (x < y);
}

static void run_rob(void)
{
    const size_t BUF = 96u << 20;
    uint8_t *buf = (uint8_t *)bench_alloc_aligned(4096, BUF);
    memset(buf, 1, BUF);
    const void *p1 = buf + 4096;
    const void *p2 = buf + (48u << 20) + 4096;
    const int NS[] = {0, 16, 32, 48, 64, 80, 96, 112, 128, 144, 160, 192, 224, 256, 320, 384, 512, 768};
    const int BATCH = 64;
    const int SAMPLES = 15;
    uint64_t *samples = (uint64_t *)malloc((size_t)SAMPLES * sizeof(uint64_t));
    printf("\nMid-end/OoO cliff: cold load - N independent adds - cold load (batched, ns/probe)\n");
    printf("  %-46s %10s %10s %10s\n", "variant", "min ns", "med ns", "ratio");
    double base_med = 0.0;
    for (size_t k = 0; k < sizeof(NS) / sizeof(NS[0]); ++k) {
        int n = NS[k];
        uint64_t chk = 0;
        for (int s = 0; s < SAMPLES; ++s) {
            uint64_t t0 = now_ns();
            for (int b = 0; b < BATCH; ++b) {
                flush_line(p1);
                flush_line(p2);
                __asm__ volatile("dsb sy" ::: "memory");
                chk ^= rob_probe(n, p1, p2);
            }
            uint64_t t1 = now_ns();
            samples[s] = (t1 - t0) / (uint64_t)BATCH;
        }
        qsort(samples, (size_t)SAMPLES, sizeof(uint64_t), cmp_u64);
        if (k == 0) base_med = (double)samples[SAMPLES / 2];
        char name[64]; snprintf(name, sizeof(name), "sandwich N=%d adds", n);
        printf("  %-46s %10llu %10llu %9.3f\n", name,
               (unsigned long long)samples[0],
               (unsigned long long)samples[SAMPLES / 2],
               base_med / (double)samples[SAMPLES / 2]);
        (void)chk;
    }
    free(samples); free(buf);
}
/* =========================================================================
 * 5. Branch/BTB pressure
 * ========================================================================= */
BENCH_NOINLINE static uint32_t branch_probe(uint32_t outer, int nb)
{
    uint64_t loop = outer;
    switch (nb) {
#define BR_CASE(N) \
    case N: __asm__ volatile( \
        "mov x9, #0\n\t" \
        "1:\n\t" \
        ".rept " #N "\n\t" \
        "cbz x9, 2f\n\t" \
        "nop\n\t" \
        "nop\n\t" \
        "nop\n\t" \
        "2:\n\t" \
        ".endr\n\t" \
        "subs %[n], %[n], #1\n\t" \
        "b.ne 1b\n\t" \
        : [n] "+&r"(loop) : : "x9", "cc"); return (uint32_t)loop;
        BR_CASE(1) BR_CASE(8) BR_CASE(16) BR_CASE(17) BR_CASE(32)
        BR_CASE(64) BR_CASE(128) BR_CASE(256) BR_CASE(512) BR_CASE(1024)
        BR_CASE(2048)
#undef BR_CASE
        default: return (uint32_t)loop;
    }
}

static void run_branches(void)
{
    const int NB[] = {1, 8, 16, 17, 32, 64, 128, 256, 512, 1024, 2048};
    printf("\nBranch/BTB: N predictable taken branches per outer iteration\n");
    printf("  %-46s %10s %10s\n", "variant", "ns/branch", "cnt/branch");
    double base = 0.0;
    for (size_t k = 0; k < sizeof(NB) / sizeof(NB[0]); ++k) {
        uint32_t outer = 20000000u / (uint32_t)NB[k];
        if (outer < 1000u) outer = 1000u;
        Result r = {0}; bool first = true;
        for (int rep = 0; rep < REPS; ++rep) {
            uint64_t t0 = now_ns(), c0 = cnt_start();
            uint32_t chk = branch_probe(outer, NB[k]);
            uint64_t t1 = now_ns(), c1 = cnt_end();
            res_take(&r, t1 - t0, c1 - c0, chk, first); first = false;
        }
        if (k == 0) base = (double)r.ns;
        char name[64]; snprintf(name, sizeof(name), "N=%d predictable taken branches", NB[k]);
        print_result(name, r, (size_t)outer * (size_t)NB[k], base);
    }
}

/* =========================================================================
 * 6. RAS: recursive call/return depth
 * ========================================================================= */
static volatile uint64_t g_ras_sink = 12345;
BENCH_NOINLINE static uint64_t ras_recurse(int depth, uint64_t x);
static uint64_t (*volatile g_ras_recurse)(int, uint64_t) = ras_recurse;
BENCH_NOINLINE static uint64_t ras_recurse(int depth, uint64_t x)
{
    if (depth == 0) return x ^ g_ras_sink;
    uint64_t r = g_ras_recurse(depth - 1, x + 1u);
    return r + 1u;
}

static void run_ras(void)
{
    const int DEPTHS[] = {4, 8, 16, 32, 64, 128, 256};
    printf("\nRAS: recursive call/return depth vs cost per level\n");
    printf("  %-46s %10s %10s\n", "variant", "ns/level", "cnt/level");
    double base = 0.0;
    for (size_t k = 0; k < sizeof(DEPTHS) / sizeof(DEPTHS[0]); ++k) {
        int depth = DEPTHS[k];
        uint32_t calls = 2000000u / (uint32_t)(depth + 1);
        if (calls < 1000u) calls = 1000u;
        Result r = {0}; bool first = true;
        for (int rep = 0; rep < REPS; ++rep) {
            uint64_t t0 = now_ns(), c0 = cnt_start();
            uint64_t acc = 0;
            for (uint32_t i = 0; i < calls; ++i)
                acc += ras_recurse(depth, (uint64_t)i);
            uint64_t t1 = now_ns(), c1 = cnt_end();
            res_take(&r, t1 - t0, c1 - c0, acc, first); first = false;
        }
        if (k == 0) base = (double)r.ns;
        char name[64]; snprintf(name, sizeof(name), "recursion depth %d", depth);
        print_result(name, r, (size_t)calls * (size_t)(depth + 1), base);
    }
}

/* =========================================================================
 * 7. 2D power-of-two pitch vs padded
 * ========================================================================= */
BENCH_NOINLINE static uint64_t column_sum(const float *a, uint32_t rows,
                                           uint32_t cols, uint32_t pitch,
                                           uint32_t sweeps)
{
    double total = 0.0;
    for (uint32_t s = 0; s < sweeps; ++s) {
        for (uint32_t c = 0; c < cols; ++c) {
            float s0 = 0, s1 = 0, s2 = 0, s3 = 0;
            float s4 = 0, s5 = 0, s6 = 0, s7 = 0;
            const float *p = a + c;
            uint32_t r = 0;
            for (; r + 8u <= rows; r += 8u) {
                s0 += p[0u * pitch]; s1 += p[1u * pitch];
                s2 += p[2u * pitch]; s3 += p[3u * pitch];
                s4 += p[4u * pitch]; s5 += p[5u * pitch];
                s6 += p[6u * pitch]; s7 += p[7u * pitch];
                p += 8u * pitch;
            }
            for (; r < rows; ++r) s0 += *p, p += pitch;
            total += (double)(((s0 + s1) + (s2 + s3)) + ((s4 + s5) + (s6 + s7)));
        }
        __asm__ volatile("" : "+m"(total));
    }
    return (uint64_t)(int64_t)total;
}

static void run_pitch(void)
{
    const uint32_t ROWS = 256, COLS = 256;
    const uint32_t PITCH_A = 1024;
    const uint32_t PITCH_B = 1024 + 16;
    float *a = (float *)bench_alloc_aligned(64, (size_t)ROWS * PITCH_A * sizeof(float));
    float *b = (float *)bench_alloc_aligned(64, (size_t)ROWS * PITCH_B * sizeof(float));
    for (uint32_t r = 0; r < ROWS; ++r) {
        for (uint32_t c = 0; c < PITCH_A; ++c)
            a[(size_t)r * PITCH_A + c] = (float)((r + c) & 255u);
        for (uint32_t c = 0; c < PITCH_B; ++c)
            b[(size_t)r * PITCH_B + c] = (float)((r + c) & 255u);
    }
    const uint32_t SWEEPS = 20;
    printf("\n2D row pitch: vertical column sums, 256x256, ~1MB working set\n");
    printf("  %-46s %10s %10s\n", "variant", "ns/load", "cnt/load");
    struct { const char *name; float *m; uint32_t pitch; } cases[] = {
        {"power-of-2 pitch 1024 floats (4096B)", a, PITCH_A},
        {"padded pitch 1024+16 floats (+64B)", b, PITCH_B},
    };
    double base = 0.0;
    for (int c = 0; c < 2; ++c) {
        Result r = {0}; bool first = true;
        for (int rep = 0; rep < REPS; ++rep) {
            uint64_t t0 = now_ns(), c0 = cnt_start();
            uint64_t chk = column_sum(cases[c].m, ROWS, COLS, cases[c].pitch, SWEEPS);
            uint64_t t1 = now_ns(), c1 = cnt_end();
            res_take(&r, t1 - t0, c1 - c0, chk, first); first = false;
        }
        if (c == 0) base = (double)r.ns;
        print_result(cases[c].name, r, (size_t)SWEEPS * ROWS * COLS, base);
    }
    free(a); free(b);
}

/* =========================================================================
 * 8. Large write-only buffer: normal stores vs STNP non-temporal hint
 * ========================================================================= */
#define FILL_KERNEL(tag, STORE) \
BENCH_NOINLINE static void fill_##tag(float *dst, size_t nfloats) \
{ \
    uint64_t n = (uint64_t)(nfloats / 16u); \
    float32x4_t v = vdupq_n_f32(1.25f); \
    __asm__ volatile( \
        "1:\n\t" \
        STORE " %q[v], %q[v], [%[p]]\n\t" \
        STORE " %q[v], %q[v], [%[p], #32]\n\t" \
        "add %[p], %[p], #64\n\t" \
        "subs %[n], %[n], #1\n\t" \
        "b.ne 1b\n\t" \
        "dsb sy\n\t" \
        : [p] "+&r"(dst), [n] "+&r"(n) \
        : [v] "w"(v) \
        : "memory"); \
}
FILL_KERNEL(normal, "stp")
FILL_KERNEL(stream, "stnp")

static void run_write_stream(void)
{
    const size_t NBYTES = 64u << 20;
    float *dst = (float *)bench_alloc_aligned(64, NBYTES);
    size_t nfloats = NBYTES / sizeof(float);
    printf("\nLarge write-only buffer (64 MB > L3): normal STP vs STNP streaming\n");
    printf("  %-46s %10s %10s\n", "variant", "ns/byte", "cnt/byte");
    struct { const char *name; void (*fn)(float *, size_t); } cases[] = {
        {"normal stp q,q", fill_normal},
        {"non-temporal hint stnp q,q", fill_stream},
    };
    double base = 0.0;
    for (int c = 0; c < 2; ++c) {
        Result r = {0}; bool first = true;
        for (int rep = 0; rep < REPS; ++rep) {
            uint64_t t0 = now_ns(), c0 = cnt_start();
            cases[c].fn(dst, nfloats);
            uint64_t t1 = now_ns(), c1 = cnt_end();
            uint64_t chk = (uint64_t)(dst[0] * 1000.0f) ^ (uint64_t)(dst[nfloats - 1] * 1000.0f);
            res_take(&r, t1 - t0, c1 - c0, chk, first); first = false;
        }
        if (c == 0) base = (double)r.ns;
        print_result(cases[c].name, r, NBYTES, base);
    }
    free(dst);
}

/* =========================================================================
 * 9. Linear copy prefetch
 * ========================================================================= */
#define COPY_KERNEL(tag, PF) \
BENCH_NOINLINE static void copy_##tag(uint8_t *dst, const uint8_t *src, size_t bytes) \
{ \
    uint64_t n = (uint64_t)(bytes / 64u); \
    uint8x16_t q0, q1, q2, q3; \
    __asm__ volatile( \
        "1:\n\t" \
        PF \
        "ldr %q[q0], [%[s]]\n\t" \
        "ldr %q[q1], [%[s], #16]\n\t" \
        "ldr %q[q2], [%[s], #32]\n\t" \
        "ldr %q[q3], [%[s], #48]\n\t" \
        "str %q[q0], [%[d]]\n\t" \
        "str %q[q1], [%[d], #16]\n\t" \
        "str %q[q2], [%[d], #32]\n\t" \
        "str %q[q3], [%[d], #48]\n\t" \
        "add %[s], %[s], #64\n\t" \
        "add %[d], %[d], #64\n\t" \
        "subs %[n], %[n], #1\n\t" \
        "b.ne 1b\n\t" \
        : [q0] "=&w"(q0), [q1] "=&w"(q1), [q2] "=&w"(q2), [q3] "=&w"(q3), \
          [s] "+&r"(src), [d] "+&r"(dst), [n] "+&r"(n) \
        : : "memory"); \
}
COPY_KERNEL(nopf, "")
COPY_KERNEL(pf16, "prfm pldl1keep, [%[s], #1024]\n\t")

static void run_copy_prefetch(void)
{
    const size_t NBYTES = 32u << 20;
    uint8_t *src = (uint8_t *)bench_alloc_aligned(64, NBYTES);
    uint8_t *dst = (uint8_t *)bench_alloc_aligned(64, NBYTES);
    for (size_t i = 0; i < NBYTES; ++i) src[i] = (uint8_t)(i * 31u + 7u);
    memset(dst, 0, NBYTES);
    printf("\nLinear copy (32 MB), software prefetch 16 lines ahead vs none\n");
    printf("  %-46s %10s %10s\n", "variant", "ns/byte", "cnt/byte");
    struct { const char *name; void (*fn)(uint8_t *, const uint8_t *, size_t); } cases[] = {
        {"no software prefetch", copy_nopf},
        {"prfm pldl1keep src + 16 lines", copy_pf16},
    };
    double base = 0.0;
    for (int c = 0; c < 2; ++c) {
        Result r = {0}; bool first = true;
        for (int rep = 0; rep < REPS; ++rep) {
            memset(dst, 0, NBYTES);
            uint64_t t0 = now_ns(), c0 = cnt_start();
            cases[c].fn(dst, src, NBYTES);
            uint64_t t1 = now_ns(), c1 = cnt_end();
            uint64_t chk = (uint64_t)dst[0] ^ ((uint64_t)dst[NBYTES / 2] << 8)
                         ^ ((uint64_t)dst[NBYTES - 1] << 16);
            res_take(&r, t1 - t0, c1 - c0, chk, first); first = false;
        }
        if (c == 0) base = (double)r.ns;
        print_result(cases[c].name, r, NBYTES, base);
    }
    free(src); free(dst);
}

/* =========================================================================
 * 10. Dependent linked-list vs independent array traversal
 * ========================================================================= */
typedef struct Node {
    struct Node *next;
    uint64_t val;
    uint8_t pad[48];
} Node;

BENCH_NOINLINE static uint64_t sum_list(const Node *head, uint32_t traversals)
{
    uint64_t acc = 0;
    for (uint32_t t = 0; t < traversals; ++t) {
        const Node *p = head;
        while (p) {
            acc += p->val;
            p = p->next;
        }
        __asm__ volatile("" : "+r"(acc));
    }
    return acc;
}

BENCH_NOINLINE static uint64_t sum_array_vec(const uint64_t *a, uint32_t n,
                                              uint32_t traversals)
{
    uint64_t acc = 0;
    for (uint32_t t = 0; t < traversals; ++t) {
        uint64x2_t s0 = vdupq_n_u64(0), s1 = vdupq_n_u64(0);
        uint32_t i = 0;
        for (; i + 4u <= n; i += 4u) {
            s0 = vaddq_u64(s0, vld1q_u64(a + i));
            s1 = vaddq_u64(s1, vld1q_u64(a + i + 2u));
        }
        uint64x2_t s = vaddq_u64(s0, s1);
        acc += vgetq_lane_u64(s, 0) + vgetq_lane_u64(s, 1);
        __asm__ volatile("" : "+r"(acc));
    }
    return acc;
}

BENCH_NOINLINE static uint64_t sum_array_scalar(const uint64_t *a, uint32_t n,
                                                uint32_t traversals)
{
    uint64_t acc = 0;
    for (uint32_t t = 0; t < traversals; ++t) {
        uint64_t a0 = 0, a1 = 0, a2 = 0, a3 = 0;
        uint32_t i = 0;
#pragma clang loop vectorize(disable) unroll(disable)
        for (; i + 4u <= n; i += 4u) {
            a0 += a[i + 0]; a1 += a[i + 1]; a2 += a[i + 2]; a3 += a[i + 3];
            __asm__ volatile("" : "+r"(a0), "+r"(a1), "+r"(a2), "+r"(a3));
        }
        acc += a0 + a1 + a2 + a3;
        __asm__ volatile("" : "+r"(acc));
    }
    return acc;
}

static void run_list_vs_array(void)
{
    const uint32_t N = 256;
    const uint32_t TRAV = 100000;
    Node *nodes = (Node *)bench_alloc_aligned(64, (size_t)N * sizeof(Node));
    uint64_t *vals = (uint64_t *)bench_alloc_aligned(64, (size_t)N * sizeof(uint64_t));
    for (uint32_t i = 0; i < N; ++i) {
        nodes[i].next = (i + 1 < N) ? &nodes[i + 1] : NULL;
        nodes[i].val = (uint64_t)(i * 3u + 1u);
        vals[i] = nodes[i].val;
    }
    printf("\nDependent pointer chase vs independent array loads (256 elems, L1-resident)\n");
    printf("  %-46s %10s %10s\n", "variant", "ns/elem", "cnt/elem");
    Result rl = {0}, ra = {0}, rs = {0};
    for (int rep = 0; rep < REPS; ++rep) {
        uint64_t t0 = now_ns(), c0 = cnt_start();
        uint64_t cl = sum_list(nodes, TRAV);
        uint64_t t1 = now_ns(), c1 = cnt_end();
        res_take(&rl, t1 - t0, c1 - c0, cl, rep == 0);
        t0 = now_ns(); c0 = cnt_start();
        uint64_t ca = sum_array_vec(vals, N, TRAV);
        t1 = now_ns(); c1 = cnt_end();
        res_take(&ra, t1 - t0, c1 - c0, ca, rep == 0);
        t0 = now_ns(); c0 = cnt_start();
        uint64_t cs = sum_array_scalar(vals, N, TRAV);
        t1 = now_ns(); c1 = cnt_end();
        res_take(&rs, t1 - t0, c1 - c0, cs, rep == 0);
    }
    print_result("linked list ptr chase", rl, (size_t)TRAV * N, 0.0);
    print_result("independent array (4 accum, NEON u64x2)", ra, (size_t)TRAV * N, (double)rl.ns);
    print_result("independent array (4 accum, scalar)", rs, (size_t)TRAV * N, (double)rl.ns);
    free(nodes); free(vals);
}

/* =========================================================================
 * 11. Irregular indirect gather: software prefetch distances
 * ========================================================================= */
#define GATHER_KERNEL(DIST) \
BENCH_NOINLINE static uint64_t gather_##DIST(const uint32_t *data, \
                                              const uint32_t *idx, uint32_t n) \
{ \
    uint64_t sum = 0; \
    uint32_t i = 0; \
    if (DIST > 0) { \
        uint32_t lim = (n > (uint32_t)DIST) ? n - (uint32_t)DIST : 0u; \
        for (; i < lim; ++i) { \
            const void *pf = &data[idx[i + (DIST)]]; \
            __asm__ volatile("prfm pldl1keep, [%0]" :: "r"(pf)); \
            sum += data[idx[i]]; \
        } \
    } \
    for (; i < n; ++i) sum += data[idx[i]]; \
    return sum; \
}
GATHER_KERNEL(0)
GATHER_KERNEL(8)
GATHER_KERNEL(16)
GATHER_KERNEL(32)
GATHER_KERNEL(64)

static void run_gather(void)
{
    const uint32_t NDATA = 1u << 22;
    const uint32_t NIDX = 1u << 20;
    uint32_t *data = (uint32_t *)bench_alloc_aligned(64, (size_t)NDATA * sizeof(uint32_t));
    uint32_t *idx = (uint32_t *)bench_alloc_aligned(64, (size_t)NIDX * sizeof(uint32_t));
    for (uint32_t i = 0; i < NDATA; ++i) data[i] = i * 2654435761u + 1u;
    uint64_t seed = 0x123456789abcdefull;
    for (uint32_t i = 0; i < NIDX; ++i)
        idx[i] = (uint32_t)(splitmix64(&seed) % NDATA);
    printf("\nIrregular indirect gather (16 MB data, 1M random indices)\n");
    printf("  %-46s %10s %10s\n", "variant", "ns/op", "cnt/op");
    struct { const char *name; uint64_t (*fn)(const uint32_t *, const uint32_t *, uint32_t); } cases[] = {
        {"no software prefetch", gather_0},
        {"prefetch idx + 8", gather_8},
        {"prefetch idx + 16", gather_16},
        {"prefetch idx + 32", gather_32},
        {"prefetch idx + 64", gather_64},
    };
    double base = 0.0;
    for (int c = 0; c < 5; ++c) {
        Result r = {0}; bool first = true;
        for (int rep = 0; rep < REPS; ++rep) {
            uint64_t t0 = now_ns(), c0 = cnt_start();
            uint64_t chk = cases[c].fn(data, idx, NIDX);
            uint64_t t1 = now_ns(), c1 = cnt_end();
            res_take(&r, t1 - t0, c1 - c0, chk, first); first = false;
        }
        if (c == 0) base = (double)r.ns;
        print_result(cases[c].name, r, NIDX, base);
    }
    free(data); free(idx);
}

/* =========================================================================
 * 12. Random 4K page-walk footprint (TLB/cache reach curve)
 * ========================================================================= */
static void run_pagewalk(void)
{
    const uint32_t PAGES_SET[] = {64, 256, 1024, 4096, 8192};
    const uint32_t HOPS = 300000;
    printf("\nRandom 4K page walk footprint (one line per page, dependent chain)\n");
    printf("  %-46s %10s %10s %8s\n", "variant", "ns/hop", "cnt/hop", "speedup");
    double base = 0.0;
    for (size_t k = 0; k < sizeof(PAGES_SET) / sizeof(PAGES_SET[0]); ++k) {
        uint32_t PAGES = PAGES_SET[k];
        size_t BYTES = (size_t)PAGES * 4096u;
        uint32_t *order = (uint32_t *)malloc((size_t)PAGES * sizeof(uint32_t));
        for (uint32_t i = 0; i < PAGES; ++i) order[i] = i;
        uint64_t seed = 0x987654321abcdefull;
        for (uint32_t i = PAGES - 1; i > 0; --i) {
            uint32_t j = (uint32_t)(splitmix64(&seed) % (i + 1));
            uint32_t tmp = order[i]; order[i] = order[j]; order[j] = tmp;
        }
        uint8_t *mem = (uint8_t *)mmap(NULL, BYTES, PROT_READ | PROT_WRITE,
                                       MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (mem == MAP_FAILED) { perror("mmap"); free(order); return; }
        for (uint32_t i = 0; i < PAGES; ++i) {
            uint32_t cur = order[i];
            uint32_t nxt = order[(i + 1u) % PAGES];
            uint32_t ro = ((cur >> 5) & 63u) * 64u;
            uint32_t rn = ((nxt >> 5) & 63u) * 64u;
            *(uint32_t *)(mem + (size_t)cur * 4096u + ro) =
                (uint32_t)((size_t)nxt * 4096u + rn);
        }
        Result r = {0}; bool first = true;
        for (int rep = 0; rep < REPS; ++rep) {
            uint64_t t0 = now_ns(), c0 = cnt_start();
            uint32_t off = order[0] * 4096u + ((order[0] >> 5) & 63u) * 64u;
            uint64_t chk = 0;
            for (uint32_t h = 0; h < HOPS; ++h) {
                chk += off;
                off = *(const uint32_t *)(mem + off);
            }
            chk ^= off;
            uint64_t t1 = now_ns(), c1 = cnt_end();
            res_take(&r, t1 - t0, c1 - c0, chk, first); first = false;
        }
        if (k == 0) base = (double)r.ns;
        char name[64];
        snprintf(name, sizeof(name), "%u pages (%u KB)", PAGES, PAGES * 4u);
        print_result(name, r, HOPS, base);
        munmap(mem, BYTES);
        free(order);
    }
}

static volatile uint64_t g_warm_sink;
static void warmup_cpu(void)
{
    uint64_t x = 1, t0 = now_ns();
    while (now_ns() - t0 < 300000000ull) {
        for (int i = 0; i < 20000; ++i)
            x = x * 6364136223846793005ull + 1442695040888963407ull;
    }
    g_warm_sink = x;
}

int main(void)
{
    printf("AArch64 microarchitecture bench — pin to one core "
           "(A75: taskset 40, A55: taskset 1)\n");
    printf("ns from CLOCK_MONOTONIC; cnt from cntvct_el0 (13 MHz on this device)\n");
    warmup_cpu();
    run_stlf();
    run_bypass();
    run_ports();
    run_rob();
    run_branches();
    run_ras();
    run_pitch();
    run_write_stream();
    run_copy_prefetch();
    run_list_vs_array();
    run_gather();
    run_pagewalk();
    return 0;
}
