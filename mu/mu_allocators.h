


#pragma once

/* DEPRECATED for new code: prefer mu_frame_allocator.h (per-frame/fixed bump) or mu_scratch.h. */

#include "mu_common.h"
#ifndef MU_DEFAULT_ALIGN
#  define MU_DEFAULT_ALIGN 16u
#endif
typedef struct
{
    uint8_t* memory;
    uint32_t size;
} mu_buffer;

typedef struct
{
    mu_buffer buffer;
    uint32_t  head;
} mu_linear_allocator;


MU_INLINE void mu_linear_init(mu_linear_allocator* a, void* memory, uint32_t size)
{
    a->buffer.memory = (uint8_t*)memory;
    a->buffer.size   = size;
    a->head          = 0;
}


MU_INLINE void* mu_linear_alloc(mu_linear_allocator* a, uint32_t size, uint32_t align)
{
    MU_ASSERT(a);
    if(!a->buffer.memory || size == 0u)
        return NULL;
    if(align == 0u)
        align = MU_DEFAULT_ALIGN;
    if((align & (align - 1u)) != 0u)
        return NULL;

    uintptr_t base = (uintptr_t)a->buffer.memory;
    uintptr_t cur  = base + (uintptr_t)a->head;
    uintptr_t mask = (uintptr_t)align - 1u;
    if(cur > UINTPTR_MAX - mask)
        return NULL;

    uintptr_t aligned_addr = (cur + mask) & ~mask;
    uintptr_t delta        = aligned_addr - base;
    if(delta > (uintptr_t)a->buffer.size || (size_t)size > (size_t)a->buffer.size - (size_t)delta)
        return NULL;

    uint32_t head = (uint32_t)delta;
    a->head       = head + size;
    return a->buffer.memory + head;
}
MU_INLINE void mu_linear_reset(mu_linear_allocator* a)
{
    a->head = 0;
}
typedef struct
{
    mu_buffer buffer;

    uint32_t head;
    uint32_t tail;

} mu_ring_allocator;
MU_INLINE void mu_ring_init(mu_ring_allocator* r, void* memory, uint32_t size)
{
    r->buffer.memory = (uint8_t*)memory;
    r->buffer.size   = size;
    r->head          = 0;
    r->tail          = 0;
}
MU_INLINE void* mu_ring_alloc(mu_ring_allocator* r, uint32_t size, uint32_t align, uint32_t* out_offset)
{
    MU_ASSERT(r);
    if(!r->buffer.memory || size == 0u)
        return NULL;
    if(align == 0u)
        align = MU_DEFAULT_ALIGN;
    if((align & (align - 1u)) != 0u)
        return NULL;

    uintptr_t base = (uintptr_t)r->buffer.memory;
    uintptr_t mask = (uintptr_t)align - 1u;

    // Branch on raw ring state BEFORE alignment so alignment cannot wrap across tail.
    if(r->head >= r->tail)
    {
        uintptr_t cur = base + (uintptr_t)r->head;
        if(cur <= UINTPTR_MAX - mask)
        {
            uintptr_t delta = ((cur + mask) & ~mask) - base;
            if(delta <= (uintptr_t)r->buffer.size && (size_t)size <= (size_t)r->buffer.size - (size_t)delta)
            {
                uint32_t off = (uint32_t)delta;
                if(out_offset)
                    *out_offset = off;
                r->head = off + size;
                return r->buffer.memory + off;
            }
        }

        // wrap to start of buffer (aligned to virtual address)
        if(base > UINTPTR_MAX - mask)
            return NULL;
        uintptr_t wrap_delta = ((base + mask) & ~mask) - base;
        if(wrap_delta <= (uintptr_t)r->tail && (size_t)size <= (size_t)r->tail - (size_t)wrap_delta)
        {
            uint32_t off = (uint32_t)wrap_delta;
            if(out_offset)
                *out_offset = off;
            r->head = off + size;
            return r->buffer.memory + off;
        }
        return NULL;
    }

    // Wrapped state: r->head < r->tail (strictly bounded by tail)
    uintptr_t cur = base + (uintptr_t)r->head;
    if(cur > UINTPTR_MAX - mask)
        return NULL;
    uintptr_t delta = ((cur + mask) & ~mask) - base;
    if(delta <= (uintptr_t)r->tail && (size_t)size <= (size_t)r->tail - (size_t)delta)
    {
        uint32_t off = (uint32_t)delta;
        if(out_offset)
            *out_offset = off;
        r->head = off + size;
        return r->buffer.memory + off;
    }

    return NULL;
}
MU_INLINE void mu_ring_free_to(mu_ring_allocator* r, uint32_t offset)
{
    r->tail = offset;
}

MU_INLINE uint32_t mu_ring_used(const mu_ring_allocator* r)
{
    if(r->head >= r->tail)
        return r->head - r->tail;

    return (r->buffer.size - r->tail) + r->head;
}

