#pragma once

/*
===============================================================================

mu_sync.h — synchronization primitives built on mu/mu_atomic.h:
cache-line-padded spinlock, reader-writer lock and seqlock.

Per mu/mu_atomic.h's design rule, this header includes mu_atomic.h and adds
NO new atomic primitives — it only composes locks from them.

No allocation. All functions MU_INLINE.

===============================================================================
*/

#include "mu/mu_atomic.h"

#include <stddef.h>
#include <stdint.h>

#ifndef MU_CACHE_LINE_SIZE
#  define MU_CACHE_LINE_SIZE 64u
#endif

MU_BEGIN_EXTERN_C

/* ------------------------------------------------------------------
 * Cache-line padded spinlock (test-and-set with pause backoff).
 * ------------------------------------------------------------------ */

typedef struct mu_spinlock
{
    mu_atomic32_t locked;   /* 0 = free, 1 = held */
    uint8_t       pad[MU_CACHE_LINE_SIZE - sizeof(mu_atomic32_t)];
} mu_spinlock;

MU_INLINE void mu_spinlock_init(mu_spinlock* lk)
{
    MU_ASSERT(lk != NULL);
    mu_atomic32_init(&lk->locked, 0u);
}

MU_INLINE void mu_spinlock_lock(mu_spinlock* lk)
{
    MU_ASSERT(lk != NULL);
    for(;;)
    {
        uint32_t expected = 0u;
        if(mu_atomic32_compare_exchange(&lk->locked, &expected, 1u))
            return; /* acquired */
        /* Test-and-test-and-set: spin on shared read line without RFO traffic. */
        uint32_t spins = 1u;
        while(mu_atomic32_load_relaxed(&lk->locked) != 0u)
        {
            for(uint32_t k = 0u; k < spins; ++k)
                mu_cpu_relax();
            if(spins < 64u)
                spins <<= 1;
        }
    }
}

MU_INLINE void mu_spinlock_unlock(mu_spinlock* lk)
{
    MU_ASSERT(lk != NULL);
    mu_atomic32_store_release(&lk->locked, 0u);
}

/* ------------------------------------------------------------------
 * Reader-writer lock (writer-preferred once a writer is waiting).
 * state: bits 0..15 = reader count, bits 16..30 = writers waiting,
 *        bit 31 = writer active.
 * ------------------------------------------------------------------ */

#define MU_RWLOCK_WRITER_ACTIVE UINT32_C(0x80000000)

typedef struct mu_rwlock
{
    mu_atomic32_t state;
    uint8_t       pad[MU_CACHE_LINE_SIZE - sizeof(mu_atomic32_t)];
} mu_rwlock;

MU_INLINE void mu_rwlock_init(mu_rwlock* rw)
{
    MU_ASSERT(rw != NULL);
    mu_atomic32_init(&rw->state, 0u);
}

MU_INLINE void mu_rwlock_rdlock(mu_rwlock* rw)
{
    MU_ASSERT(rw != NULL);
    for(;;)
    {
        uint32_t s = mu_atomic32_load_acquire(&rw->state);
        uint32_t readers = s & 0xFFFFu;
        uint32_t writers = s >> 16; /* includes both waiting and active writer bit */
        if(writers > 0u || readers == 0xFFFFu)
        {
            mu_cpu_relax();
            continue;
        }
        if(mu_atomic32_compare_exchange(&rw->state, &s, s + 1u))
            return;
    }
}

MU_INLINE void mu_rwlock_rdunlock(mu_rwlock* rw)
{
    MU_ASSERT(rw != NULL);
    mu_atomic32_fetch_add(&rw->state, 0xFFFFFFFFu); /* -1 readers */
}

MU_INLINE void mu_rwlock_wrlock(mu_rwlock* rw)
{
    MU_ASSERT(rw != NULL);
    /* announce writer waiting in bits 16..30 */
    mu_atomic32_fetch_add(&rw->state, 1u << 16);
    for(;;)
    {
        uint32_t s = mu_atomic32_load_acquire(&rw->state);
        if((s & (MU_RWLOCK_WRITER_ACTIVE | 0xFFFFu)) == 0u)
        {
            uint32_t next = (s - (1u << 16)) | MU_RWLOCK_WRITER_ACTIVE;
            if(mu_atomic32_compare_exchange(&rw->state, &s, next))
                return;
        }
        mu_cpu_relax();
    }
}

MU_INLINE void mu_rwlock_wrunlock(mu_rwlock* rw)
{
    MU_ASSERT(rw != NULL);
    for(;;)
    {
        uint32_t s = mu_atomic32_load_relaxed(&rw->state);
        MU_ASSERT((s & MU_RWLOCK_WRITER_ACTIVE) != 0u);
        uint32_t next = s & ~MU_RWLOCK_WRITER_ACTIVE;
        if(mu_atomic32_compare_exchange(&rw->state, &s, next))
            return;
    }
}

/* ------------------------------------------------------------------
 * Seqlock: consistent reader-side snapshot without blocking writers.
 * ------------------------------------------------------------------ */

typedef struct mu_seqlock
{
    mu_atomic32_t seq;   /* even = unlocked, odd = write in progress */
    uint8_t       pad[MU_CACHE_LINE_SIZE - sizeof(mu_atomic32_t)];
} mu_seqlock;

MU_INLINE void mu_seqlock_init(mu_seqlock* sq)
{
    MU_ASSERT(sq != NULL);
    mu_atomic32_init(&sq->seq, 0u);
}

/* Writer: serialize on seq becoming odd via CAS so concurrent writers never
 * clobber each other, and acquire/release barrier prevents payload writes
 * from hoisting above the odd transition on weakly ordered CPUs. */
MU_INLINE uint32_t mu_seqlock_write_begin(mu_seqlock* sq)
{
    MU_ASSERT(sq != NULL);
    for(;;)
    {
        uint32_t s = mu_atomic32_load_acquire(&sq->seq);
        if(s & 1u)
        {
            mu_cpu_relax();
            continue;
        }
        if(mu_atomic32_compare_exchange(&sq->seq, &s, s + 1u))
            return s;
    }
}

MU_INLINE void mu_seqlock_write_end(mu_seqlock* sq)
{
    MU_ASSERT(sq != NULL);
    uint32_t cur = mu_atomic32_load_relaxed(&sq->seq);
    /* increment to even: release-store publishes payload writes first */
    mu_atomic32_store_release(&sq->seq, cur + 1u);
}

/* Reader: snapshot seq at start; caller retries until mu_seqlock_read_retry
 * returns false. */
MU_INLINE uint32_t mu_seqlock_read_begin(const mu_seqlock* sq)
{
    MU_ASSERT(sq != NULL);
    return mu_atomic32_load_acquire(&sq->seq);
}

MU_INLINE bool mu_seqlock_read_retry(const mu_seqlock* sq, uint32_t start)
{
    MU_ASSERT(sq != NULL);
    if(start & 1u)
        return true;
    /* Hardware LoadLoad acquire fence prevents earlier payload reads from
       reordering below the closing sequence load on ARM64 / POWER. */
    mu_atomic_fence_acquire();
    uint32_t end = mu_atomic32_load_relaxed(&sq->seq);
    return start != end;
}

MU_END_EXTERN_C
