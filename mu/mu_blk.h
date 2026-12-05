#pragma once
#ifndef MU_BLK_H
#define MU_BLK_H

/* ---------------------------------------------------------------------------
 * mu_blk — blocks with explicit ownership (inspired by Branimir Karadzic's
 * "Blocks with ownership" / bx::Blk).
 *
 * WHY
 * ---
 * Traditional malloc(size) returns a bare void* and hides the allocation size
 * and owning heap in an in-band prefix header or global lookup table. That
 * breaks down when:
 *   - wrapping non-CPU-accessible GPU/device heaps (offsets, not dereferenceable),
 *   - tracking stats without mutating allocation sizes or SIMD alignment,
 *   - composing small allocators (threshold routers, arenas, slabs, debuggers).
 *
 * `mu_blk` returns { ptr/offset, size, align, alloc_id, flags } by value (24B).
 * Every free/realloc knows the exact size and owning allocator handle without
 * touching memory behind the pointer.
 *
 * OWNERSHIP CONTRACT (C99)
 * ------------------------
 *   - A valid block has `alloc_id != 0` and `size != 0`.
 *   - Use `mu_blk_move(&b)` when transferring ownership; it zeroes `b`.
 *   - `mu_blk_free(reg, &b)` routes to `b.alloc_id` and zeroes `*b` so
 *     double-free and use-after-free are trivially caught.
 *   - `mu_blk_realloc(reg, &b, new_size, align)` leaves `*b` untouched and
 *     returns `false` on failure.
 * --------------------------------------------------------------------------- */

#include "mu_common.h"
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <string.h>

MU_BEGIN_EXTERN_C

enum
{
    MU_BLK_ALLOC_INVALID = 0u,
    MU_BLK_ALLOC_SYSTEM  = 1u,
    MU_BLK_MAX_ALLOCATORS = 256u
};

enum
{
    MU_BLK_FLAG_NONE       = 0u,
    MU_BLK_FLAG_GPU_OFFSET = 1u << 0, /* `as.offset` is a device/heap offset, not a CPU ptr */
    MU_BLK_FLAG_ALIGNED    = 1u << 1  /* internal: allocated via MU_ALIGNED_MALLOC */
};

typedef union mu_blk_addr
{
    void*    ptr;
    uint64_t offset;
} mu_blk_addr;

typedef struct mu_blk
{
    mu_blk_addr as;
    uint64_t    size;
    uint32_t    align;
    uint8_t     alloc_id;
    uint8_t     flags;
    uint16_t    reserved;
} mu_blk;

MU_STATIC_ASSERT(sizeof(mu_blk) == 24u, "mu_blk_must_be_24_bytes");

MU_INLINE mu_blk mu_blk_empty(void)
{
    mu_blk b;
    memset(&b, 0, sizeof(b));
    return b;
}

#define MU_BLK_EMPTY mu_blk_empty()

MU_INLINE bool mu_blk_is_valid(mu_blk b)
{
    if (b.alloc_id == MU_BLK_ALLOC_INVALID || b.size == 0u)
        return false;
    if ((b.flags & MU_BLK_FLAG_GPU_OFFSET) == 0u && b.as.ptr == NULL)
        return false;
    return true;
}

MU_INLINE mu_blk mu_blk_move(mu_blk* src)
{
    if (!src)
        return MU_BLK_EMPTY;
    mu_blk out = *src;
    memset(src, 0, sizeof(*src));
    return out;
}

/* ---------------- Allocator VTable & Flat Registry ---------------- */

typedef mu_blk (*mu_blk_alloc_fn)(void* ctx, uint64_t size, uint32_t align, uint8_t alloc_id);
typedef bool   (*mu_blk_realloc_fn)(void* ctx, mu_blk* blk, uint64_t new_size, uint32_t align);
typedef void   (*mu_blk_free_fn)(void* ctx, mu_blk* blk);

typedef struct mu_blk_vtable
{
    mu_blk_alloc_fn   alloc_fn;
    mu_blk_realloc_fn realloc_fn; /* optional: NULL => alloc + memcpy + free */
    mu_blk_free_fn    free_fn;    /* optional: NULL => no-op */
    void*             ctx;
} mu_blk_vtable;

typedef struct mu_blk_registry
{
    mu_blk_vtable slots[MU_BLK_MAX_ALLOCATORS];
    uint8_t       initialized;
} mu_blk_registry;

/* Built-in system allocator implementation (slot 1). */
MU_INLINE mu_blk mu_blk__sys_alloc(void* ctx, uint64_t size, uint32_t align, uint8_t alloc_id)
{
    (void)ctx;
    mu_blk b = MU_BLK_EMPTY;
    if (size == 0u || size > (uint64_t)SIZE_MAX)
        return b;

    uint32_t eff_align = (align == 0u) ? (uint32_t)sizeof(void*) : align;
    if ((eff_align & (eff_align - 1u)) != 0u)
        return b;

    if (eff_align <= (uint32_t)sizeof(void*))
    {
        void* p = MU_MALLOC((size_t)size);
        if (!p)
            return b;
        b.as.ptr   = p;
        b.size     = size;
        b.align    = eff_align;
        b.alloc_id = alloc_id;
        b.flags    = MU_BLK_FLAG_NONE;
        return b;
    }

    void* p = MU_ALIGNED_MALLOC((size_t)size, (size_t)eff_align);
    if (!p)
        return b;
    b.as.ptr   = p;
    b.size     = size;
    b.align    = eff_align;
    b.alloc_id = alloc_id;
    b.flags    = MU_BLK_FLAG_ALIGNED;
    return b;
}

MU_INLINE void mu_blk__sys_free(void* ctx, mu_blk* blk)
{
    (void)ctx;
    if (!blk || !blk->as.ptr)
        return;
    if (blk->flags & MU_BLK_FLAG_ALIGNED)
        MU_ALIGNED_FREE(blk->as.ptr);
    else
        MU_FREE(blk->as.ptr);
}

MU_INLINE bool mu_blk__sys_realloc(void* ctx, mu_blk* blk, uint64_t new_size, uint32_t align)
{
    (void)ctx;
    if (!blk || new_size == 0u || new_size > (uint64_t)SIZE_MAX)
        return false;

    uint32_t eff_align = (align == 0u) ? blk->align : align;
    if (eff_align == 0u)
        eff_align = (uint32_t)sizeof(void*);
    if ((eff_align & (eff_align - 1u)) != 0u)
        return false;

    if ((blk->flags & MU_BLK_FLAG_ALIGNED) == 0u && eff_align <= (uint32_t)sizeof(void*))
    {
        void* p = MU_REALLOC(blk->as.ptr, (size_t)new_size);
        if (!p)
            return false;
        blk->as.ptr = p;
        blk->size   = new_size;
        blk->align  = eff_align;
        return true;
    }

    mu_blk next = mu_blk__sys_alloc(NULL, new_size, eff_align, blk->alloc_id);
    if (!mu_blk_is_valid(next))
        return false;

    uint64_t copy_bytes = (blk->size < new_size) ? blk->size : new_size;
    if (blk->as.ptr && copy_bytes > 0u)
        memcpy(next.as.ptr, blk->as.ptr, (size_t)copy_bytes);

    mu_blk__sys_free(NULL, blk);
    *blk = next;
    return true;
}

MU_INLINE void mu_blk_registry_init(mu_blk_registry* reg)
{
    if (!reg)
        return;
    memset(reg, 0, sizeof(*reg));
    reg->slots[MU_BLK_ALLOC_SYSTEM].alloc_fn   = mu_blk__sys_alloc;
    reg->slots[MU_BLK_ALLOC_SYSTEM].realloc_fn = mu_blk__sys_realloc;
    reg->slots[MU_BLK_ALLOC_SYSTEM].free_fn    = mu_blk__sys_free;
    reg->slots[MU_BLK_ALLOC_SYSTEM].ctx        = NULL;
    reg->initialized = 1u;
}

MU_INLINE mu_blk_registry* mu_blk_default_registry(void)
{
    static mu_blk_registry g_reg;
    if (!g_reg.initialized)
        mu_blk_registry_init(&g_reg);
    return &g_reg;
}

MU_INLINE uint8_t mu_blk_register(mu_blk_registry* reg, const mu_blk_vtable* vt)
{
    if (!reg || !vt || !vt->alloc_fn)
        return MU_BLK_ALLOC_INVALID;
    if (!reg->initialized)
        mu_blk_registry_init(reg);

    for (uint32_t i = 2u; i < MU_BLK_MAX_ALLOCATORS; ++i)
    {
        if (reg->slots[i].alloc_fn == NULL)
        {
            reg->slots[i] = *vt;
            return (uint8_t)i;
        }
    }
    return MU_BLK_ALLOC_INVALID;
}

MU_INLINE void mu_blk_unregister(mu_blk_registry* reg, uint8_t alloc_id)
{
    if (!reg || alloc_id <= MU_BLK_ALLOC_SYSTEM)
        return;
    memset(&reg->slots[alloc_id], 0, sizeof(reg->slots[alloc_id]));
}

/* ---------------- Core Block Operations ---------------- */

MU_INLINE mu_blk mu_blk_alloc(mu_blk_registry* reg, uint8_t alloc_id, uint64_t size, uint32_t align)
{
    if (!reg)
        reg = mu_blk_default_registry();
    if (!reg->initialized)
        mu_blk_registry_init(reg);
    if (alloc_id == MU_BLK_ALLOC_INVALID || size == 0u)
        return MU_BLK_EMPTY;

    const mu_blk_vtable* vt = &reg->slots[alloc_id];
    if (!vt->alloc_fn)
        return MU_BLK_EMPTY;

    mu_blk b = vt->alloc_fn(vt->ctx, size, align, alloc_id);
    if (b.alloc_id != alloc_id && mu_blk_is_valid(b))
        b.alloc_id = alloc_id;
    return b;
}

MU_INLINE void mu_blk_free(mu_blk_registry* reg, mu_blk* blk)
{
    if (!blk)
        return;
    if (!reg)
        reg = mu_blk_default_registry();

    if (blk->alloc_id != MU_BLK_ALLOC_INVALID && reg->initialized)
    {
        const mu_blk_vtable* vt = &reg->slots[blk->alloc_id];
        if (vt->free_fn)
            vt->free_fn(vt->ctx, blk);
    }
    memset(blk, 0, sizeof(*blk));
}

MU_INLINE bool mu_blk_realloc(mu_blk_registry* reg, mu_blk* blk, uint64_t new_size, uint32_t align)
{
    if (!blk || new_size == 0u)
        return false;
    if (!reg)
        reg = mu_blk_default_registry();
    if (!reg->initialized)
        mu_blk_registry_init(reg);

    if (blk->alloc_id == MU_BLK_ALLOC_INVALID)
        return false;

    const mu_blk_vtable* vt = &reg->slots[blk->alloc_id];
    if (!vt->alloc_fn)
        return false;

    if (vt->realloc_fn)
        return vt->realloc_fn(vt->ctx, blk, new_size, align);

    /* Fallback: allocate new block, copy if CPU-accessible, free old block. */
    if ((blk->flags & MU_BLK_FLAG_GPU_OFFSET) != 0u)
        return false;

    uint32_t eff_align = (align == 0u) ? blk->align : align;
    mu_blk next = vt->alloc_fn(vt->ctx, new_size, eff_align, blk->alloc_id);
    if (!mu_blk_is_valid(next))
        return false;

    uint64_t copy_bytes = (blk->size < new_size) ? blk->size : new_size;
    if (blk->as.ptr && next.as.ptr && copy_bytes > 0u)
        memcpy(next.as.ptr, blk->as.ptr, (size_t)copy_bytes);

    if (vt->free_fn)
        vt->free_fn(vt->ctx, blk);
    *blk = next;
    return true;
}

/* ---------------- Headerless Stats Combinator ---------------- */

typedef struct mu_blk_stats_counters
{
    uint64_t current_bytes;
    uint64_t peak_bytes;
    uint64_t total_bytes;
    uint64_t current_allocs;
    uint64_t peak_allocs;
    uint64_t alloc_calls;
    uint64_t realloc_calls;
    uint64_t free_calls;
    uint64_t failed_calls;
} mu_blk_stats_counters;

typedef struct mu_blk_stats
{
    mu_blk_registry*      reg;
    mu_blk_stats_counters counters;
    uint8_t               inner_id;
    uint8_t               self_id;
} mu_blk_stats;

MU_INLINE uint64_t mu_blk__add_sat(uint64_t a, uint64_t b)
{
    return (UINT64_MAX - a < b) ? UINT64_MAX : (a + b);
}

MU_INLINE mu_blk mu_blk__stats_alloc(void* ctx, uint64_t size, uint32_t align, uint8_t alloc_id)
{
    mu_blk_stats* s = (mu_blk_stats*)ctx;
    mu_blk b = mu_blk_alloc(s->reg, s->inner_id, size, align);
    if (!mu_blk_is_valid(b))
    {
        s->counters.failed_calls = mu_blk__add_sat(s->counters.failed_calls, 1u);
        return MU_BLK_EMPTY;
    }

    b.alloc_id = alloc_id;
    s->counters.current_bytes  = mu_blk__add_sat(s->counters.current_bytes, b.size);
    s->counters.total_bytes    = mu_blk__add_sat(s->counters.total_bytes, b.size);
    s->counters.current_allocs = mu_blk__add_sat(s->counters.current_allocs, 1u);
    s->counters.alloc_calls    = mu_blk__add_sat(s->counters.alloc_calls, 1u);
    if (s->counters.current_bytes > s->counters.peak_bytes)
        s->counters.peak_bytes = s->counters.current_bytes;
    if (s->counters.current_allocs > s->counters.peak_allocs)
        s->counters.peak_allocs = s->counters.current_allocs;
    return b;
}

MU_INLINE bool mu_blk__stats_realloc(void* ctx, mu_blk* blk, uint64_t new_size, uint32_t align)
{
    mu_blk_stats* s = (mu_blk_stats*)ctx;
    uint64_t old_size = blk->size;
    blk->alloc_id = s->inner_id;
    if (!mu_blk_realloc(s->reg, blk, new_size, align))
    {
        blk->alloc_id = s->self_id;
        s->counters.failed_calls = mu_blk__add_sat(s->counters.failed_calls, 1u);
        return false;
    }

    blk->alloc_id = s->self_id;
    s->counters.realloc_calls = mu_blk__add_sat(s->counters.realloc_calls, 1u);
    if (blk->size >= old_size)
    {
        uint64_t delta = blk->size - old_size;
        s->counters.current_bytes = mu_blk__add_sat(s->counters.current_bytes, delta);
        s->counters.total_bytes   = mu_blk__add_sat(s->counters.total_bytes, delta);
    }
    else
    {
        uint64_t delta = old_size - blk->size;
        s->counters.current_bytes = (s->counters.current_bytes >= delta) ? (s->counters.current_bytes - delta) : 0u;
    }
    if (s->counters.current_bytes > s->counters.peak_bytes)
        s->counters.peak_bytes = s->counters.current_bytes;
    return true;
}

MU_INLINE void mu_blk__stats_free(void* ctx, mu_blk* blk)
{
    mu_blk_stats* s = (mu_blk_stats*)ctx;
    uint64_t old_size = blk->size;
    blk->alloc_id = s->inner_id;
    mu_blk_free(s->reg, blk);

    s->counters.free_calls = mu_blk__add_sat(s->counters.free_calls, 1u);
    s->counters.current_bytes = (s->counters.current_bytes >= old_size) ? (s->counters.current_bytes - old_size) : 0u;
    if (s->counters.current_allocs > 0u)
        s->counters.current_allocs -= 1u;
}

MU_INLINE uint8_t mu_blk_stats_init(mu_blk_stats* s, mu_blk_registry* reg, uint8_t inner_id)
{
    if (!s || inner_id == MU_BLK_ALLOC_INVALID)
        return MU_BLK_ALLOC_INVALID;
    if (!reg)
        reg = mu_blk_default_registry();
    memset(s, 0, sizeof(*s));
    s->reg      = reg;
    s->inner_id = inner_id;

    mu_blk_vtable vt;
    vt.alloc_fn   = mu_blk__stats_alloc;
    vt.realloc_fn = mu_blk__stats_realloc;
    vt.free_fn    = mu_blk__stats_free;
    vt.ctx        = s;
    s->self_id    = mu_blk_register(reg, &vt);
    return s->self_id;
}

/* ---------------- Threshold Router Combinator ---------------- */

typedef struct mu_blk_threshold
{
    mu_blk_registry* reg;
    uint64_t         cutoff;
    uint8_t          small_id;
    uint8_t          large_id;
    uint8_t          self_id;
} mu_blk_threshold;

MU_INLINE mu_blk mu_blk__threshold_alloc(void* ctx, uint64_t size, uint32_t align, uint8_t alloc_id)
{
    mu_blk_threshold* t = (mu_blk_threshold*)ctx;
    uint8_t target = (size <= t->cutoff) ? t->small_id : t->large_id;
    mu_blk b = mu_blk_alloc(t->reg, target, size, align);
    if (mu_blk_is_valid(b))
        b.alloc_id = alloc_id;
    return b;
}

MU_INLINE void mu_blk__threshold_free(void* ctx, mu_blk* blk)
{
    mu_blk_threshold* t = (mu_blk_threshold*)ctx;
    blk->alloc_id = (blk->size <= t->cutoff) ? t->small_id : t->large_id;
    mu_blk_free(t->reg, blk);
}

MU_INLINE bool mu_blk__threshold_realloc(void* ctx, mu_blk* blk, uint64_t new_size, uint32_t align)
{
    mu_blk_threshold* t = (mu_blk_threshold*)ctx;
    uint8_t old_target = (blk->size <= t->cutoff) ? t->small_id : t->large_id;
    uint8_t new_target = (new_size  <= t->cutoff) ? t->small_id : t->large_id;

    if (old_target == new_target)
    {
        blk->alloc_id = old_target;
        bool ok = mu_blk_realloc(t->reg, blk, new_size, align);
        blk->alloc_id = t->self_id;
        return ok;
    }

    /* Cross-threshold migration: only possible for CPU-accessible blocks. */
    if ((blk->flags & MU_BLK_FLAG_GPU_OFFSET) != 0u)
        return false;

    uint32_t eff_align = (align == 0u) ? blk->align : align;
    mu_blk next = mu_blk_alloc(t->reg, new_target, new_size, eff_align);
    if (!mu_blk_is_valid(next))
        return false;

    uint64_t copy_bytes = (blk->size < new_size) ? blk->size : new_size;
    if (blk->as.ptr && next.as.ptr && copy_bytes > 0u)
        memcpy(next.as.ptr, blk->as.ptr, (size_t)copy_bytes);

    blk->alloc_id = old_target;
    mu_blk_free(t->reg, blk);
    next.alloc_id = t->self_id;
    *blk = next;
    return true;
}

MU_INLINE uint8_t mu_blk_threshold_init(mu_blk_threshold* t,
                                        mu_blk_registry* reg,
                                        uint64_t cutoff,
                                        uint8_t small_id,
                                        uint8_t large_id)
{
    if (!t || small_id == MU_BLK_ALLOC_INVALID || large_id == MU_BLK_ALLOC_INVALID)
        return MU_BLK_ALLOC_INVALID;
    if (!reg)
        reg = mu_blk_default_registry();
    t->reg      = reg;
    t->cutoff   = cutoff;
    t->small_id = small_id;
    t->large_id = large_id;

    mu_blk_vtable vt;
    vt.alloc_fn   = mu_blk__threshold_alloc;
    vt.realloc_fn = mu_blk__threshold_realloc;
    vt.free_fn    = mu_blk__threshold_free;
    vt.ctx        = t;
    t->self_id    = mu_blk_register(reg, &vt);
    return t->self_id;
}

MU_END_EXTERN_C

#endif /* MU_BLK_H */
