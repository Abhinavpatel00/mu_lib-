/*
 * bench_microarch.c — Microarchitecture-effect proofs for mu_lib skills
 * =========================================================================
 * Backs the hardware claims in AGENTS.md and .agents/skills with runnable
 * measurements on the local x86-64 core.  Cases:
 *   1. STLF forwarding latency vs load/store offset & width
 *   2. Dependent-chain bypass penalty (add/mul/sqrt)
 *   3. Load-port upper bound: aligned vs cache-line-split / cross-line gather
 *   4. Mid-end/ROB capacity cliff: cold-load / N-independent-ops sandwich
 *   5. Branch/BTB pressure: N predictable taken branches in a hot loop
 *   6. RAS: recursive call/return depth vs cost per level
 *   7. 2D power-of-two row pitch vs +64B padded pitch (L1d set conflicts)
 *   8. Large write-only buffer: normal stores vs non-temporal streaming stores
 *   9. Software prefetch on a linear copy stream (no prefetch vs prefetch)
 *  10. Dependent linked-list traversal vs independent array traversal (L1)
 *  11. Irregular indirect gather: software prefetch distances
 *  12. Hugepages: dependent 4K-page walk vs MADV_HUGEPAGE 2MB pages (TLB)
 *
 * Build/run:
 *   gcc -O3 -march=native -std=c11 -Wall -Wextra -Werror -I.. -I../mu \
 *       -o bench_microarch bench_microarch.c
 *   taskset -c 0 ./bench_microarch
 *
 * Notes:
 *  - `tsc/op` is invariant TSC ticks (__rdtscp), not core clock cycles;
 *    ratios are the meaningful comparison. `ns/op` is CLOCK_MONOTONIC.
 *  - Cold-load cases use CLFLUSH on two pages; min over samples filters IRQs.
 *  - PMU counters (branch-misses, cache misses) are not required; run
 *    `perf stat` alongside if you want to confirm a mechanism.
 */
#include "bench_common.h"
#include <sys/mman.h>
#include <unistd.h>
#include <immintrin.h>

#define REPS 7

typedef struct {
    uint64_t ns;
    uint64_t tsc;
    uint64_t chk;
} Result;

static inline void res_take(Result *r, uint64_t ns, uint64_t tsc, uint64_t chk, bool first)
{
    if (first || ns < r->ns) r->ns = ns;
    if (first || tsc < r->tsc) r->tsc = tsc;
    /* Consume the checksum on every rep: otherwise a compiler may peel the
     * first iteration and dead-code-eliminate the timed kernel in later reps. */
    if (first) r->chk = chk;
    else if (r->chk != chk) r->chk ^= chk;
}

static void print_result(FILE *csv, const char *group, const char *case_name,
                         const char *variant, Result r, size_t ops, double base_ns)
{
    double ns_op = (double)r.ns / (double)ops;
    double tsc_op = (double)r.tsc / (double)ops;
    double speedup = base_ns > 0.0 ? base_ns / (double)r.ns : 1.0;
    printf("  %-40s %9.3f %9.3f %8.2fx  0x%llx\n",
           variant, ns_op, tsc_op, speedup, (unsigned long long)r.chk);
    if (csv)
        fprintf(csv, "%s,%s,\"%s\",%.4f,%.4f,%.3f,0x%llx\n",
                group, case_name, variant, ns_op, tsc_op, speedup,
                (unsigned long long)r.chk);
}

/* =========================================================================
 * 1. STLF forwarding: offset & width dependence
 * ========================================================================= */
BENCH_NOINLINE static uint64_t stlf_u64_u64(void *ps, void *pl, uint32_t n, uint64_t x)
{
    __asm__ volatile(
        "1:\n\t"
        "movq %[x], (%[ps])\n\t"
        "movq (%[pl]), %[x]\n\t"
        "incq %[x]\n\t"
        "dec %[n]\n\t"
        "jnz 1b\n\t"
        : [x] "+r"(x), [n] "+r"(n)
        : [ps] "r"(ps), [pl] "r"(pl)
        : "memory");
    return x;
}

BENCH_NOINLINE static uint64_t stlf_u32_u64(void *ps, void *pl, uint32_t n, uint64_t x)
{
    __asm__ volatile(
        "1:\n\t"
        "movl %k[x], (%[ps])\n\t"
        "movq (%[pl]), %[x]\n\t"
        "incq %[x]\n\t"
        "dec %[n]\n\t"
        "jnz 1b\n\t"
        : [x] "+r"(x), [n] "+r"(n)
        : [ps] "r"(ps), [pl] "r"(pl)
        : "memory");
    return x;
}

static void run_stlf(FILE *csv)
{
    uint8_t *buf = (uint8_t *)bench_alloc_aligned(4096, 4096);
    memset(buf, 0, 4096);
    const uint32_t ITERS = 1000000u;
    printf("\nSTLF: u64 store -> u64 load at same address, cache-line offsets\n");
    printf("  %-40s %9s %9s\n", "variant", "ns/op", "tsc/op");
    double base = 0.0;
    for (uint32_t off = 0; off < 64; off += 8) {
        Result r = {0}; bool first = true;
        for (int rep = 0; rep < REPS; ++rep) {
            uint64_t t0 = bench_now_ns(), c0 = bench_rdtsc_start();
            uint64_t chk = stlf_u64_u64(buf + off, buf + off, ITERS, 1);
            uint64_t t1 = bench_now_ns(), c1 = bench_rdtsc_end();
            res_take(&r, t1 - t0, c1 - c0, chk, first); first = false;
        }
        if (off == 0) base = (double)r.ns;
        char name[64]; snprintf(name, sizeof(name), "u64/u64 same addr off +%u", off);
        print_result(csv, "stlf", "stlf_offset", name, r, ITERS, base);
    }
    printf("\nSTLF: u64 store @+0 -> u64 load @+d (partial overlap, bytes)\n");
    for (uint32_t d = 1; d <= 8; ++d) {
        Result r = {0}; bool first = true;
        for (int rep = 0; rep < REPS; ++rep) {
            uint64_t t0 = bench_now_ns(), c0 = bench_rdtsc_start();
            uint64_t chk = stlf_u64_u64(buf, buf + d, ITERS, 1);
            uint64_t t1 = bench_now_ns(), c1 = bench_rdtsc_end();
            res_take(&r, t1 - t0, c1 - c0, chk, first); first = false;
        }
        char name[64]; snprintf(name, sizeof(name), "u64 store +0 -> u64 load +%u", d);
        print_result(csv, "stlf", "stlf_partial_offset", name, r, ITERS, base);
    }
    printf("\nSTLF: u32 store -> u64 wide load (same address)\n");
    for (uint32_t off = 0; off <= 4; off += 4) {
        Result r = {0}; bool first = true;
        for (int rep = 0; rep < REPS; ++rep) {
            uint64_t t0 = bench_now_ns(), c0 = bench_rdtsc_start();
            uint64_t chk = stlf_u32_u64(buf + off, buf + off, ITERS, 1);
            uint64_t t1 = bench_now_ns(), c1 = bench_rdtsc_end();
            res_take(&r, t1 - t0, c1 - c0, chk, first); first = false;
        }
        char name[64]; snprintf(name, sizeof(name), "u32 store -> u64 load off +%u", off);
        print_result(csv, "stlf", "stlf_narrow", name, r, ITERS, base);
    }
    free(buf);
}

/* =========================================================================
 * 2. Bypass penalty: dependent chain latency vs sum of individual latencies
 * ========================================================================= */
#define FPREP100(X) ".rept 100\n\t" X "\n\t" ".endr\n\t"
BENCH_NOINLINE static double fp_add_chain(uint32_t n, double x)
{
    __m128d v = _mm_set_sd(x), o = _mm_set_sd(1.0);
    __asm__ volatile("1:\n\t" FPREP100("addsd %[o], %[x]")
                     "dec %[n]\n\tjnz 1b\n\t"
                     : [x] "+x"(v), [n] "+r"(n) : [o] "x"(o));
    return _mm_cvtsd_f64(v);
}
BENCH_NOINLINE static double fp_mul_chain(uint32_t n, double x)
{
    __m128d v = _mm_set_sd(x), c = _mm_set_sd(1.0000001);
    __asm__ volatile("1:\n\t" FPREP100("mulsd %[c], %[x]")
                     "dec %[n]\n\tjnz 1b\n\t"
                     : [x] "+x"(v), [n] "+r"(n) : [c] "x"(c));
    return _mm_cvtsd_f64(v);
}
BENCH_NOINLINE static double fp_sqrt_chain(uint32_t n, double x)
{
    __m128d v = _mm_set_sd(x);
    __asm__ volatile("1:\n\t" FPREP100("sqrtsd %[x], %[x]")
                     "dec %[n]\n\tjnz 1b\n\t"
                     : [x] "+x"(v), [n] "+r"(n));
    return _mm_cvtsd_f64(v);
}
BENCH_NOINLINE static double fp_add_mul_chain(uint32_t n, double x)
{
    __m128d v = _mm_set_sd(x), c = _mm_set_sd(1.0000001), o = _mm_set_sd(1.0);
    __asm__ volatile("1:\n\t.rept 50\n\taddsd %[o], %[x]\n\tmulsd %[c], %[x]\n\t.endr\n\t"
                     "dec %[n]\n\tjnz 1b\n\t"
                     : [x] "+x"(v), [n] "+r"(n) : [c] "x"(c), [o] "x"(o));
    return _mm_cvtsd_f64(v);
}
BENCH_NOINLINE static double fp_add_sqrt_chain(uint32_t n, double x)
{
    __m128d v = _mm_set_sd(x), o = _mm_set_sd(1.0);
    __asm__ volatile("1:\n\t.rept 50\n\taddsd %[o], %[x]\n\tsqrtsd %[x], %[x]\n\t.endr\n\t"
                     "dec %[n]\n\tjnz 1b\n\t"
                     : [x] "+x"(v), [n] "+r"(n) : [o] "x"(o));
    return _mm_cvtsd_f64(v);
}

static void run_bypass(FILE *csv)
{
    const uint32_t ITERS = 20000u; /* x 100 inner ops = 2M instructions */
    printf("\nBypass: dependent-chain latency (TSC ticks/instruction)\n");
    printf("  %-40s %9s %9s\n", "variant", "ns/op", "tsc/op");
    struct { const char *name; double (*fn)(uint32_t, double); } cases[] = {
        {"addsd chain", fp_add_chain},
        {"mulsd chain", fp_mul_chain},
        {"sqrtsd chain", fp_sqrt_chain},
        {"addsd+mulsd pair (per instr)", fp_add_mul_chain},
        {"addsd+sqrtsd pair (per instr)", fp_add_sqrt_chain},
    };
    double tsc[6] = {0}, ns[6] = {0};
    for (int c = 0; c < 5; ++c) {
        Result r = {0}; bool first = true;
        for (int rep = 0; rep < REPS; ++rep) {
            uint64_t t0 = bench_now_ns(), c0 = bench_rdtsc_start();
            double v = cases[c].fn(ITERS, 1.5);
            uint64_t chk = (uint64_t)(v * 1e6) + 1;
            uint64_t t1 = bench_now_ns(), c1 = bench_rdtsc_end();
            res_take(&r, t1 - t0, c1 - c0, chk, first); first = false;
        }
        ns[c] = (double)r.ns / (ITERS * 100.0);
        tsc[c] = (double)r.tsc / (ITERS * 100.0);
        print_result(csv, "bypass", "fp_chain", cases[c].name, r, ITERS * 100, 0.0);
    }
    printf("  sum(addsd)+sum(mulsd) = %.3f tsc/op ; pair measured = %.3f tsc/pair (%.3f vs %.3f)\n",
           tsc[0] + tsc[1], tsc[3] * 2.0, tsc[3] * 2.0, tsc[0] + tsc[1]);
    printf("  sum(addsd)+sum(sqrtsd)= %.3f tsc/op ; pair measured = %.3f tsc/pair (%.3f vs %.3f)\n",
           tsc[0] + tsc[2], tsc[4] * 2.0, tsc[4] * 2.0, tsc[0] + tsc[2]);
    (void)ns;
}

/* =========================================================================
 * 3. Load-port restrictions: aligned vs cache-line-split
 * ========================================================================= */
#define LOAD8_BODY(o0, o1, o2, o3, o4, o5, o6, o7)                           \
    __asm__ volatile(                                                        \
        "1:\n\t"                                                             \
        "movq " o0 ", %[v0]\n\t"                                             \
        "movq " o1 ", %[v1]\n\t"                                             \
        "movq " o2 ", %[v2]\n\t"                                             \
        "movq " o3 ", %[v3]\n\t"                                             \
        "movq " o4 ", %[v4]\n\t"                                             \
        "movq " o5 ", %[v5]\n\t"                                             \
        "movq " o6 ", %[v6]\n\t"                                             \
        "movq " o7 ", %[v7]\n\t"                                             \
        "dec %[n]\n\t"                                                       \
        "jnz 1b\n\t"                                                         \
        : [v0] "=&r"(v0), [v1] "=&r"(v1), [v2] "=&r"(v2), [v3] "=&r"(v3),   \
          [v4] "=&r"(v4), [v5] "=&r"(v5), [v6] "=&r"(v6), [v7] "=&r"(v7),   \
          [n] "+r"(n)                                                        \
        : [p] "r"(p)                                                         \
        : "memory")

BENCH_NOINLINE static uint64_t loads_aligned_sameline(const uint8_t *p, uint32_t n)
{
    uint64_t v0, v1, v2, v3, v4, v5, v6, v7;
    LOAD8_BODY("(0)(%[p])", "(8)(%[p])", "(16)(%[p])", "(24)(%[p])",
               "(32)(%[p])", "(40)(%[p])", "(48)(%[p])", "(56)(%[p])");
    return v0 ^ v1 ^ v2 ^ v3 ^ v4 ^ v5 ^ v6 ^ v7;
}
BENCH_NOINLINE static uint64_t loads_aligned_lines(const uint8_t *p, uint32_t n)
{
    uint64_t v0, v1, v2, v3, v4, v5, v6, v7;
    LOAD8_BODY("(0)(%[p])", "(64)(%[p])", "(128)(%[p])", "(192)(%[p])",
               "(256)(%[p])", "(320)(%[p])", "(384)(%[p])", "(448)(%[p])");
    return v0 ^ v1 ^ v2 ^ v3 ^ v4 ^ v5 ^ v6 ^ v7;
}
BENCH_NOINLINE static uint64_t loads_split_lines(const uint8_t *p, uint32_t n)
{
    uint64_t v0, v1, v2, v3, v4, v5, v6, v7;
    LOAD8_BODY("(63)(%[p])", "(127)(%[p])", "(191)(%[p])", "(255)(%[p])",
               "(319)(%[p])", "(383)(%[p])", "(447)(%[p])", "(511)(%[p])");
    return v0 ^ v1 ^ v2 ^ v3 ^ v4 ^ v5 ^ v6 ^ v7;
}

static void run_ports(FILE *csv)
{
    uint8_t *buf = (uint8_t *)bench_alloc_aligned(4096, 4096);
    for (size_t i = 0; i < 4096; ++i) buf[i] = (uint8_t)(i * 17u + 3u);
    const uint32_t ITERS = 2000000u;
    printf("\nLoad ports: 8 independent 8B loads per iteration\n");
    printf("  %-40s %9s %9s\n", "variant", "ns/load", "tsc/load");
    struct { const char *name; uint64_t (*fn)(const uint8_t *, uint32_t); } cases[] = {
        {"aligned, same cache line (0..56)", loads_aligned_sameline},
        {"aligned, 8 separate lines", loads_aligned_lines},
        {"unaligned, every load crosses a line", loads_split_lines},
    };
    double base = 0.0;
    for (int c = 0; c < 3; ++c) {
        Result r = {0}; bool first = true;
        for (int rep = 0; rep < REPS; ++rep) {
            uint64_t t0 = bench_now_ns(), c0 = bench_rdtsc_start();
            uint64_t chk = cases[c].fn(buf, ITERS);
            uint64_t t1 = bench_now_ns(), c1 = bench_rdtsc_end();
            res_take(&r, t1 - t0, c1 - c0, chk, first); first = false;
        }
        if (c == 0) base = (double)r.ns;
        print_result(csv, "ports", "load_restrictions", cases[c].name, r, ITERS * 8u, base);
    }
    free(buf);
}

/* =========================================================================
 * 4. Mid-end ROB/scheduler capacity cliff (memory sandwich)
 * ========================================================================= */
BENCH_NOINLINE static void rob_probe(int n, const void *p1, const void *p2)
{
    switch (n) {
#define ROB_CASE(N)                                                           \
    case N: __asm__ volatile(                                                 \
        "movq (%[p1]), %%rax\n\t"                                             \
        ".rept " #N "\n\t"                                                    \
        "addq $1, %%r8\n\t"                                                   \
        ".endr\n\t"                                                           \
        "movq (%[p2]), %%r9\n\t"                                              \
        "lfence\n\t"                                                          \
        : : [p1] "r"(p1), [p2] "r"(p2)                                        \
        : "rax", "r8", "r9", "cc", "memory"); break;
        ROB_CASE(0) ROB_CASE(32) ROB_CASE(64) ROB_CASE(128) ROB_CASE(176)
        ROB_CASE(192) ROB_CASE(208) ROB_CASE(224) ROB_CASE(240) ROB_CASE(256)
        ROB_CASE(288) ROB_CASE(320) ROB_CASE(352) ROB_CASE(384) ROB_CASE(448)
        ROB_CASE(512) ROB_CASE(768)
#undef ROB_CASE
        default: break;
    }
}

static int cmp_u64(const void *a, const void *b)
{
    uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b;
    return (x > y) - (x < y);
}

static void run_rob(FILE *csv)
{
    const size_t BUF = 96u << 20;
    uint8_t *buf = (uint8_t *)bench_alloc_aligned(4096, BUF);
    memset(buf, 1, BUF);
    const void *p1 = buf + 4096;
    const void *p2 = buf + (48u << 20) + 4096;
    const int NS[] = {0, 32, 64, 128, 176, 192, 208, 224, 240, 256, 288, 320, 352, 384, 448, 512, 768};
    const int SAMPLES = 401;
    uint64_t *samples = (uint64_t *)malloc((size_t)SAMPLES * sizeof(uint64_t));
    printf("\nMid-end capacity cliff: cold load - N independent adds - cold load\n");
    printf("  %-40s %9s %9s\n", "variant", "ns/sample", "tsc/sample");
    double base_ns = 0.0;
    for (size_t k = 0; k < sizeof(NS) / sizeof(NS[0]); ++k) {
        int n = NS[k];
        for (int s = 0; s < SAMPLES; ++s) {
            _mm_clflush((void *)p1);
            _mm_clflush((void *)p2);
            _mm_mfence();
            uint64_t t0 = bench_now_ns();
            uint64_t c0 = bench_rdtsc_start();
            rob_probe(n, p1, p2);
            uint64_t c1 = bench_rdtsc_end();
            uint64_t t1 = bench_now_ns();
            (void)c0;
            samples[s] = c1 - c0;
            (void)t0; (void)t1;
        }
        /* use ns scaled from TSC for table? measure ns separately on best sample */
        qsort(samples, (size_t)SAMPLES, sizeof(uint64_t), cmp_u64);
        Result r = {0}; r.tsc = samples[0]; r.ns = samples[0]; r.chk = 0;
        if (k == 0) base_ns = (double)r.ns;
        char name[64]; snprintf(name, sizeof(name), "sandwich N=%d adds", n);
        /* ns column here is actually TSC ticks; label separately below */
        if (csv)
            fprintf(csv, "rob,capacity_cliff,\"%s\",%.4f,%.4f,%.3f,0x0\n",
                    name, (double)samples[SAMPLES / 2], (double)samples[0],
                    base_ns / (double)samples[0]);
        printf("  %-40s min=%llu  med=%llu  (tsc; min/med)\n",
               name, (unsigned long long)samples[0],
               (unsigned long long)samples[SAMPLES / 2]);
        (void)r; (void)base_ns;
    }
    /* Also get wall ns for the two cliff sides without per-sample overhead. */
    printf("\n  Wall-time cross-check (clflush+loads inside loop, min/rep):\n");
    for (size_t k = 0; k < sizeof(NS) / sizeof(NS[0]); ++k) {
        if (NS[k] != 64 && NS[k] != 192 && NS[k] != 256 && NS[k] != 512) continue;
        uint64_t best = ~0ull;
        for (int rep = 0; rep < 200; ++rep) {
            _mm_clflush((void *)p1); _mm_clflush((void *)p2); _mm_mfence();
            uint64_t t0 = bench_now_ns();
            rob_probe(NS[k], p1, p2);
            uint64_t t1 = bench_now_ns();
            if (t1 - t0 < best) best = t1 - t0;
        }
        printf("  N=%3d: min %llu ns\n", NS[k], (unsigned long long)best);
    }
    free(samples); free(buf);
}

/* =========================================================================
 * 5. Branch/BTB pressure: N predictable taken branches in a hot loop
 * ========================================================================= */
BENCH_NOINLINE static uint32_t branch_probe(uint32_t outer, int nb)
{
    switch (nb) {
#define BR_CASE(N)                                                            \
    case N: __asm__ volatile(                                                 \
        "xorq %%rax, %%rax\n\t"                                               \
        "1:\n\t"                                                              \
        ".rept " #N "\n\t"                                                    \
        "testq %%rax, %%rax\n\t"                                              \
        "jz 2f\n\t"                                                           \
        "nop\n\t"                                                             \
        "nop\n\t"                                                             \
        "nop\n\t"                                                             \
        "2:\n\t"                                                              \
        ".endr\n\t"                                                           \
        "dec %[n]\n\t"                                                        \
        "jnz 1b\n\t"                                                          \
        : [n] "+r"(outer) : : "rax", "cc"); return outer;
        BR_CASE(1) BR_CASE(8) BR_CASE(16) BR_CASE(17) BR_CASE(32)
        BR_CASE(64) BR_CASE(128) BR_CASE(256) BR_CASE(512) BR_CASE(1024)
        BR_CASE(2048)
#undef BR_CASE
        default: return outer;
    }
}

static void run_branches(FILE *csv)
{
    const int NB[] = {1, 8, 16, 17, 32, 64, 128, 256, 512, 1024, 2048};
    printf("\nBranch/BTB: N predictable taken branches per outer iteration\n");
    printf("  %-40s %9s %9s\n", "variant", "ns/branch", "tsc/branch");
    double base = 0.0;
    for (size_t k = 0; k < sizeof(NB) / sizeof(NB[0]); ++k) {
        uint32_t outer = 20000000u / (uint32_t)NB[k];
        if (outer < 1000u) outer = 1000u;
        Result r = {0}; bool first = true;
        for (int rep = 0; rep < REPS; ++rep) {
            uint64_t t0 = bench_now_ns(), c0 = bench_rdtsc_start();
            uint32_t chk = branch_probe(outer, NB[k]);
            uint64_t t1 = bench_now_ns(), c1 = bench_rdtsc_end();
            res_take(&r, t1 - t0, c1 - c0, chk, first); first = false;
        }
        if (k == 0) base = (double)r.ns;
        char name[64]; snprintf(name, sizeof(name), "N=%d predictable taken branches", NB[k]);
        print_result(csv, "branches", "btb_pressure", name, r,
                     (size_t)outer * (size_t)NB[k], base);
    }
}

/* =========================================================================
 * 6. RAS: recursive call/return depth
 * ========================================================================= */
static volatile uint64_t g_ras_sink = 12345;
BENCH_NOINLINE static uint64_t ras_recurse(int depth, uint64_t x);
/* Call through a volatile function pointer so gcc cannot close-form the
 * recursion into arithmetic (which it otherwise does at -O3). */
static uint64_t (*volatile g_ras_recurse)(int, uint64_t) = ras_recurse;
BENCH_NOINLINE static uint64_t ras_recurse(int depth, uint64_t x)
{
    if (depth == 0) return x ^ g_ras_sink;
    uint64_t r = g_ras_recurse(depth - 1, x + 1u);
    return r + 1u;
}

static void run_ras(FILE *csv)
{
    const int DEPTHS[] = {4, 8, 16, 32, 64, 128, 256};
    printf("\nRAS: recursive call/return depth vs cost per level\n");
    printf("  %-40s %9s %9s\n", "variant", "ns/level", "tsc/level");
    double base = 0.0;
    for (size_t k = 0; k < sizeof(DEPTHS) / sizeof(DEPTHS[0]); ++k) {
        int depth = DEPTHS[k];
        uint32_t calls = 2000000u / (uint32_t)(depth + 1);
        if (calls < 1000u) calls = 1000u;
        Result r = {0}; bool first = true;
        for (int rep = 0; rep < REPS; ++rep) {
            uint64_t t0 = bench_now_ns(), c0 = bench_rdtsc_start();
            uint64_t acc = 0;
            for (uint32_t i = 0; i < calls; ++i)
                acc += ras_recurse(depth, (uint64_t)i);
            uint64_t t1 = bench_now_ns(), c1 = bench_rdtsc_end();
            res_take(&r, t1 - t0, c1 - c0, acc, first); first = false;
        }
        if (k == 0) base = (double)r.ns;
        char name[64]; snprintf(name, sizeof(name), "recursion depth %d", depth);
        print_result(csv, "ras", "call_stack_depth", name, r,
                     (size_t)calls * (size_t)(depth + 1), base);
    }
}

/* =========================================================================
 * 7. 2D power-of-two row pitch vs +64B padded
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

static void run_pitch(FILE *csv)
{
    const uint32_t ROWS = 256, COLS = 256;
    const uint32_t PITCH_A = 1024;       /* 4096 B row stride: same L1d set */
    const uint32_t PITCH_B = 1024 + 16;  /* +64 B pad: rotates sets */
    float *a = (float *)bench_alloc_aligned(64, (size_t)ROWS * PITCH_A * sizeof(float));
    float *b = (float *)bench_alloc_aligned(64, (size_t)ROWS * PITCH_B * sizeof(float));
    for (uint32_t r = 0; r < ROWS; ++r) {
        for (uint32_t c = 0; c < PITCH_A; ++c)
            a[(size_t)r * PITCH_A + c] = (float)((r + c) & 255u);
        for (uint32_t c = 0; c < PITCH_B; ++c)
            b[(size_t)r * PITCH_B + c] = (float)((r + c) & 255u);
    }
    const uint32_t SWEEPS = 20;
    printf("\n2D row pitch: vertical column sums, 256x256, 1MB working set\n");
    printf("  %-40s %9s %9s\n", "variant", "ns/load", "tsc/load");
    struct { const char *name; float *m; uint32_t pitch; } cases[] = {
        {"power-of-2 pitch 1024 floats (4096B)", a, PITCH_A},
        {"padded pitch 1024+16 floats (+64B)", b, PITCH_B},
    };
    double base = 0.0;
    for (int c = 0; c < 2; ++c) {
        Result r = {0}; bool first = true;
        for (int rep = 0; rep < REPS; ++rep) {
            uint64_t t0 = bench_now_ns(), c0 = bench_rdtsc_start();
            uint64_t chk = column_sum(cases[c].m, ROWS, COLS, cases[c].pitch, SWEEPS);
            uint64_t t1 = bench_now_ns(), c1 = bench_rdtsc_end();
            res_take(&r, t1 - t0, c1 - c0, chk, first); first = false;
        }
        if (c == 0) base = (double)r.ns;
        print_result(csv, "pitch", "2d_set_conflict", cases[c].name, r,
                     (size_t)SWEEPS * ROWS * COLS, base);
    }
    free(a); free(b);
}

/* =========================================================================
 * 8. Large write-only buffer: normal stores vs non-temporal streaming
 * ========================================================================= */
BENCH_NOINLINE static void fill_normal(float *dst, size_t nfloats)
{
    __m256 v = _mm256_set1_ps(1.25f);
    for (size_t i = 0; i < nfloats; i += 8)
        _mm256_store_ps(dst + i, v);
}
BENCH_NOINLINE static void fill_stream(float *dst, size_t nfloats)
{
    __m256 v = _mm256_set1_ps(1.25f);
    for (size_t i = 0; i < nfloats; i += 8)
        _mm256_stream_ps(dst + i, v);
    _mm_sfence();
}

static void run_write_stream(FILE *csv)
{
    const size_t NBYTES = 64u << 20;
    float *dst = (float *)bench_alloc_aligned(64, NBYTES);
    size_t nfloats = NBYTES / sizeof(float);
    printf("\nLarge write-only buffer (64 MB > 8 MB L3): normal vs streaming stores\n");
    printf("  %-40s %9s %9s\n", "variant", "ns/byte", "tsc/byte");
    struct { const char *name; void (*fn)(float *, size_t); } cases[] = {
        {"normal _mm256_store_ps", fill_normal},
        {"non-temporal _mm256_stream_ps", fill_stream},
    };
    double base = 0.0;
    for (int c = 0; c < 2; ++c) {
        Result r = {0}; bool first = true;
        for (int rep = 0; rep < REPS; ++rep) {
            uint64_t t0 = bench_now_ns(), c0 = bench_rdtsc_start();
            cases[c].fn(dst, nfloats);
            uint64_t t1 = bench_now_ns(), c1 = bench_rdtsc_end();
            uint64_t chk = (uint64_t)(dst[0] * 1000.0f) ^ (uint64_t)(dst[nfloats - 1] * 1000.0f);
            res_take(&r, t1 - t0, c1 - c0, chk, first); first = false;
        }
        if (c == 0) base = (double)r.ns;
        print_result(csv, "write_stream", "large_write", cases[c].name, r, NBYTES, base);
    }
    free(dst);
}

/* =========================================================================
 * 9. Software prefetch on a linear copy stream
 * ========================================================================= */
#define COPY_KERNEL(tag, PREFETCH_LINE)                                       \
BENCH_NOINLINE static void copy_##tag(uint8_t *dst, const uint8_t *src,       \
                                       size_t bytes)                          \
{                                                                             \
    for (size_t i = 0; i < bytes; i += 64) {                                  \
        if (PREFETCH_LINE) {                                                  \
            _mm_prefetch((const char *)(src + i + 16 * 64), _MM_HINT_T0);     \
        }                                                                     \
        __m256i a0 = _mm256_load_si256((const __m256i *)(src + i + 0));      \
        __m256i a1 = _mm256_load_si256((const __m256i *)(src + i + 32));     \
        _mm256_store_si256((__m256i *)(dst + i + 0), a0);                    \
        _mm256_store_si256((__m256i *)(dst + i + 32), a1);                   \
    }                                                                         \
}
COPY_KERNEL(nopf, 0)
COPY_KERNEL(pf16, 1)

static void run_copy_prefetch(FILE *csv)
{
    const size_t NBYTES = 32u << 20;
    uint8_t *src = (uint8_t *)bench_alloc_aligned(64, NBYTES);
    uint8_t *dst = (uint8_t *)bench_alloc_aligned(64, NBYTES);
    for (size_t i = 0; i < NBYTES; ++i) src[i] = (uint8_t)(i * 31u + 7u);
    memset(dst, 0, NBYTES);
    printf("\nLinear copy (32 MB), software prefetch 16 lines ahead vs none\n");
    printf("  %-40s %9s %9s\n", "variant", "ns/byte", "tsc/byte");
    struct { const char *name; void (*fn)(uint8_t *, const uint8_t *, size_t); } cases[] = {
        {"no software prefetch", copy_nopf},
        {"_mm_prefetch src + 16 lines", copy_pf16},
    };
    double base = 0.0;
    for (int c = 0; c < 2; ++c) {
        Result r = {0}; bool first = true;
        for (int rep = 0; rep < REPS; ++rep) {
            memset(dst, 0, NBYTES);
            uint64_t t0 = bench_now_ns(), c0 = bench_rdtsc_start();
            cases[c].fn(dst, src, NBYTES);
            uint64_t t1 = bench_now_ns(), c1 = bench_rdtsc_end();
            uint64_t chk = (uint64_t)dst[0] ^ ((uint64_t)dst[NBYTES / 2] << 8)
                         ^ ((uint64_t)dst[NBYTES - 1] << 16);
            res_take(&r, t1 - t0, c1 - c0, chk, first); first = false;
        }
        if (c == 0) base = (double)r.ns;
        print_result(csv, "copy_prefetch", "linear_stream", cases[c].name, r, NBYTES, base);
    }
    free(src); free(dst);
}

/* =========================================================================
 * 10. Dependent linked-list vs independent array traversal (same L1 set)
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

BENCH_NOINLINE static uint64_t sum_array(const uint64_t *a, uint32_t n,
                                          uint32_t traversals)
{
    uint64_t acc = 0;
    for (uint32_t t = 0; t < traversals; ++t) {
        uint64_t a0 = 0, a1 = 0, a2 = 0, a3 = 0;
        uint32_t i = 0;
        for (; i + 4u <= n; i += 4u) {
            a0 += a[i + 0]; a1 += a[i + 1]; a2 += a[i + 2]; a3 += a[i + 3];
        }
        acc += a0 + a1 + a2 + a3;
        __asm__ volatile("" : "+r"(acc));
    }
    return acc;
}

__attribute__((optimize("no-tree-vectorize")))
BENCH_NOINLINE static uint64_t sum_array_scalar(const uint64_t *a, uint32_t n,
                                                uint32_t traversals)
{
    uint64_t acc = 0;
    for (uint32_t t = 0; t < traversals; ++t) {
        uint64_t a0 = 0, a1 = 0, a2 = 0, a3 = 0;
        uint32_t i = 0;
        for (; i + 4u <= n; i += 4u) {
            a0 += a[i + 0]; a1 += a[i + 1]; a2 += a[i + 2]; a3 += a[i + 3];
            __asm__ volatile("" : "+r"(a0), "+r"(a1), "+r"(a2), "+r"(a3));
        }
        acc += a0 + a1 + a2 + a3;
        __asm__ volatile("" : "+r"(acc));
    }
    return acc;
}

static void run_list_vs_array(FILE *csv)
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
    printf("  %-40s %9s %9s\n", "variant", "ns/elem", "tsc/elem");
    struct { const char *name; uint64_t chk; } dummy;
    (void)dummy;
    Result rl = {0}, ra = {0}, rs = {0};
    for (int rep = 0; rep < REPS; ++rep) {
        uint64_t t0 = bench_now_ns(), c0 = bench_rdtsc_start();
        uint64_t cl = sum_list(nodes, TRAV);
        uint64_t t1 = bench_now_ns(), c1 = bench_rdtsc_end();
        res_take(&rl, t1 - t0, c1 - c0, cl, rep == 0);
        t0 = bench_now_ns(); c0 = bench_rdtsc_start();
        uint64_t ca = sum_array(vals, N, TRAV);
        t1 = bench_now_ns(); c1 = bench_rdtsc_end();
        res_take(&ra, t1 - t0, c1 - c0, ca, rep == 0);
        t0 = bench_now_ns(); c0 = bench_rdtsc_start();
        uint64_t cs = sum_array_scalar(vals, N, TRAV);
        t1 = bench_now_ns(); c1 = bench_rdtsc_end();
        res_take(&rs, t1 - t0, c1 - c0, cs, rep == 0);
    }
    print_result(csv, "list_array", "l1_dependency", "linked list ptr chase", rl,
                 (size_t)TRAV * N, 0.0);
    print_result(csv, "list_array", "l1_dependency", "independent array (4 accum, AVX2)", ra,
                 (size_t)TRAV * N, (double)rl.ns);
    print_result(csv, "list_array", "l1_dependency", "independent array (4 accum, scalar)", rs,
                 (size_t)TRAV * N, (double)rl.ns);
    free(nodes); free(vals);
}

/* =========================================================================
 * 11. Irregular indirect gather: software prefetch distances
 * ========================================================================= */
#define GATHER_KERNEL(DIST)                                                   \
BENCH_NOINLINE static uint64_t gather_##DIST(const uint32_t *data,             \
                                              const uint32_t *idx, uint32_t n)\
{                                                                             \
    uint64_t sum = 0;                                                         \
    uint32_t i = 0;                                                           \
    if (DIST > 0) {                                                           \
        uint32_t lim = (n > (uint32_t)DIST) ? n - (uint32_t)DIST : 0u;        \
        for (; i < lim; ++i) {                                                \
            _mm_prefetch((const char *)&data[idx[i + (DIST)]], _MM_HINT_T0);  \
            sum += data[idx[i]];                                              \
        }                                                                     \
    }                                                                         \
    for (; i < n; ++i) sum += data[idx[i]];                                   \
    return sum;                                                               \
}
GATHER_KERNEL(0)
GATHER_KERNEL(8)
GATHER_KERNEL(16)
GATHER_KERNEL(32)
GATHER_KERNEL(64)

static void run_gather(FILE *csv)
{
    const uint32_t NDATA = 1u << 22; /* 4M u32 = 16 MB */
    const uint32_t NIDX = 1u << 20;  /* 1M indices = 4 MB */
    uint32_t *data = (uint32_t *)bench_alloc_aligned(64, (size_t)NDATA * sizeof(uint32_t));
    uint32_t *idx = (uint32_t *)bench_alloc_aligned(64, (size_t)NIDX * sizeof(uint32_t));
    for (uint32_t i = 0; i < NDATA; ++i) data[i] = i * 2654435761u + 1u;
    uint64_t seed = 0x123456789abcdefull;
    for (uint32_t i = 0; i < NIDX; ++i)
        idx[i] = (uint32_t)(splitmix64(&seed) % NDATA);
    printf("\nIrregular indirect gather (16 MB data, 1M random indices)\n");
    printf("  %-40s %9s %9s\n", "variant", "ns/op", "tsc/op");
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
            uint64_t t0 = bench_now_ns(), c0 = bench_rdtsc_start();
            uint64_t chk = cases[c].fn(data, idx, NIDX);
            uint64_t t1 = bench_now_ns(), c1 = bench_rdtsc_end();
            res_take(&r, t1 - t0, c1 - c0, chk, first); first = false;
        }
        if (c == 0) base = (double)r.ns;
        print_result(csv, "gather", "indirect_prefetch", cases[c].name, r, NIDX, base);
    }
    free(data); free(idx);
}

/* =========================================================================
 * 12. Hugepages: random access over 32 MB, 4K vs MADV_HUGEPAGE 2MB pages
 * ========================================================================= */
static void run_hugepages(FILE *csv)
{
    const size_t BYTES = 32u << 20;
    const size_t PAGES = BYTES / 4096u;
    uint32_t *order = (uint32_t *)malloc(PAGES * sizeof(uint32_t));
    for (size_t i = 0; i < PAGES; ++i) order[i] = (uint32_t)i;
    uint64_t seed = 0x987654321abcdefull;
    for (size_t i = PAGES - 1; i > 0; --i) {
        size_t j = (size_t)(splitmix64(&seed) % (i + 1));
        uint32_t tmp = order[i]; order[i] = order[j]; order[j] = tmp;
    }
    printf("\nHugepages: 32 MB random page walk (8192 4K pages / 16 2M pages)\n");
    printf("  %-40s %9s %9s\n", "variant", "ns/hop", "tsc/hop");
    Result r[2] = {{0},{0}};
    for (int mode = 0; mode < 2; ++mode) {
        uint8_t *mem = (uint8_t *)mmap(NULL, BYTES, PROT_READ | PROT_WRITE,
                                       MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (mem == MAP_FAILED) { perror("mmap"); free(order); return; }
        int adv = madvise(mem, BYTES, mode == 0 ? MADV_NOHUGEPAGE : MADV_HUGEPAGE);
        if (adv != 0) perror("madvise");
        /* One cache line per 4 KiB page, linked in a random permutation and
         * placed at a rotating line offset so the 512 KiB of lines spread
         * across all 1024 L2 sets (L2 is 20-way, 1280 KiB, 64 B lines) instead
         * of colliding on the 4 KiB stride.  The dependent pointer chase then
         * isolates page-walk latency: 8192 4 KiB pages vs 16 2 MiB pages. */
        for (size_t i = 0; i < PAGES; ++i) {
            size_t cur = order[i];
            size_t nxt = order[(i + 1u) % PAGES];
            size_t ro = ((cur >> 5) & 63u) * 64u;
            size_t rn = ((nxt >> 5) & 63u) * 64u;
            *(uint32_t *)(mem + cur * 4096u + ro) = (uint32_t)(nxt * 4096u + rn);
        }
        const uint32_t HOPS = 500000;
        for (int rep = 0; rep < REPS; ++rep) {
            uint64_t t0 = bench_now_ns(), c0 = bench_rdtsc_start();
            uint32_t off = (uint32_t)(order[0] * 4096u
                                      + ((order[0] >> 5) & 63u) * 64u);
            uint64_t chk = 0;
            for (uint32_t h = 0; h < HOPS; ++h) {
                chk += off;
                off = *(const uint32_t *)(mem + off);
            }
            chk ^= off;
            uint64_t t1 = bench_now_ns(), c1 = bench_rdtsc_end();
            res_take(&r[mode], t1 - t0, c1 - c0, chk, rep == 0);
        }
        munmap(mem, BYTES);
    }
    print_result(csv, "hugepages", "random_page_walk", "MADV_NOHUGEPAGE (4K pages)", r[0],
                 500000, 0.0);
    print_result(csv, "hugepages", "random_page_walk", "MADV_HUGEPAGE (2M pages)", r[1],
                 500000, (double)r[0].ns);
    free(order);
}

int main(void)
{
    FILE *csv = fopen("results_microarch.csv", "w");
    if (csv) fprintf(csv, "suite,case,variant,ns_per_op,tsc_per_op,speedup,checksum\n");
    printf("Microarchitecture proofs (mu_lib) — pin to one core, e.g. taskset -c 0\n");
    run_stlf(csv);
    run_bypass(csv);
    run_ports(csv);
    run_rob(csv);
    run_branches(csv);
    run_ras(csv);
    run_pitch(csv);
    run_write_stream(csv);
    run_copy_prefetch(csv);
    run_list_vs_array(csv);
    run_gather(csv);
    run_hugepages(csv);
    if (csv) fclose(csv);
    return 0;
}
