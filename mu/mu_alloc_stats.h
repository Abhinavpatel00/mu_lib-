#pragma once
#ifndef MU_ALLOC_STATS_H
#define MU_ALLOC_STATS_H

/*
 * Opt-in, per-allocator heap accounting. Unlike malloc interposers, this never
 * replaces process-wide malloc/free and never depends on dlsym or linker order.
 * Every pointer must be released/reallocated through the same stats object.
 * A stats object is not internally synchronized; use one per thread or protect
 * calls with the same lock as the allocator it wraps. Keep its address stable
 * and do not copy it while any allocations made through it remain live.
 */
#include "mu_common.h"
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

MU_BEGIN_EXTERN_C

typedef void* (*mu_alloc_stats_alloc_fn)(void* user, size_t bytes);
typedef void* (*mu_alloc_stats_realloc_fn)(void* user, void* ptr, size_t bytes);
typedef void  (*mu_alloc_stats_free_fn)(void* user, void* ptr);

typedef struct mu_alloc_stats_snapshot
{
    uint64_t current_bytes;
    uint64_t peak_bytes;
    uint64_t total_bytes;
    uint64_t current_allocations;
    uint64_t peak_allocations;
    uint64_t allocation_calls;
    uint64_t realloc_calls;
    uint64_t free_calls;
    uint64_t failed_calls;
} mu_alloc_stats_snapshot;

typedef struct mu_alloc_stats
{
    mu_alloc_stats_alloc_fn alloc_fn;
    mu_alloc_stats_realloc_fn realloc_fn;
    mu_alloc_stats_free_fn free_fn;
    void* user;
    mu_alloc_stats_snapshot counters;
} mu_alloc_stats;

/* NULL callbacks select the standard C heap. Provide all three custom
 * callbacks, or none; partial callback sets are rejected (returns 0). */
MU_INLINE int mu_alloc_stats_init(mu_alloc_stats* s,
                                  mu_alloc_stats_alloc_fn alloc_fn,
                                  mu_alloc_stats_realloc_fn realloc_fn,
                                  mu_alloc_stats_free_fn free_fn,
                                  void* user)
{
    if (!s || ((alloc_fn || realloc_fn || free_fn) &&
               !(alloc_fn && realloc_fn && free_fn))) return 0;
    memset(s, 0, sizeof(*s));
    s->alloc_fn = alloc_fn;
    s->realloc_fn = realloc_fn;
    s->free_fn = free_fn;
    s->user = user;
    return 1;
}

/* Header union ensures the returned payload remains aligned for fundamental
 * C types on supported C99 platforms. Extended over-aligned types require a
 * custom allocator/API rather than this wrapper. */
typedef union mu_alloc_stats__header
{
    struct { struct mu_alloc_stats* owner; size_t size; uint64_t magic; } h;
    long double align_ld;
    void* align_ptr;
    uint64_t align_u64;
} mu_alloc_stats__header;

#define MU_ALLOC_STATS__MAGIC UINT64_C(0x6d755f616c6c6f63)

MU_INLINE uint64_t mu_alloc_stats__add_sat(uint64_t a, uint64_t b)
{
    return UINT64_MAX-a < b ? UINT64_MAX : a+b;
}
MU_INLINE void* mu_alloc_stats__base_alloc(mu_alloc_stats* s,size_t n)
{return s->alloc_fn?s->alloc_fn(s->user,n):malloc(n);}
MU_INLINE void* mu_alloc_stats__base_realloc(mu_alloc_stats* s,void* p,size_t n)
{return s->realloc_fn?s->realloc_fn(s->user,p,n):realloc(p,n);}
MU_INLINE void mu_alloc_stats__base_free(mu_alloc_stats* s,void* p)
{if(s->free_fn)s->free_fn(s->user,p);else free(p);}

MU_INLINE void* mu_alloc_stats_alloc(mu_alloc_stats* s,size_t size)
{
    mu_alloc_stats__header* h;
    size_t total;
    if(!s)return NULL;
    if(size==0)return NULL;
    if(size>SIZE_MAX-sizeof(*h) || s->counters.current_bytes>UINT64_MAX-(uint64_t)size || s->counters.current_allocations==UINT64_MAX)
    {s->counters.failed_calls=mu_alloc_stats__add_sat(s->counters.failed_calls,1);return NULL;}
    total=sizeof(*h)+size;
    h=(mu_alloc_stats__header*)mu_alloc_stats__base_alloc(s,total);
    if(!h){s->counters.failed_calls=mu_alloc_stats__add_sat(s->counters.failed_calls,1);return NULL;}
    h->h.owner=s;h->h.size=size;h->h.magic=MU_ALLOC_STATS__MAGIC;
    s->counters.current_bytes=mu_alloc_stats__add_sat(s->counters.current_bytes,(uint64_t)size);
    s->counters.total_bytes=mu_alloc_stats__add_sat(s->counters.total_bytes,(uint64_t)size);
    s->counters.current_allocations=mu_alloc_stats__add_sat(s->counters.current_allocations,1);
    s->counters.allocation_calls=mu_alloc_stats__add_sat(s->counters.allocation_calls,1);
    if(s->counters.current_bytes>s->counters.peak_bytes)s->counters.peak_bytes=s->counters.current_bytes;
    if(s->counters.current_allocations>s->counters.peak_allocations)s->counters.peak_allocations=s->counters.current_allocations;
    return (void*)(h+1);
}

MU_INLINE void* mu_alloc_stats_calloc(mu_alloc_stats* s,size_t count,size_t size)
{
    size_t n;
    void* p;
    if(size && count>SIZE_MAX/size)
    {if(s)s->counters.failed_calls=mu_alloc_stats__add_sat(s->counters.failed_calls,1);return NULL;}
    n=count*size;
    if(n==0)return NULL;
    p=mu_alloc_stats_alloc(s,n);
    if(p)memset(p,0,n);
    return p;
}

MU_INLINE void mu_alloc_stats_free(mu_alloc_stats* s,void* ptr)
{
    mu_alloc_stats__header* h;
    size_t size;
    if(!ptr)return;
    if(!s)return;
    h=((mu_alloc_stats__header*)ptr)-1;
    MU_ASSERT(h->h.magic==MU_ALLOC_STATS__MAGIC && h->h.owner==s);
    if(h->h.magic!=MU_ALLOC_STATS__MAGIC || h->h.owner!=s)return;
    size=h->h.size;
    h->h.magic=0;
    s->counters.current_bytes-=size;
    if(s->counters.current_allocations)s->counters.current_allocations--;
    s->counters.free_calls=mu_alloc_stats__add_sat(s->counters.free_calls,1);
    mu_alloc_stats__base_free(s,h);
}

/* realloc(NULL,n) behaves as alloc(n); realloc(p,0) frees p and returns NULL.
 * On allocation failure, p remains valid and all live/peak counters are kept. */
MU_INLINE void* mu_alloc_stats_realloc(mu_alloc_stats* s,void* ptr,size_t size)
{
    mu_alloc_stats__header* h;
    mu_alloc_stats__header* nh;
    size_t old_size,total;
    if(!s)return NULL;
    if(!ptr)return mu_alloc_stats_alloc(s,size);
    s->counters.realloc_calls=mu_alloc_stats__add_sat(s->counters.realloc_calls,1);
    if(size==0){mu_alloc_stats_free(s,ptr);return NULL;}
    h=((mu_alloc_stats__header*)ptr)-1;
    MU_ASSERT(h->h.magic==MU_ALLOC_STATS__MAGIC && h->h.owner==s);
    if(h->h.magic!=MU_ALLOC_STATS__MAGIC || h->h.owner!=s)return NULL;
    old_size=h->h.size;
    if(size>SIZE_MAX-sizeof(*h) || (size>old_size && s->counters.current_bytes>UINT64_MAX-(uint64_t)(size-old_size)))
    {s->counters.failed_calls=mu_alloc_stats__add_sat(s->counters.failed_calls,1);return NULL;}
    total=sizeof(*h)+size;
    nh=(mu_alloc_stats__header*)mu_alloc_stats__base_realloc(s,h,total);
    if(!nh){s->counters.failed_calls=mu_alloc_stats__add_sat(s->counters.failed_calls,1);return NULL;}
    nh->h.owner=s;nh->h.size=size;nh->h.magic=MU_ALLOC_STATS__MAGIC;
    if(size>=old_size)s->counters.current_bytes=mu_alloc_stats__add_sat(s->counters.current_bytes,(uint64_t)(size-old_size));
    else s->counters.current_bytes-=(uint64_t)(old_size-size);
    s->counters.total_bytes=mu_alloc_stats__add_sat(s->counters.total_bytes,(uint64_t)size);
    if(s->counters.current_bytes>s->counters.peak_bytes)s->counters.peak_bytes=s->counters.current_bytes;
    return (void*)(nh+1);
}

MU_INLINE mu_alloc_stats_snapshot mu_alloc_stats_get(const mu_alloc_stats* s)
{
    mu_alloc_stats_snapshot zero;
    memset(&zero,0,sizeof(zero));
    return s?s->counters:zero;
}
MU_INLINE void mu_alloc_stats_reset_peak(mu_alloc_stats* s)
{
    if(s){s->counters.peak_bytes=s->counters.current_bytes;s->counters.peak_allocations=s->counters.current_allocations;}
}
MU_INLINE void mu_alloc_stats_reset_cumulative(mu_alloc_stats* s)
{
    if(s){s->counters.total_bytes=0;s->counters.allocation_calls=0;s->counters.realloc_calls=0;s->counters.free_calls=0;s->counters.failed_calls=0;}
}

#undef MU_ALLOC_STATS__MAGIC
MU_END_EXTERN_C
#endif /* MU_ALLOC_STATS_H */
