#include "mu_scratch.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

/* Simulated helper that builds an output array in `out_scope` while using a
 * conflict-free scratch scope for intermediate sorting/filtering. */
static uint32_t* build_filtered_prefix(mu_scratch_pool* pool,
                                       mu_scratch_scope* out_scope,
                                       const uint32_t* input,
                                       uint32_t count,
                                       uint32_t threshold,
                                       uint32_t* out_count)
{
    mu_scratch_scope tmp = mu_scratch_begin(pool, out_scope->arena);
    assert(tmp.arena != NULL);
    assert(tmp.arena != out_scope->arena);

    uint32_t* buf = (uint32_t*)mu_scratch_alloc(&tmp, count * (uint32_t)sizeof(uint32_t), 16u);
    assert(buf != NULL);

    uint32_t n = 0u;
    for (uint32_t i = 0u; i < count; ++i)
    {
        if (input[i] >= threshold)
            buf[n++] = input[i];
    }

    uint32_t* result = (uint32_t*)mu_scratch_alloc(out_scope, n * (uint32_t)sizeof(uint32_t), 16u);
    assert(result != NULL);
    memcpy(result, buf, n * sizeof(uint32_t));
    *out_count = n;

    mu_scratch_end(&tmp);
    return result;
}

static void test_conflict_free_and_nesting(void)
{
    static uint8_t backing[8192];
    mu_scratch_pool pool;
    assert(mu_scratch_pool_init(&pool, backing, sizeof(backing)));

    /* No conflict -> picks arena 0 */
    mu_scratch_scope s0 = mu_scratch_begin(&pool, NULL);
    assert(s0.arena == &pool.arenas[0]);
    void* p0 = mu_scratch_alloc(&s0, 128u, 64u);
    assert(p0 != NULL && (((uintptr_t)p0 & 63u) == 0u));
    uint32_t used_before = s0.arena->used;

    /* Conflict with arena 0 -> must pick arena 1 */
    mu_scratch_scope s1 = mu_scratch_begin(&pool, s0.arena);
    assert(s1.arena == &pool.arenas[1]);
    void* p1 = mu_scratch_alloc(&s1, 256u, 16u);
    assert(p1 != NULL);

    /* Nested scope on same pool conflicting with s1 -> picks arena 0 and rewinds cleanly */
    mu_scratch_scope s0_nested = mu_scratch_begin(&pool, s1.arena);
    assert(s0_nested.arena == &pool.arenas[0]);
    assert(s0_nested.saved_used == used_before);
    void* p0_n = mu_scratch_alloc(&s0_nested, 512u, 16u);
    assert(p0_n != NULL);
    mu_scratch_end(&s0_nested);
    assert(s0.arena->used == used_before);

    mu_scratch_end(&s1);
    assert(pool.arenas[1].used == 0u);

    mu_scratch_end(&s0);
    assert(pool.arenas[0].used == 0u);
}

static void test_pipeline_use_case(void)
{
    static uint8_t backing[4096];
    mu_scratch_pool pool;
    assert(mu_scratch_pool_init(&pool, backing, sizeof(backing)));

    mu_scratch_scope out = mu_scratch_begin(&pool, NULL);
    const uint32_t data[6] = { 3u, 10u, 2u, 25u, 7u, 15u };
    uint32_t n = 0u;
    uint32_t* res = build_filtered_prefix(&pool, &out, data, 6u, 10u, &n);
    assert(n == 3u);
    assert(res[0] == 10u && res[1] == 25u && res[2] == 15u);
    /* Temp arena rewound completely, output arena still holds `res`. */
    assert(pool.arenas[1].used == 0u);
    assert(pool.arenas[0].used >= 3u * sizeof(uint32_t));

    mu_scratch_end(&out);
    assert(pool.arenas[0].used == 0u);
}

static void test_oom_and_tail_guard(void)
{
    static uint8_t buf0[256];
    static uint8_t buf1[256];
    void* const bufs[2] = { buf0, buf1 };
    const uint32_t sizes[2] = { sizeof(buf0), sizeof(buf1) };

    mu_scratch_pool pool;
    assert(mu_scratch_pool_init_buffers(&pool, bufs, sizes));

    /* Reserve 128 bytes at the tail of arena 0 */
    pool.arenas[0].tail = 128u;
    mu_scratch_scope s = mu_scratch_begin(&pool, NULL);
    assert(s.arena == &pool.arenas[0]);

    /* 129 bytes must fail (recoverable NULL, not crash) */
    assert(mu_scratch_alloc(&s, 129u, 1u) == NULL);
    /* 128 bytes succeeds */
    assert(mu_scratch_alloc(&s, 128u, 1u) != NULL);
    mu_scratch_end(&s);

#if defined(__GNUC__) || defined(__clang__)
    {
        MU_SCRATCH_SCOPED(auto_s, &pool, &pool.arenas[0]);
        assert(auto_s.arena == &pool.arenas[1]);
        assert(mu_scratch_alloc_zero(&auto_s, 64u, 16u) != NULL);
    }
    assert(pool.arenas[1].used == 0u);
#endif
}

int main(void)
{
    test_conflict_free_and_nesting();
    test_pipeline_use_case();
    test_oom_and_tail_guard();
    printf("test_scratch: ALL PASSED\n");
    return 0;
}
