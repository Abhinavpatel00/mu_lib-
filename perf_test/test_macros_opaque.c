/* test_macros_opaque.c -- gate for MU_OPAQUE and MU_SINK.
 *
 * The failure mode this file exists for is silent: without a barrier gcc
 * deletes the work, the loop runs empty, and the timing looks excellent. So
 * the gate has two halves:
 *
 *   1. semantics: the macros evaluate their operand once, leave the value
 *      unchanged, and accept const-qualified values, pointers and structs;
 *   2. codegen: after building with -O3 -flto, the Makefile greps the symbol
 *      for the keep-alive kernel and fails if the FP work disappeared.
 *
 * The timing assertion catches the same failure at runtime: a 64-step
 * dependent chain cannot cost less than a few nanoseconds if it still runs.
 *
 * Build: make -C perf_test opaque-test
 */
#include "mu_macros.h"

#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <time.h>

static int g_checks;
static int g_fails;

static void check(int cond, const char *what)
{
    ++g_checks;
    if (!cond)
    {
        ++g_fails;
        printf("  FAIL %s\n", what);
    }
}

static int   g_calls;
static float bump(float x)
{
    ++g_calls;
    return x + 1.0f;
}

/* External linkage + noinline so the objdump gate can find this exact symbol
 * even under LTO. Eight independent chains: the compiler cannot fold the
 * recurrence, and the trip count is not so large that the call disappears. */
MU_NOINLINE float mu_test_keep_alive(float seed)
{
    float    a = seed,        b = seed + 1.0f, c = seed + 2.0f, d = seed + 3.0f;
    float    e = seed + 4.0f, f = seed + 5.0f, g = seed + 6.0f, h = seed + 7.0f;
    uint32_t i;

    for (i = 0u; i < 64u; ++i)
    {
        a = a * 1.0000001f + 0.1f;
        b = b * 1.0000001f + 0.2f;
        c = c * 1.0000001f + 0.3f;
        d = d * 1.0000001f + 0.4f;
        e = e * 1.0000001f + 0.5f;
        f = f * 1.0000001f + 0.6f;
        g = g * 1.0000001f + 0.7f;
        h = h * 1.0000001f + 0.8f;
    }

    {
        const float sum = a + b + c + d + e + f + g + h;

        MU_SINK(sum);
        return sum;
    }
}

static double now_ns(void)
{
    struct timespec ts;

    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1e9 + (double)ts.tv_nsec;
}

static volatile float g_seed = 1.25f;

static double time_per_call(uint32_t calls)
{
    float    acc = 0.0f;
    uint32_t i;
    double   t0, t1;

    t0 = now_ns();
    for (i = 0u; i < calls; ++i)
        acc += mu_test_keep_alive(g_seed + (float)i * 1e-6f);
    MU_OPAQUE(acc);
    t1 = now_ns();
    return (t1 - t0) / (double)calls;
}

int main(void)
{
    printf("MU_OPAQUE / MU_SINK gate\n");
    printf("----------------------------------------------------------\n");

    /* Semantics: the value is unchanged and the operand is evaluated once. */
    {
        volatile float v = 3.5f;
        const int      ci = 7;
        double         d = -2.25;
        int            target = 9;
        void          *p = &target;
        struct pair { int a; float b; } s = { 4, 5.5f };

        MU_OPAQUE(v);
        check(v == 3.5f, "opaque: float unchanged");

        MU_SINK(v);
        check(v == 3.5f, "sink: float unchanged");

        MU_SINK(ci);
        check(ci == 7, "sink: accepts a const-qualified scalar");

        MU_SINK(d);
        check(d == -2.25, "sink: double unchanged");

        MU_SINK(p);
        check(p == &target, "sink: pointer unchanged");

        MU_SINK(s);
        check(s.a == 4 && s.b == 5.5f, "sink: struct unchanged");
    }

    g_calls = 0;
    MU_OPAQUE(bump(1.0f));
    check(g_calls == 1, "opaque: operand evaluated exactly once");

    g_calls = 0;
    MU_SINK(bump(2.0f));
    check(g_calls == 1, "sink: operand evaluated exactly once");

    /* The work must still run. On this machine a 64-step dependent chain is
     * tens of nanoseconds; an eliminated loop is sub-nanosecond. */
    {
        const double ns = time_per_call(20000u);
        const float  r  = mu_test_keep_alive(1.0f);

        printf("  keep-alive kernel: %.2f ns/call, result %.6f\n", ns, (double)r);
        check(ns > 5.0, "codegen: barrier kept the dependent work");
        check(r > 0.0f, "codegen: kernel produced its result");
    }

    printf("----------------------------------------------------------\n");
    printf("%s: %d checks, %d failures\n", g_fails ? "FAILED" : "PASSED", g_checks, g_fails);
    return g_fails ? 1 : 0;
}
