/* bench.c — data-dependent branch: branchy stream compaction vs branchless.
 *
 * Rule under test (AGENTS.md): "No data-dependent branches in hot loops."
 * The benchmark is deliberately scalar (-fno-tree-vectorize) so the branch
 * predictor is what is being measured; default -O3 -march=native can turn the
 * loop into masked/compress stores and eliminate the branch entirely.
 *
 * Build:
 *   cc -std=c11 -O2 -fno-tree-vectorize -march=native -Wall -Wextra -Werror \
 *      -o bench bench.c
 * Run:
 *   taskset -c 0 ./bench [N] [reps]
 *
 * compact_if:      for each byte, if (x >= 128) out[count++] = x;
 * compact_bl:      always writes out[count] = x; count += (x >= 128);
 *                  (valid output prefix [0,count) is identical; the slot at
 *                   out[count] may hold junk after the loop)
 */
#define _GNU_SOURCE
#include <sched.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define REPS_DEFAULT 101
#define NOINLINE __attribute__((noinline))

static uint8_t *g_in;
static uint8_t *g_out;
static uint8_t *g_check;
static volatile size_t g_sink;

static double now_s(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC_RAW, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

NOINLINE size_t compact_if(const uint8_t *restrict in, size_t n, uint8_t *restrict out) {
    size_t count = 0;
    for (size_t i = 0; i < n; i++) {
        uint8_t x = in[i];
        if (x >= 128) out[count++] = x;
    }
    return count;
}

NOINLINE size_t compact_bl(const uint8_t *restrict in, size_t n, uint8_t *restrict out) {
    size_t count = 0;
    for (size_t i = 0; i < n; i++) {
        uint8_t x = in[i];
        out[count] = x;
        count += (size_t)(x >= 128);
    }
    return count;
}

static int cmp_double(const void *a, const void *b) {
    double x = *(const double *)a, y = *(const double *)b;
    return (x > y) - (x < y);
}

static void verify(const char *pattern, size_t n) {
    size_t c_if = compact_if(g_in, n, g_out);
    size_t c_bl = compact_bl(g_in, n, g_check);
    if (c_if != c_bl || memcmp(g_out, g_check, c_if) != 0) {
        fprintf(stderr, "MISMATCH %s: %zu vs %zu\n", pattern, c_if, c_bl);
        exit(1);
    }
    g_sink += c_if;
}

static void bench(const char *pattern, const char *name,
                  size_t (*fn)(const uint8_t *, size_t, uint8_t *),
                  size_t n, int reps) {
    for (int w = 0; w < 3; w++) g_sink += fn(g_in, n, g_out);
    double *t = (double *)malloc((size_t)reps * sizeof(double));
    if (!t) exit(1);
    size_t count = 0;
    for (int r = 0; r < reps; r++) {
        double t0 = now_s();
        count = fn(g_in, n, g_out);
        double t1 = now_s();
        t[r] = (t1 - t0) * 1e9 / (double)n;
    }
    g_sink += count;
    qsort(t, (size_t)reps, sizeof(double), cmp_double);
    printf("  %-12s %-11s median %7.3f  p95 %7.3f  min %7.3f ns/byte  (count=%zu)\n",
           pattern, name, t[reps / 2], t[(int)((double)(reps - 1) * 0.95)], t[0], count);
    free(t);
}

static uint32_t g_rng = 123456789u;
static uint32_t xorshift32(void) {
    g_rng ^= g_rng << 13;
    g_rng ^= g_rng >> 17;
    g_rng ^= g_rng << 5;
    return g_rng;
}

int main(int argc, char **argv) {
    size_t n = (argc > 1) ? strtoull(argv[1], NULL, 0) : (1u << 20);
    int reps = (argc > 2) ? atoi(argv[2]) : REPS_DEFAULT;

    cpu_set_t set;
    CPU_ZERO(&set);
    CPU_SET(0, &set);
    sched_setaffinity(0, sizeof(set), &set);

    g_in = (uint8_t *)aligned_alloc(64, (n + 63u) & ~(size_t)63u);
    g_out = (uint8_t *)aligned_alloc(64, (n + 63u) & ~(size_t)63u);
    g_check = (uint8_t *)aligned_alloc(64, (n + 63u) & ~(size_t)63u);
    if (!g_in || !g_out || !g_check) return 1;

    printf("N=%zu bytes  reps=%d  scalar (-fno-tree-vectorize)\n", n, reps);

    for (size_t i = 0; i < n; i++) g_in[i] = (uint8_t)(xorshift32() >> 24);
    verify("random50", n);
    printf("\n-- data-dependent branch (stream compaction) --\n");
    bench("random50", "branchy", compact_if, n, reps);
    bench("random50", "branchless", compact_bl, n, reps);

    for (size_t i = 0; i < n; i++) g_in[i] = ((i / 4096u) & 1u) ? 200u : 50u;
    verify("blocks4k", n);
    bench("blocks4k", "branchy", compact_if, n, reps);
    bench("blocks4k", "branchless", compact_bl, n, reps);

    memset(g_in, 200, n);
    verify("all_true", n);
    bench("all_true", "branchy", compact_if, n, reps);
    bench("all_true", "branchless", compact_bl, n, reps);

    memset(g_in, 50, n);
    verify("all_false", n);
    bench("all_false", "branchy", compact_if, n, reps);
    bench("all_false", "branchless", compact_bl, n, reps);

    for (size_t i = 0; i < n; i++) g_in[i] = ((xorshift32() % 100u) == 0u) ? 200u : 50u;
    verify("rare1pct", n);
    bench("rare1pct", "branchy", compact_if, n, reps);
    bench("rare1pct", "branchless", compact_bl, n, reps);

    free(g_in);
    free(g_out);
    free(g_check);
    return 0;
}
