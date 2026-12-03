#include "mu_profile.h"
#include "mu_perf.h"
#include "mu_sync.h"
#include "mu_atomic.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if !defined(_WIN32)
#  include <pthread.h>
#endif

/* Wait-free per-thread profiling storage:
 * - Zero mutex acquisition and zero strcmp() on hot string-literal scopes.
 * - Each thread records into its own open-addressed hash table (512 slots,
 *   pointer-identity fast path with string-compare fallback for dynamic names).
 * - mu_profile_count() / mu_profile_get() merge all live + retired threads
 *   under g_registry_lock only when reporting.
 */

#define MU_PROFILE_HASH_CAP  512u
#define MU_PROFILE_HASH_MASK (MU_PROFILE_HASH_CAP - 1u)

typedef struct MuProfileSlot {
    const char    *fn_ptr;
    const char    *name_ptr;
    MuProfileEntry entry;
    uint32_t       hash;
    uint8_t        occupied;
} MuProfileSlot;

typedef struct MU_ALIGN(MU_CACHE_LINE_SIZE) MuProfileThread {
    MuProfileSlot          slots[MU_PROFILE_HASH_CAP];
    uint16_t               used_indices[MU_PROFILE_CAPACITY];
    uint32_t               used_count;
    uint32_t               epoch;
    struct MuProfileThread *next;
} MuProfileThread;

static mu_spinlock      g_registry_lock; /* zero-initialized static storage */
static mu_atomic32_t    g_epoch = { 0u };
static MuProfileThread *g_threads;
static MuProfileEntry   g_retired[MU_PROFILE_CAPACITY];
static uint32_t         g_retired_count;
static uint32_t         g_retired_epoch;
static MuProfileEntry   g_merged[MU_PROFILE_CAPACITY];
static uint32_t         g_merged_count;

#if !defined(_WIN32)
static pthread_key_t    g_tls_key;
static pthread_once_t   g_tls_once = PTHREAD_ONCE_INIT;
#endif

#if MU_HAS_THREAD_LOCAL
static MU_THREAD_LOCAL MuProfileThread *t_profile_tls;
#endif

MU_INLINE uint32_t mu_profile__hash_str(const char *s)
{
    uint32_t h = 2166136261u;
    if (!s)
        return h;
    while (*s)
    {
        h ^= (uint8_t)*s++;
        h *= 16777619u;
    }
    return h;
}

MU_INLINE uint32_t mu_profile__hash_pair(const char *fn, const char *name)
{
    uint32_t h = mu_profile__hash_str(fn);
    h ^= mu_profile__hash_str(name) + 0x9e3779b9u + (h << 6) + (h >> 2);
    return h ? h : 1u;
}

static void mu_profile__merge_entry(MuProfileEntry *dst, uint32_t *dst_count,
                                    const MuProfileEntry *src)
{
    for (uint32_t i = 0; i < *dst_count; ++i)
    {
        MuProfileEntry *e = &dst[i];
        if (strcmp(e->function, src->function) == 0 &&
            strcmp(e->name, src->name) == 0)
        {
            e->total_ns += src->total_ns;
            e->last_ns   = src->last_ns;
            if (src->min_ns < e->min_ns) e->min_ns = src->min_ns;
            if (src->max_ns > e->max_ns) e->max_ns = src->max_ns;
            e->calls    += src->calls;
            return;
        }
    }

    if (*dst_count >= MU_PROFILE_CAPACITY)
        return;

    dst[*dst_count] = *src;
    ++(*dst_count);
}

#if !defined(_WIN32)
static void mu_profile__thread_destructor(void *ptr)
{
    MuProfileThread *tls = (MuProfileThread *)ptr;
    if (!tls)
        return;

    mu_spinlock_lock(&g_registry_lock);

    MuProfileThread **pp = &g_threads;
    while (*pp)
    {
        if (*pp == tls)
        {
            *pp = tls->next;
            break;
        }
        pp = &(*pp)->next;
    }

    uint32_t cur_epoch = mu_atomic32_load_acquire(&g_epoch);
    if (tls->epoch == cur_epoch)
    {
        if (g_retired_epoch != cur_epoch)
        {
            memset(g_retired, 0, sizeof(g_retired));
            g_retired_count = 0;
            g_retired_epoch = cur_epoch;
        }
        for (uint32_t i = 0; i < tls->used_count; ++i)
            mu_profile__merge_entry(g_retired, &g_retired_count,
                                    &tls->slots[tls->used_indices[i]].entry);
    }

    mu_spinlock_unlock(&g_registry_lock);

    MU_ALIGNED_FREE(tls);
}

static void mu_profile__init_tls_key(void)
{
    (void)pthread_key_create(&g_tls_key, mu_profile__thread_destructor);
}
#endif

static MuProfileThread *mu_profile__get_tls(void)
{
#if MU_HAS_THREAD_LOCAL
    MuProfileThread *tls = t_profile_tls;
    if (MU_UNLIKELY(!tls))
    {
        tls = (MuProfileThread *)MU_ALIGNED_MALLOC(sizeof(MuProfileThread), MU_CACHE_LINE_SIZE);
        if (!tls)
            return NULL;
        memset(tls, 0, sizeof(*tls));
        tls->epoch = mu_atomic32_load_acquire(&g_epoch);

        mu_spinlock_lock(&g_registry_lock);
        tls->next = g_threads;
        g_threads = tls;
        mu_spinlock_unlock(&g_registry_lock);

#  if !defined(_WIN32)
        (void)pthread_once(&g_tls_once, mu_profile__init_tls_key);
        (void)pthread_setspecific(g_tls_key, tls);
#  endif
        t_profile_tls = tls;
    }

    uint32_t cur_epoch = mu_atomic32_load_acquire(&g_epoch);
    if (MU_UNLIKELY(tls->epoch != cur_epoch))
    {
        memset(tls->slots, 0, sizeof(tls->slots));
        tls->used_count = 0;
        tls->epoch      = cur_epoch;
    }
    return tls;
#else
    return NULL;
#endif
}

static MuProfileEntry *mu_profile__find_tls(MuProfileThread *tls,
                                            const char *function,
                                            const char *name)
{
    const char *fn = function ? function : "";
    const char *nm = name ? name : "";
    uint32_t    h  = mu_profile__hash_pair(fn, nm);
    uint32_t    idx = h & MU_PROFILE_HASH_MASK;

    for (uint32_t probe = 0; probe < MU_PROFILE_HASH_CAP; ++probe)
    {
        MuProfileSlot *slot = &tls->slots[idx];
        if (!slot->occupied)
        {
            if (tls->used_count >= MU_PROFILE_CAPACITY)
                return NULL;

            slot->occupied = 1u;
            slot->hash     = h;
            slot->fn_ptr   = fn;
            slot->name_ptr = nm;
            memset(&slot->entry, 0, sizeof(slot->entry));
            snprintf(slot->entry.function, sizeof(slot->entry.function), "%s", fn);
            snprintf(slot->entry.name, sizeof(slot->entry.name), "%s", nm);
            slot->entry.min_ns = UINT64_MAX;
            tls->used_indices[tls->used_count++] = (uint16_t)idx;
            return &slot->entry;
        }

        /* Fast path: identical literal pointers match in two pointer compares. */
        if (slot->fn_ptr == fn && slot->name_ptr == nm)
            return &slot->entry;

        if (slot->hash == h &&
            strcmp(slot->entry.function, fn) == 0 &&
            strcmp(slot->entry.name, nm) == 0)
        {
            slot->fn_ptr   = fn;
            slot->name_ptr = nm;
            return &slot->entry;
        }

        idx = (idx + 1u) & MU_PROFILE_HASH_MASK;
    }

    return NULL;
}

static void mu_profile__rebuild_merged_locked(void)
{
    uint32_t cur_epoch = mu_atomic32_load_acquire(&g_epoch);

    memset(g_merged, 0, sizeof(g_merged));
    g_merged_count = 0;

    if (g_retired_epoch == cur_epoch)
    {
        for (uint32_t i = 0; i < g_retired_count; ++i)
            mu_profile__merge_entry(g_merged, &g_merged_count, &g_retired[i]);
    }

    for (MuProfileThread *t = g_threads; t != NULL; t = t->next)
    {
        if (t->epoch != cur_epoch)
            continue;
        for (uint32_t i = 0; i < t->used_count; ++i)
            mu_profile__merge_entry(g_merged, &g_merged_count,
                                    &t->slots[t->used_indices[i]].entry);
    }
}

MuProfileScope mu_profile_begin(const char *function, const char *name)
{
    MuProfileScope scope = {
        .function = function,
        .name     = name,
        .start_ns = mu_time_now(),
        .active   = true
    };

    return scope;
}

void mu_profile_end(MuProfileScope *scope)
{
    if (!scope || !scope->active)
        return;

    const uint64_t elapsed = mu_time_now() - scope->start_ns;
    MuProfileThread *tls   = mu_profile__get_tls();
    MuProfileEntry  *e     = tls ? mu_profile__find_tls(tls, scope->function, scope->name) : NULL;

    if (e)
    {
        e->total_ns += elapsed;
        e->last_ns   = elapsed;
        if (elapsed < e->min_ns) e->min_ns = elapsed;
        if (elapsed > e->max_ns) e->max_ns = elapsed;
        ++e->calls;
    }
    else if (!tls)
    {
        /* Non-TLS fallback */
        MuProfileEntry tmp;
        memset(&tmp, 0, sizeof(tmp));
        snprintf(tmp.function, sizeof(tmp.function), "%s", scope->function ? scope->function : "");
        snprintf(tmp.name, sizeof(tmp.name), "%s", scope->name ? scope->name : "");
        tmp.total_ns = elapsed;
        tmp.min_ns   = elapsed;
        tmp.max_ns   = elapsed;
        tmp.last_ns  = elapsed;
        tmp.calls    = 1u;
        mu_spinlock_lock(&g_registry_lock);
        uint32_t cur_epoch = mu_atomic32_load_acquire(&g_epoch);
        if (g_retired_epoch != cur_epoch)
        {
            memset(g_retired, 0, sizeof(g_retired));
            g_retired_count = 0;
            g_retired_epoch = cur_epoch;
        }
        mu_profile__merge_entry(g_retired, &g_retired_count, &tmp);
        mu_spinlock_unlock(&g_registry_lock);
    }

    scope->active = false;
}

uint32_t mu_profile_count(void)
{
    mu_spinlock_lock(&g_registry_lock);
    mu_profile__rebuild_merged_locked();
    uint32_t count = g_merged_count;
    mu_spinlock_unlock(&g_registry_lock);
    return count;
}

const MuProfileEntry *mu_profile_get(uint32_t index)
{
    mu_spinlock_lock(&g_registry_lock);
    mu_profile__rebuild_merged_locked();
    const MuProfileEntry *entry = (index < g_merged_count) ? &g_merged[index] : NULL;
    mu_spinlock_unlock(&g_registry_lock);
    return entry;
}

void mu_profile_reset(void)
{
    mu_spinlock_lock(&g_registry_lock);
    uint32_t next_epoch = mu_atomic32_load_relaxed(&g_epoch) + 1u;
    (void)mu_atomic32_exchange(&g_epoch, next_epoch);
    memset(g_retired, 0, sizeof(g_retired));
    g_retired_count = 0;
    g_retired_epoch = next_epoch;
    memset(g_merged, 0, sizeof(g_merged));
    g_merged_count  = 0;
    mu_spinlock_unlock(&g_registry_lock);
}
