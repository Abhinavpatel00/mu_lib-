#pragma once
#ifndef MU_DEBUG_STOMP_H
#define MU_DEBUG_STOMP_H

/* ---------------------------------------------------------------------------
 * mu_debug_stomp — guard-page stomp allocator built on mu_vm.h.
 *
 * WHY
 * ---
 * Heap corruption (1-byte buffer overruns, underruns, use-after-free) is
 * notoriously silent in standard allocators. A stomp allocator places every
 * allocation flush against an inaccessible guard page (PROT_NONE /
 * PAGE_NOACCESS) so an out-of-bounds access or use-after-free traps
 * immediately at the exact faulting instruction.
 *
 * MODES
 * -----
 *   - MU_STOMP_OVERRUN  (default): end of payload is flush with a trailing
 *     guard page. Catches buffer overruns immediately.
 *   - MU_STOMP_UNDERRUN: start of payload is flush with a leading guard page.
 *     Catches buffer underruns immediately.
 *
 * QUARANTINE
 * ----------
 *   - quarantine = false (default): unmaps pages on free() (OS returns VA,
 *     immediate access faults unless OS reuses the address later).
 *   - quarantine = true: marks pages PROT_NONE / PAGE_NOACCESS and leaks VA
 *     without unmapping, guaranteeing use-after-free faults never alias.
 *
 * Standalone usage AND mu_blk.h vtable adapter are both provided.
 * --------------------------------------------------------------------------- */

#include "mu_common.h"
#include "mu_vm.h"
#include "mu_blk.h"
#include <string.h>

MU_BEGIN_EXTERN_C

typedef enum mu_stomp_mode
{
    MU_STOMP_OVERRUN  = 0,
    MU_STOMP_UNDERRUN = 1
} mu_stomp_mode;

typedef struct mu_debug_stomp
{
    mu_stomp_mode mode;
    bool          quarantine;
    uint64_t      live_allocs;
    uint64_t      live_bytes;
} mu_debug_stomp;

typedef struct mu_stomp__hdr
{
    void*    base;
    size_t   total_reserved;
    size_t   payload_size;
    uint32_t align;
    uint32_t magic;
} mu_stomp__hdr;

#define MU_STOMP__MAGIC UINT32_C(0x53544D50) /* "STMP" */

MU_INLINE void mu_debug_stomp_init(mu_debug_stomp* s, mu_stomp_mode mode, bool quarantine)
{
    if (!s)
        return;
    s->mode        = mode;
    s->quarantine  = quarantine;
    s->live_allocs = 0u;
    s->live_bytes  = 0u;
}

MU_INLINE bool mu_stomp__protect_none(void* addr, size_t bytes)
{
#if MU_VM_WINDOWS
    DWORD old_prot = 0;
    return VirtualProtect(addr, bytes, PAGE_NOACCESS, &old_prot) != 0;
#elif MU_VM_AVAILABLE
    return mprotect(addr, bytes, PROT_NONE) == 0;
#else
    (void)addr;
    (void)bytes;
    return false;
#endif
}

MU_INLINE bool mu_stomp__protect_rw(void* addr, size_t bytes)
{
#if MU_VM_WINDOWS
    return VirtualAlloc(addr, bytes, MEM_COMMIT, PAGE_READWRITE) != NULL;
#elif MU_VM_AVAILABLE
    return mprotect(addr, bytes, PROT_READ | PROT_WRITE) == 0;
#else
    (void)addr;
    (void)bytes;
    return false;
#endif
}

MU_INLINE void* mu_stomp__reserve_raw(size_t total_bytes)
{
#if MU_VM_WINDOWS
    return VirtualAlloc(NULL, total_bytes, MEM_RESERVE, PAGE_NOACCESS);
#elif MU_VM_AVAILABLE
#  if defined(MAP_NORESERVE)
    const int flags = MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE;
#  else
    const int flags = MAP_PRIVATE | MAP_ANONYMOUS;
#  endif
    void* p = mmap(NULL, total_bytes, PROT_NONE, flags, -1, 0);
    return (p == MAP_FAILED) ? NULL : p;
#else
    (void)total_bytes;
    return NULL;
#endif
}

MU_INLINE void mu_stomp__release_raw(void* base, size_t total_bytes)
{
#if MU_VM_WINDOWS
    (void)total_bytes;
    VirtualFree(base, 0, MEM_RELEASE);
#elif MU_VM_AVAILABLE
    munmap(base, total_bytes);
#else
    (void)base;
    (void)total_bytes;
#endif
}

MU_INLINE void* mu_debug_stomp_alloc(mu_debug_stomp* s, size_t size, uint32_t align)
{
    if (!mu_vm_available() || size == 0u)
        return NULL;

    const size_t ps = mu_vm_page_size();
    uint32_t eff_align = (align == 0u) ? (uint32_t)sizeof(void*) : align;
    if ((eff_align & (eff_align - 1u)) != 0u || (size_t)eff_align > ps)
        return NULL;

    mu_stomp_mode mode = s ? s->mode : MU_STOMP_OVERRUN;
    uint8_t* user_ptr = NULL;
    mu_stomp__hdr hdr;
    memset(&hdr, 0, sizeof(hdr));
    hdr.payload_size = size;
    hdr.align        = eff_align;
    hdr.magic        = MU_STOMP__MAGIC;

    if (mode == MU_STOMP_OVERRUN)
    {
        /* [ RW payload_bytes ][ PROT_NONE guard page (ps) ] */
        size_t need = size + sizeof(mu_stomp__hdr) + (size_t)(eff_align - 1u);
        size_t payload_bytes = mu_vm_round_up(need);
        size_t total = payload_bytes + ps;

        uint8_t* base = (uint8_t*)mu_stomp__reserve_raw(total);
        if (!base)
            return NULL;
        if (!mu_stomp__protect_rw(base, payload_bytes))
        {
            mu_stomp__release_raw(base, total);
            return NULL;
        }

        uintptr_t raw_end = (uintptr_t)(base + payload_bytes - size);
        uintptr_t aligned = raw_end & ~((uintptr_t)eff_align - 1u);
        user_ptr = (uint8_t*)aligned;

        hdr.base           = base;
        hdr.total_reserved = total;
        memcpy(user_ptr - sizeof(hdr), &hdr, sizeof(hdr));
    }
    else
    {
        /* [ RW meta page (ps) ][ PROT_NONE guard page (ps) ][ RW payload_bytes ] */
        size_t payload_bytes = mu_vm_round_up(size);
        size_t total = 2u * ps + payload_bytes;

        uint8_t* base = (uint8_t*)mu_stomp__reserve_raw(total);
        if (!base)
            return NULL;
        if (!mu_stomp__protect_rw(base, ps) || !mu_stomp__protect_rw(base + 2u * ps, payload_bytes))
        {
            mu_stomp__release_raw(base, total);
            return NULL;
        }

        user_ptr           = base + 2u * ps;
        hdr.base           = base;
        hdr.total_reserved = total;
        memcpy(base, &hdr, sizeof(hdr));
    }

    if (s)
    {
        s->live_allocs += 1u;
        s->live_bytes  += (uint64_t)size;
    }
    return (void*)user_ptr;
}

MU_INLINE bool mu_stomp__read_hdr(mu_debug_stomp* s, void* ptr, mu_stomp__hdr* out_hdr)
{
    if (!ptr || !out_hdr)
        return false;
    const size_t ps = mu_vm_page_size();
    mu_stomp_mode mode = s ? s->mode : MU_STOMP_OVERRUN;
    const uint8_t* src = (mode == MU_STOMP_OVERRUN)
        ? ((const uint8_t*)ptr - sizeof(mu_stomp__hdr))
        : ((const uint8_t*)ptr - 2u * ps);

    memcpy(out_hdr, src, sizeof(*out_hdr));
    return out_hdr->magic == MU_STOMP__MAGIC;
}

MU_INLINE void mu_debug_stomp_free(mu_debug_stomp* s, void* ptr)
{
    if (!ptr)
        return;

    mu_stomp__hdr hdr;
    if (!mu_stomp__read_hdr(s, ptr, &hdr))
    {
        MU_ASSERT(0 && "mu_debug_stomp_free: invalid or already-freed pointer");
        return;
    }

    if (s)
    {
        if (s->live_allocs > 0u)
            s->live_allocs -= 1u;
        if (s->live_bytes >= (uint64_t)hdr.payload_size)
            s->live_bytes -= (uint64_t)hdr.payload_size;
        else
            s->live_bytes = 0u;
    }

    /* Clear magic before unmapping/quarantining. */
    hdr.magic = 0u;
    if (!s || s->mode == MU_STOMP_OVERRUN)
        memcpy((uint8_t*)ptr - sizeof(hdr), &hdr, sizeof(hdr));
    else
        memcpy(hdr.base, &hdr, sizeof(hdr));

    if (s && s->quarantine)
        mu_stomp__protect_none(hdr.base, hdr.total_reserved);
    else
        mu_stomp__release_raw(hdr.base, hdr.total_reserved);
}

/* ---------------- mu_blk.h VTable Adapter ---------------- */

MU_INLINE mu_blk mu_stomp__blk_alloc(void* ctx, uint64_t size, uint32_t align, uint8_t alloc_id)
{
    mu_blk b = MU_BLK_EMPTY;
    if (size == 0u || size > (uint64_t)SIZE_MAX)
        return b;
    void* p = mu_debug_stomp_alloc((mu_debug_stomp*)ctx, (size_t)size, align);
    if (!p)
        return b;
    b.as.ptr   = p;
    b.size     = size;
    b.align    = (align == 0u) ? (uint32_t)sizeof(void*) : align;
    b.alloc_id = alloc_id;
    return b;
}

MU_INLINE void mu_stomp__blk_free(void* ctx, mu_blk* blk)
{
    if (!blk || !blk->as.ptr)
        return;
    mu_debug_stomp_free((mu_debug_stomp*)ctx, blk->as.ptr);
}

MU_INLINE uint8_t mu_debug_stomp_register(mu_debug_stomp* s, mu_blk_registry* reg)
{
    if (!reg)
        reg = mu_blk_default_registry();
    mu_blk_vtable vt;
    vt.alloc_fn   = mu_stomp__blk_alloc;
    vt.realloc_fn = NULL; /* fallback alloc + memcpy + free always catches OOB on old & new */
    vt.free_fn    = mu_stomp__blk_free;
    vt.ctx        = s;
    return mu_blk_register(reg, &vt);
}

MU_END_EXTERN_C

#endif /* MU_DEBUG_STOMP_H */
