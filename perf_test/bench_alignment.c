/* bench_alignment.c -- data-alignment and code-alignment A/B.
 *
 * Two independent questions, measured with the same harness:
 *
 *   data: a 32-byte AVX load at byte offsets 0/4/16/32/48 inside a 64-byte
 *         line, plus one at 4072 that crosses a 4 KiB page. A split load is
 *         two cache-line (or page) accesses for one instruction.
 *
 *   code: the same dependency chain emitted after 0..56 bytes of NOP padding,
 *         plus a control loop with no padding. gcc 16 emits `.p2align 5`
 *         before the loop even with `-falign-loops=1` (verified in objdump),
 *         so the padding shifts the surrounding layout, not the loop start.
 *         Treat this as a code-layout A/B: the spread is I-cache/DSB
 *         sensitivity, and a flat result means layout does not matter here.
 *
 * The loop body is long enough (4 chains x 1024 FMAs) that the NOP padding
 * itself is under 0.5% of the call.
 *
 * Build and run:
 *   make -C perf_test align-bench
 */
#include "mu_macros.h"

#include <stdio.h>

#include "mu_bench.h"

#include <immintrin.h>

#define ALIGN_BYTES  (1u << 20)
#define ALIGN_FLOATS (ALIGN_BYTES / 4u)

static float g_buf[ALIGN_FLOATS] MU_ALIGN(64);

static void init_buf(void) __attribute__((constructor));
static void init_buf(void)
{
    size_t i;

    for (i = 0u; i < ALIGN_FLOATS; ++i)
        g_buf[i] = (float)(i & 1023u) * 0.001f;
}

/* One call = 128 passes over a 16 KiB window: L1-resident, so a split load
 * costs an extra access instead of hiding behind DRAM latency. The per-pass
 * barrier stops gcc from hoisting the identical pass out of the loop (the sum
 * is linear, so without it one pass would be enough).
 *
 * Every data case is a separate noinline function and the reference build
 * lands all six loops at the same offset (mod 64), so loop-start alignment
 * cannot explain a difference between cases. Verify with objdump if the
 * compiler changes. */
#define DATA_PASSES 128u
#define DATA_WINDOW 4096u   /* floats, 16 KiB */

#define DATA_FN(tag, off_floats)                                               \
    static MU_NOINLINE __attribute__((optimize("align-loops=64")))             \
    float data_scan_##tag(void)                                                \
    {                                                                          \
        uint32_t pass;                                                         \
        size_t   i;                                                            \
        __m256   a0, a1, a2, a3, a4, a5, a6, a7;                               \
        const size_t n = (DATA_WINDOW - (off_floats) - 64u) & ~(size_t)63u;    \
        float    last = 0.0f;                                                  \
        a0 = a1 = a2 = a3 = a4 = a5 = a6 = a7 = _mm256_setzero_ps();           \
        for (pass = 0u; pass < DATA_PASSES; ++pass)                            \
        {                                                                      \
            for (i = 0u; i < n; i += 64u)                                      \
            {                                                                  \
                const float *p = g_buf + (off_floats) + i;                     \
                a0 = _mm256_add_ps(a0, _mm256_loadu_ps(p +  0));               \
                a1 = _mm256_add_ps(a1, _mm256_loadu_ps(p +  8));               \
                a2 = _mm256_add_ps(a2, _mm256_loadu_ps(p + 16));               \
                a3 = _mm256_add_ps(a3, _mm256_loadu_ps(p + 24));               \
                a4 = _mm256_add_ps(a4, _mm256_loadu_ps(p + 32));               \
                a5 = _mm256_add_ps(a5, _mm256_loadu_ps(p + 40));               \
                a6 = _mm256_add_ps(a6, _mm256_loadu_ps(p + 48));               \
                a7 = _mm256_add_ps(a7, _mm256_loadu_ps(p + 56));               \
            }                                                                  \
            {                                                                  \
                float out[8];                                                  \
                _mm256_storeu_ps(out, _mm256_add_ps(                           \
                    _mm256_add_ps(_mm256_add_ps(a0, a1),                       \
                                  _mm256_add_ps(a2, a3)),                      \
                    _mm256_add_ps(_mm256_add_ps(a4, a5),                       \
                                  _mm256_add_ps(a6, a7))));                    \
                MU_BENCH_DO_NOT_OPTIMIZE(out[0]);                              \
                last += out[0];                                                \
            }                                                                  \
        }                                                                      \
        return last;                                                           \
    }

#define DATA_CASE(tag)                                                         \
    MU_BENCH(align, load_##tag)                                                \
    {                                                                          \
        uint32_t it;                                                           \
        float    acc = 0.0f;                                                   \
        MU_BENCH_ITERATE(it) { acc += data_scan_##tag(); }                     \
        MU_BENCH_DO_NOT_OPTIMIZE(acc);                                         \
    }

DATA_FN(off0,   0)      /* 64-byte aligned start          */
DATA_FN(off4,   1)      /* 4-byte offset                  */
DATA_FN(off16,  4)      /* 16-byte offset                 */
DATA_FN(off32,  8)      /* 32-byte offset, still one line */
DATA_FN(off48, 12)      /* 48-byte offset: every load crosses 64 B */
DATA_FN(off4072, 1018)  /* starts at page - 24: ~1 load / 128 crosses */

DATA_CASE(off0)
DATA_CASE(off4)
DATA_CASE(off16)
DATA_CASE(off32)
DATA_CASE(off48)
DATA_CASE(off4072)

/* ---- code layout ------------------------------------------------------- */

static volatile float g_code_seed = 0.5f;

/* No align-loops attribute: gcc ignores it here (see the file comment), so the
 * padding is what varies. The NOPs execute once per call; the 4x1024 chain is
 * long enough that they stay under 0.5% of the measurement. */
#define CODE_FN(tag, nops)                                                     \
    static MU_NOINLINE float code_pad_##tag(float seed)                        \
    {                                                                          \
        float    a = seed, b = seed + 0.1f, c = seed + 0.2f, d = seed + 0.3f;  \
        uint32_t i;                                                            \
        __asm__ __volatile__(".rept " #nops "; nop; .endr");                   \
        for (i = 0u; i < 1024u; ++i)                                           \
        {                                                                      \
            a = a * 1.0000001f + 0.1f;                                         \
            b = b * 1.0000001f + 0.2f;                                         \
            c = c * 1.0000001f + 0.3f;                                         \
            d = d * 1.0000001f + 0.4f;                                         \
        }                                                                      \
        return a + b + c + d;                                                  \
    }

/* gcc's default loop alignment, no padding: the control. */
static MU_NOINLINE float code_default(float seed)
{
    float    a = seed, b = seed + 0.1f, c = seed + 0.2f, d = seed + 0.3f;
    uint32_t i;

    for (i = 0u; i < 1024u; ++i)
    {
        a = a * 1.0000001f + 0.1f;
        b = b * 1.0000001f + 0.2f;
        c = c * 1.0000001f + 0.3f;
        d = d * 1.0000001f + 0.4f;
    }
    return a + b + c + d;
}

#define CODE_CASE(tag)                                                         \
    MU_BENCH(code, tag)                                                       \
    {                                                                          \
        uint32_t it;                                                           \
        float    acc = 0.0f;                                                   \
        MU_BENCH_ITERATE(it) { acc += code_pad_##tag(g_code_seed); }           \
        MU_BENCH_DO_NOT_OPTIMIZE(acc);                                         \
    }

CODE_FN(pad0,  0)
CODE_FN(pad8,  8)
CODE_FN(pad16, 16)
CODE_FN(pad24, 24)
CODE_FN(pad32, 32)
CODE_FN(pad40, 40)
CODE_FN(pad48, 48)
CODE_FN(pad56, 56)

CODE_CASE(pad0)
CODE_CASE(pad8)
CODE_CASE(pad16)
CODE_CASE(pad24)
CODE_CASE(pad32)
CODE_CASE(pad40)
CODE_CASE(pad48)
CODE_CASE(pad56)

MU_BENCH(code, default_alignment)
{
    uint32_t it;
    float    acc = 0.0f;

    MU_BENCH_ITERATE(it) { acc += code_default(g_code_seed); }
    MU_BENCH_DO_NOT_OPTIMIZE(acc);
}

MU_BENCH_MAIN()
