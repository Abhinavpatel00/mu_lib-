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

typedef struct MU_ALIGN(MU_CACHE_LINE_SIZE) MuProfileTraceSlot {
    mu_atomic32_t       stamp; /* odd = writing, even (ticket * 2 + 2) = committed */
    uint32_t            tid;
    uint64_t            start_ns;
    uint64_t            dur_ns;
    uint64_t            tsc_delta;
    char                name[32];
} MuProfileTraceSlot;

MU_STATIC_ASSERT(sizeof(MuProfileTraceSlot) == 64u, "MuProfileTraceSlot must be 64 bytes");

static MuProfileTraceSlot g_trace_ring[MU_PROFILE_TRACE_CAP];
static mu_atomic32_t      g_trace_write_seq = { 0u };
static mu_atomic32_t      g_trace_tid_alloc = { 1u };
#if MU_HAS_THREAD_LOCAL
static MU_THREAD_LOCAL uint32_t t_trace_tid = 0u;
#endif

static uint32_t mu_profile__current_tid(void)
{
#if MU_HAS_THREAD_LOCAL
    if (MU_UNLIKELY(t_trace_tid == 0u))
        t_trace_tid = mu_atomic32_fetch_add(&g_trace_tid_alloc, 1u);
    return t_trace_tid;
#else
    return 1u;
#endif
}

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
        .function  = function,
        .name      = name,
        .start_ns  = mu_time_now(),
        .start_tsc = 0ull,
        .active    = true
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

MuProfileScope mu_profile_trace_begin(const char *function, const char *name)
{
    MuProfileScope scope = {
        .function  = function,
        .name      = name,
        .start_ns  = mu_time_now(),
        .start_tsc = mu_perf_rdtsc(),
        .active    = true
    };
    return scope;
}

void mu_profile_trace_end(MuProfileScope *scope)
{
    if (!scope || !scope->active)
        return;

    uint64_t end_ns  = mu_time_now();
    uint64_t end_tsc = mu_perf_rdtsc();
    uint64_t dur_ns  = (end_ns >= scope->start_ns) ? (end_ns - scope->start_ns) : 0ull;
    uint64_t tsc_d   = (end_tsc >= scope->start_tsc) ? (end_tsc - scope->start_tsc) : 0ull;

    uint32_t ticket = mu_atomic32_fetch_add(&g_trace_write_seq, 1u);
    uint32_t idx    = ticket & (MU_PROFILE_TRACE_CAP - 1u);
    MuProfileTraceSlot *slot = &g_trace_ring[idx];

    /* Odd stamp signals active write so lock-free readers retry torn slots. */
    uint32_t lap_odd = (ticket * 2u) + 1u;
    mu_atomic32_store_release(&slot->stamp, lap_odd);
    slot->tid       = mu_profile__current_tid();
    slot->start_ns  = scope->start_ns;
    slot->dur_ns    = dur_ns;
    slot->tsc_delta = tsc_d;

    const char *src = (scope->name && scope->name[0]) ? scope->name
                    : (scope->function ? scope->function : "");
    size_t len = strlen(src);
    if (len >= sizeof(slot->name))
        len = sizeof(slot->name) - 1u;
    if (len > 0u)
        memcpy(slot->name, src, len);
    slot->name[len] = '\0';

    mu_atomic32_store_release(&slot->stamp, lap_odd + 1u);
    mu_profile_end(scope);
}

uint32_t mu_profile_trace_count(void)
{
    uint32_t total = mu_atomic32_load_acquire(&g_trace_write_seq);
    return (total < MU_PROFILE_TRACE_CAP) ? total : MU_PROFILE_TRACE_CAP;
}

bool mu_profile_trace_get(uint32_t index, MuProfileTraceEvent *out_event)
{
    if (!out_event)
        return false;
    uint32_t total = mu_atomic32_load_acquire(&g_trace_write_seq);
    uint32_t count = (total < MU_PROFILE_TRACE_CAP) ? total : MU_PROFILE_TRACE_CAP;
    if (index >= count)
        return false;

    uint32_t oldest = (total > MU_PROFILE_TRACE_CAP) ? (total - MU_PROFILE_TRACE_CAP) : 0u;
    uint32_t ticket = oldest + index;
    MuProfileTraceSlot *slot = &g_trace_ring[ticket & (MU_PROFILE_TRACE_CAP - 1u)];

    for (uint32_t tries = 0u; tries < 64u; ++tries)
    {
        uint32_t s1 = mu_atomic32_load_acquire(&slot->stamp);
        if ((s1 & 1u) != 0u || s1 == 0u)
        {
            mu_cpu_relax();
            continue;
        }
        MuProfileTraceEvent ev;
        memcpy(ev.name, slot->name, sizeof(ev.name));
        ev.start_ns  = slot->start_ns;
        ev.dur_ns    = slot->dur_ns;
        ev.tsc_delta = slot->tsc_delta;
        ev.tid       = slot->tid;
        ev.seq       = ticket;
        uint32_t s2  = mu_atomic32_load_acquire(&slot->stamp);
        if (s1 == s2)
        {
            *out_event = ev;
            return true;
        }
    }
    return false;
}

void mu_profile_trace_clear(void)
{
    mu_atomic32_store_release(&g_trace_write_seq, 0u);
    for (uint32_t i = 0u; i < MU_PROFILE_TRACE_CAP; ++i)
        mu_atomic32_store_release(&g_trace_ring[i].stamp, 0u);
}

static void mu_profile__write_json_escaped(FILE *fp, const char *s)
{
    for (const unsigned char *p = (const unsigned char *)s; *p; ++p)
    {
        unsigned char c = *p;
        if (c == '"' || c == '\\')
            fputc('\\', fp), fputc((int)c, fp);
        else if (c < 0x20u)
            fprintf(fp, "\\u%04x", (unsigned)c);
        else
            fputc((int)c, fp);
    }
}

bool mu_profile_export_chrome_json(const char *path)
{
    if (!path)
        return false;
    FILE *fp = fopen(path, "wb");
    if (!fp)
        return false;

    uint32_t cnt = mu_profile_trace_count();
    uint64_t base_ns = 0ull;
    MuProfileTraceEvent first_ev;
    if (cnt > 0u && mu_profile_trace_get(0u, &first_ev))
        base_ns = first_ev.start_ns;

    fprintf(fp, "{\"traceEvents\":[");
    bool need_comma = false;
    for (uint32_t i = 0u; i < cnt; ++i)
    {
        MuProfileTraceEvent ev;
        if (!mu_profile_trace_get(i, &ev))
            continue;
        uint64_t rel_ns = (ev.start_ns >= base_ns) ? (ev.start_ns - base_ns) : 0ull;
        double ts_us    = (double)rel_ns / 1000.0;
        double dur_us   = (double)ev.dur_ns / 1000.0;
        if (need_comma)
            fputc(',', fp);
        fprintf(fp, "{\"name\":\"");
        mu_profile__write_json_escaped(fp, ev.name);
        fprintf(fp, "\",\"cat\":\"mu\",\"ph\":\"X\",\"ts\":%.3f,\"dur\":%.3f,\"pid\":1,\"tid\":%u,\"args\":{\"tsc\":%llu}}",
                ts_us, dur_us, ev.tid, (unsigned long long)ev.tsc_delta);
        need_comma = true;
    }
    fprintf(fp, "]}\n");
    fclose(fp);
    return true;
}
