#include "mu_profile.h"
#include "mu_perf.h" // Replace with the header containing mu_time_now().
#include "mu_sync.h"

#include <stdio.h>
#include <string.h>

static MuProfileEntry g_entries[MU_PROFILE_CAPACITY];
static uint32_t g_entry_count;
static mu_spinlock g_profile_lock = { { 0u }, { 0u } };

// A scope is identified by both its function and its custom label.
// This lets one function contain multiple independently measured blocks.
static MuProfileEntry *mu_profile_find(const char *function, const char *name)
{
    for (uint32_t i = 0; i < g_entry_count; ++i) {
        MuProfileEntry *e = &g_entries[i];

        if (strcmp(e->function, function) == 0 &&
            strcmp(e->name, name) == 0)
            return e;
    }

    if (g_entry_count >= MU_PROFILE_CAPACITY)
        return NULL;

    MuProfileEntry *e = &g_entries[g_entry_count++];
    memset(e, 0, sizeof(*e));

    snprintf(e->function, sizeof(e->function), "%s", function);
    snprintf(e->name, sizeof(e->name), "%s", name);

    e->min_ns = UINT64_MAX;
    return e;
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
    mu_spinlock_lock(&g_profile_lock);
    MuProfileEntry *e = mu_profile_find(scope->function, scope->name);

    if (e) {
        e->total_ns += elapsed;
        e->last_ns = elapsed;

        if (elapsed < e->min_ns) e->min_ns = elapsed;
        if (elapsed > e->max_ns) e->max_ns = elapsed;

        ++e->calls;
    }
    mu_spinlock_unlock(&g_profile_lock);

    scope->active = false;
}

uint32_t mu_profile_count(void)
{
    mu_spinlock_lock(&g_profile_lock);
    uint32_t count = g_entry_count;
    mu_spinlock_unlock(&g_profile_lock);
    return count;
}

const MuProfileEntry *mu_profile_get(uint32_t index)
{
    mu_spinlock_lock(&g_profile_lock);
    const MuProfileEntry *entry = index < g_entry_count ? &g_entries[index] : NULL;
    mu_spinlock_unlock(&g_profile_lock);
    return entry;
}

void mu_profile_reset(void)
{
    mu_spinlock_lock(&g_profile_lock);
    memset(g_entries, 0, sizeof(g_entries));
    g_entry_count = 0;
    mu_spinlock_unlock(&g_profile_lock);
}
