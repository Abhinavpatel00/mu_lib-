#if !defined(_POSIX_C_SOURCE) && !defined(_WIN32)
#  define _POSIX_C_SOURCE 200809L
#endif

#include "mu_blk.h"
#include "mu_debug_stomp.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

#if defined(__linux__) || defined(__APPLE__) || defined(__FreeBSD__)
#  include <sys/types.h>
#  include <sys/wait.h>
#  include <unistd.h>
#  include <signal.h>
#  define TEST_HAVE_FORK 1
#else
#  define TEST_HAVE_FORK 0
#endif

/* ---------------- Simulated GPU Offset Allocator ---------------- */

typedef struct test_gpu_heap
{
    uint64_t capacity;
    uint64_t head;
    uint64_t frees;
} test_gpu_heap;

static mu_blk test_gpu_alloc(void* ctx, uint64_t size, uint32_t align, uint8_t alloc_id)
{
    test_gpu_heap* h = (test_gpu_heap*)ctx;
    uint64_t eff_align = (align == 0u) ? 256u : (uint64_t)align;
    uint64_t aligned = (h->head + eff_align - 1u) & ~(eff_align - 1u);
    if (aligned + size > h->capacity)
        return MU_BLK_EMPTY;

    mu_blk b = MU_BLK_EMPTY;
    b.as.offset = aligned;
    b.size      = size;
    b.align     = (uint32_t)eff_align;
    b.alloc_id  = alloc_id;
    b.flags     = MU_BLK_FLAG_GPU_OFFSET;
    h->head     = aligned + size;
    return b;
}

static void test_gpu_free(void* ctx, mu_blk* blk)
{
    test_gpu_heap* h = (test_gpu_heap*)ctx;
    (void)blk;
    h->frees += 1u;
}

/* ---------------- Tests ---------------- */

static void test_blk_basic_and_move(void)
{
    assert(sizeof(mu_blk) == 24u);

    mu_blk b = mu_blk_alloc(NULL, MU_BLK_ALLOC_SYSTEM, 128u, 64u);
    assert(mu_blk_is_valid(b));
    assert(b.size == 128u);
    assert(b.align == 64u);
    assert(b.alloc_id == MU_BLK_ALLOC_SYSTEM);
    assert(((uintptr_t)b.as.ptr & 63u) == 0u);

    memset(b.as.ptr, 0xAB, 128u);

    /* Move transfers ownership and zeroes source. */
    mu_blk b2 = mu_blk_move(&b);
    assert(!mu_blk_is_valid(b));
    assert(b.alloc_id == 0u && b.size == 0u && b.as.ptr == NULL);
    assert(mu_blk_is_valid(b2));

    /* Realloc preserves contents and alignment. */
    assert(mu_blk_realloc(NULL, &b2, 512u, 256u));
    assert(b2.size == 512u);
    assert(((uintptr_t)b2.as.ptr & 255u) == 0u);
    const uint8_t* bytes = (const uint8_t*)b2.as.ptr;
    for (size_t i = 0; i < 128u; ++i)
        assert(bytes[i] == 0xAB);

    /* Free zeroes block; double free is safe no-op. */
    mu_blk_free(NULL, &b2);
    assert(!mu_blk_is_valid(b2));
    mu_blk_free(NULL, &b2);
}

static void test_blk_headerless_stats(void)
{
    mu_blk_registry reg;
    mu_blk_registry_init(&reg);

    mu_blk_stats stats;
    uint8_t stats_id = mu_blk_stats_init(&stats, &reg, MU_BLK_ALLOC_SYSTEM);
    assert(stats_id != MU_BLK_ALLOC_INVALID);

    mu_blk a = mu_blk_alloc(&reg, stats_id, 100u, 64u);
    mu_blk b = mu_blk_alloc(&reg, stats_id, 200u, 16u);
    assert(mu_blk_is_valid(a) && mu_blk_is_valid(b));
    assert(((uintptr_t)a.as.ptr & 63u) == 0u);
    assert(stats.counters.current_bytes == 300u);
    assert(stats.counters.peak_bytes == 300u);
    assert(stats.counters.current_allocs == 2u);
    assert(stats.counters.peak_allocs == 2u);

    assert(mu_blk_realloc(&reg, &a, 250u, 64u));
    assert(stats.counters.current_bytes == 450u);
    assert(stats.counters.peak_bytes == 450u);
    assert(stats.counters.realloc_calls == 1u);

    /* Failed alloc increments failed_calls. */
    mu_blk fail = mu_blk_alloc(&reg, stats_id, (uint64_t)SIZE_MAX, 16u);
    assert(!mu_blk_is_valid(fail));
    assert(stats.counters.failed_calls == 1u);

    mu_blk_free(&reg, &a);
    mu_blk_free(&reg, &b);
    assert(stats.counters.current_bytes == 0u);
    assert(stats.counters.current_allocs == 0u);
    assert(stats.counters.free_calls == 2u);
}

static void test_blk_gpu_offset_with_stats(void)
{
    mu_blk_registry reg;
    mu_blk_registry_init(&reg);

    test_gpu_heap gpu = { 4096u, 0u, 0u };
    mu_blk_vtable vt = { test_gpu_alloc, NULL, test_gpu_free, &gpu };
    uint8_t gpu_id = mu_blk_register(&reg, &vt);
    assert(gpu_id != MU_BLK_ALLOC_INVALID);

    mu_blk_stats stats;
    uint8_t stats_id = mu_blk_stats_init(&stats, &reg, gpu_id);
    assert(stats_id != MU_BLK_ALLOC_INVALID);

    /* First GPU allocation lands at offset 0 — must still be valid! */
    mu_blk b0 = mu_blk_alloc(&reg, stats_id, 512u, 256u);
    assert(mu_blk_is_valid(b0));
    assert((b0.flags & MU_BLK_FLAG_GPU_OFFSET) != 0u);
    assert(b0.as.offset == 0u);

    mu_blk b1 = mu_blk_alloc(&reg, stats_id, 1024u, 256u);
    assert(mu_blk_is_valid(b1));
    assert(b1.as.offset == 512u);
    assert(stats.counters.current_bytes == 1536u);

    /* CPU-fallback realloc must refuse GPU offset blocks. */
    assert(!mu_blk_realloc(&reg, &b1, 2048u, 256u));

    mu_blk_free(&reg, &b0);
    mu_blk_free(&reg, &b1);
    assert(gpu.frees == 2u);
    assert(stats.counters.current_bytes == 0u);
}

static void test_blk_threshold_router(void)
{
    mu_blk_registry reg;
    mu_blk_registry_init(&reg);

    mu_blk_stats small_stats, large_stats;
    uint8_t small_id = mu_blk_stats_init(&small_stats, &reg, MU_BLK_ALLOC_SYSTEM);
    uint8_t large_id = mu_blk_stats_init(&large_stats, &reg, MU_BLK_ALLOC_SYSTEM);

    mu_blk_threshold thresh;
    uint8_t tid = mu_blk_threshold_init(&thresh, &reg, 128u, small_id, large_id);
    assert(tid != MU_BLK_ALLOC_INVALID);

    /* <= 128 goes to small_stats */
    mu_blk b = mu_blk_alloc(&reg, tid, 64u, 16u);
    assert(mu_blk_is_valid(b));
    assert(small_stats.counters.current_bytes == 64u);
    assert(large_stats.counters.current_bytes == 0u);
    memset(b.as.ptr, 0x5A, 64u);

    /* Realloc within small */
    assert(mu_blk_realloc(&reg, &b, 96u, 16u));
    assert(small_stats.counters.current_bytes == 96u);
    assert(large_stats.counters.current_bytes == 0u);

    /* Realloc across threshold -> migrates to large, preserves bytes */
    assert(mu_blk_realloc(&reg, &b, 512u, 16u));
    assert(small_stats.counters.current_bytes == 0u);
    assert(large_stats.counters.current_bytes == 512u);
    for (size_t i = 0; i < 64u; ++i)
        assert(((const uint8_t*)b.as.ptr)[i] == 0x5A);

    /* Realloc back down across threshold -> migrates back to small */
    assert(mu_blk_realloc(&reg, &b, 32u, 16u));
    assert(small_stats.counters.current_bytes == 32u);
    assert(large_stats.counters.current_bytes == 0u);
    for (size_t i = 0; i < 32u; ++i)
        assert(((const uint8_t*)b.as.ptr)[i] == 0x5A);

    mu_blk_free(&reg, &b);
    assert(small_stats.counters.current_bytes == 0u);
    assert(large_stats.counters.current_bytes == 0u);
}

#if TEST_HAVE_FORK
static void expect_segfault_in_child(void (*fn)(void))
{
    fflush(NULL);
    pid_t pid = fork();
    assert(pid >= 0);
    if (pid == 0)
    {
        fn();
        _exit(0); /* should have faulted! */
    }
    int status = 0;
    assert(waitpid(pid, &status, 0) == pid);
    assert(WIFSIGNALED(status));
    assert(WTERMSIG(status) == SIGSEGV || WTERMSIG(status) == SIGBUS);
}

static void child_overrun_fault(void)
{
    mu_debug_stomp s;
    mu_debug_stomp_init(&s, MU_STOMP_OVERRUN, false);
    volatile uint8_t* p = (volatile uint8_t*)mu_debug_stomp_alloc(&s, 17u, 1u);
    assert(p != NULL);
    p[16] = 1u; /* valid last byte */
    p[17] = 2u; /* 1-byte overrun -> hits guard page */
}

static void child_underrun_fault(void)
{
    mu_debug_stomp s;
    mu_debug_stomp_init(&s, MU_STOMP_UNDERRUN, false);
    volatile uint8_t* p = (volatile uint8_t*)mu_debug_stomp_alloc(&s, 17u, 16u);
    assert(p != NULL);
    p[0]  = 1u; /* valid first byte */
    p[-1] = 2u; /* 1-byte underrun -> hits guard page */
}

static void child_uaf_fault(void)
{
    mu_debug_stomp s;
    mu_debug_stomp_init(&s, MU_STOMP_OVERRUN, true);
    volatile uint8_t* p = (volatile uint8_t*)mu_debug_stomp_alloc(&s, 64u, 16u);
    assert(p != NULL);
    p[0] = 42u;
    mu_debug_stomp_free(&s, (void*)p);
    volatile uint8_t x = p[0]; /* use-after-free -> hits PROT_NONE quarantine */
    (void)x;
}
#endif

static void test_debug_stomp(void)
{
    mu_debug_stomp s;
    mu_debug_stomp_init(&s, MU_STOMP_OVERRUN, false);

    mu_blk_registry reg;
    mu_blk_registry_init(&reg);
    uint8_t stomp_id = mu_debug_stomp_register(&s, &reg);
    assert(stomp_id != MU_BLK_ALLOC_INVALID);

    mu_blk b = mu_blk_alloc(&reg, stomp_id, 100u, 16u);
    assert(mu_blk_is_valid(b));
    assert(s.live_allocs == 1u && s.live_bytes == 100u);
    memset(b.as.ptr, 0xCD, 100u);

    assert(mu_blk_realloc(&reg, &b, 300u, 16u));
    assert(s.live_allocs == 1u && s.live_bytes == 300u);
    for (size_t i = 0; i < 100u; ++i)
        assert(((const uint8_t*)b.as.ptr)[i] == 0xCD);

    mu_blk_free(&reg, &b);
    assert(s.live_allocs == 0u && s.live_bytes == 0u);

#if TEST_HAVE_FORK
    if (mu_vm_available())
    {
        expect_segfault_in_child(child_overrun_fault);
        expect_segfault_in_child(child_underrun_fault);
        expect_segfault_in_child(child_uaf_fault);
    }
#endif
}

int main(void)
{
    test_blk_basic_and_move();
    test_blk_headerless_stats();
    test_blk_gpu_offset_with_stats();
    test_blk_threshold_router();
    test_debug_stomp();
    printf("test_blk: ALL PASSED\n");
    return 0;
}
