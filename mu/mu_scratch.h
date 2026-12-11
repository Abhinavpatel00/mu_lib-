#pragma once
#ifndef MU_SCRATCH_H
#define MU_SCRATCH_H

/* ---------------------------------------------------------------------------
 * mu_scratch.h — conflict-free scratch arena pool (C99, header-only).
 *
 * Inspired by Shokado's `skd_acquire_scratch` / `skd_release_scratch` and
 * Ryan Fleury's scratch-arena pattern.
 *
 * WHY THIS EXISTS
 * ---------------
 * When a function writes a result into a caller-provided `mu_arena* out`
 * (e.g., building a string, mesh, AST, or contact list) while also needing
 * temporary working memory (hash tables, sort buffers, intermediate arrays),
 * allocating temporaries from `out` interleaves scratch with output and
 * prevents rewinding `out` when the function returns.
 *
 * A `mu_scratch_pool` holds `MU_SCRATCH_POOL_COUNT` (default 2) independent
 * `mu_arena`s. Calling `mu_scratch_begin(pool, out)` returns a temporary
 * scope on an arena that is GUARANTEED not to be `out`, and
 * `mu_scratch_end(&scope)` rewinds that arena's cursor back to where it
 * started—even across nested calls.
 *
 * USE CASES
 * ---------
 *   1. Parsers / Compilers / Asset Loaders:
 *      Build an output AST/IR/mesh in `out_arena`, while lexing, symbol
 *      resolution, and temporary tables live in `scratch = mu_scratch_begin(pool, out_arena)`.
 *   2. String Formatting & Path Manipulation:
 *      Assemble temporary paths or formatted strings without touching the
 *      caller's persistent arena or heap.
 *   3. Graph / Spatial / Physics Passes:
 *      Run BFS/toposort/broad-phase candidate lists or temporary constraint
 *      buffers and rewind in O(1) at function exit.
 *   4. Multi-Stage Pipelines (Ping-Pong):
 *      Stage A reads from arena 0 and writes to arena 1; Stage B reads from
 *      arena 1 and writes to arena 0, with zero heap fragmentation.
 *
 * CONTRACT & THREADING
 * --------------------
 *   - Zero hidden allocations: caller provides backing memory at init.
 *   - Header-only: does NOT require `MU_ALLOCATORS_IMPLEMENTATION`.
 *   - Not thread-safe: give each thread its own `mu_scratch_pool` (the whole
 *     point of a scratch pool is lock-free, per-thread bump allocation).
 *   - Never return pointers allocated from `mu_scratch_scope` past
 *     `mu_scratch_end(&scope)`.
 * --------------------------------------------------------------------------- */

#include "mu_common.h"
#include "allocators.h"
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <string.h>

MU_BEGIN_EXTERN_C

#ifndef MU_SCRATCH_POOL_COUNT
#  define MU_SCRATCH_POOL_COUNT 2u
#endif

typedef struct mu_scratch_pool
{
    mu_arena arenas[MU_SCRATCH_POOL_COUNT];
} mu_scratch_pool;

typedef struct mu_scratch_scope
{
    mu_arena* arena;
    uint32_t  saved_used;
} mu_scratch_scope;

/* Initialize a pool by splitting one contiguous buffer evenly across all
 * scratch lanes. Each lane's base is aligned to 16 bytes when possible. */
MU_INLINE bool mu_scratch_pool_init(mu_scratch_pool* pool, void* backing_mem, uint32_t total_bytes)
{
    if (!pool || !backing_mem || total_bytes < MU_SCRATCH_POOL_COUNT * 16u)
        return false;

    memset(pool, 0, sizeof(*pool));
    uint32_t stride = (total_bytes / MU_SCRATCH_POOL_COUNT) & ~15u;
    if (stride == 0u)
        return false;

    uint8_t* p = (uint8_t*)backing_mem;
    for (uint32_t i = 0u; i < MU_SCRATCH_POOL_COUNT; ++i)
    {
        pool->arenas[i].base     = p + (size_t)i * (size_t)stride;
        pool->arenas[i].capacity = stride;
        pool->arenas[i].used     = 0u;
        pool->arenas[i].tail     = 0u;
    }
    return true;
}

/* Initialize a pool from explicit per-lane buffers and sizes. */
MU_INLINE bool mu_scratch_pool_init_buffers(mu_scratch_pool* pool,
                                            void* const* bufs,
                                            const uint32_t* sizes)
{
    if (!pool || !bufs || !sizes)
        return false;

    memset(pool, 0, sizeof(*pool));
    for (uint32_t i = 0u; i < MU_SCRATCH_POOL_COUNT; ++i)
    {
        if (!bufs[i] || sizes[i] == 0u)
            return false;
        pool->arenas[i].base     = (uint8_t*)bufs[i];
        pool->arenas[i].capacity = sizes[i];
        pool->arenas[i].used     = 0u;
        pool->arenas[i].tail     = 0u;
    }
    return true;
}

/* Acquire a scratch scope that does not alias any arena in `conflicts`. */
MU_INLINE mu_scratch_scope mu_scratch_begin_n(mu_scratch_pool* pool,
                                              const mu_arena* const* conflicts,
                                              uint32_t conflict_count)
{
    mu_scratch_scope scope = { NULL, 0u };
    if (!pool)
        return scope;

    for (uint32_t i = 0u; i < MU_SCRATCH_POOL_COUNT; ++i)
    {
        mu_arena* cand = &pool->arenas[i];
        if (!cand->base)
            continue;

        bool collides = false;
        for (uint32_t c = 0u; c < conflict_count; ++c)
        {
            if (conflicts && conflicts[c] == cand)
            {
                collides = true;
                break;
            }
        }
        if (!collides)
        {
            scope.arena      = cand;
            scope.saved_used = cand->used;
            return scope;
        }
    }
    return scope;
}

/* Common single-conflict overload: `conflict` may be NULL. */
MU_INLINE mu_scratch_scope mu_scratch_begin(mu_scratch_pool* pool, const mu_arena* conflict)
{
    if (!conflict)
        return mu_scratch_begin_n(pool, NULL, 0u);
    return mu_scratch_begin_n(pool, &conflict, 1u);
}

/* Bump-allocate from a scratch scope (header-only, respects `used + tail <= capacity`). */
MU_INLINE void* mu_scratch_alloc(mu_scratch_scope* scope, uint32_t size, uint32_t align)
{
    if (!scope || !scope->arena || !scope->arena->base || size == 0u)
        return NULL;

    mu_arena* a = scope->arena;
    uint32_t eff_align = (align == 0u) ? (uint32_t)sizeof(void*) : align;
    if ((eff_align & (eff_align - 1u)) != 0u)
        return NULL;

    uintptr_t base_addr = (uintptr_t)a->base;
    uintptr_t cur       = base_addr + (uintptr_t)a->used;
    uintptr_t mask      = (uintptr_t)eff_align - 1u;
    if (cur > UINTPTR_MAX - mask)
        return NULL;

    uintptr_t aligned = (cur + mask) & ~mask;
    uintptr_t off     = aligned - base_addr;
    if (off > (uintptr_t)a->capacity)
        return NULL;

    uint32_t avail_end = (a->tail <= a->capacity) ? (a->capacity - a->tail) : 0u;
    if ((uint64_t)off + (uint64_t)size > (uint64_t)avail_end)
        return NULL;

    a->used = (uint32_t)off + size;
    return (void*)aligned;
}

MU_INLINE void* mu_scratch_alloc_zero(mu_scratch_scope* scope, uint32_t size, uint32_t align)
{
    void* p = mu_scratch_alloc(scope, size, align);
    if (p)
        memset(p, 0, size);
    return p;
}

/* Rewind the scratch arena back to the saved mark. Safe on empty/already-ended scopes. */
MU_INLINE void mu_scratch_end(mu_scratch_scope* scope)
{
    if (!scope || !scope->arena)
        return;
    scope->arena->used = scope->saved_used;
    scope->arena       = NULL;
    scope->saved_used  = 0u;
}

MU_INLINE void mu_scratch_reset_all(mu_scratch_pool* pool)
{
    if (!pool)
        return;
    for (uint32_t i = 0u; i < MU_SCRATCH_POOL_COUNT; ++i)
    {
        pool->arenas[i].used = 0u;
        pool->arenas[i].tail = 0u;
    }
}

#if defined(__GNUC__) || defined(__clang__)
MU_INLINE void mu_scratch__cleanup(mu_scratch_scope* scope)
{
    mu_scratch_end(scope);
}
#  define MU_SCRATCH_SCOPED(var_name, pool_ptr, conflict_arena) \
    __attribute__((cleanup(mu_scratch__cleanup)))               \
    mu_scratch_scope var_name = mu_scratch_begin((pool_ptr), (conflict_arena))
#endif

MU_END_EXTERN_C

#endif /* MU_SCRATCH_H */
