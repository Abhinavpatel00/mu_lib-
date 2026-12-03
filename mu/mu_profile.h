#pragma once

#include "mu_common.h"
#include <stdbool.h>
#include <stdint.h>

MU_BEGIN_EXTERN_C

#define MU_PROFILE_CAPACITY     256
#define MU_PROFILE_NAME_LEN     64
#define MU_PROFILE_FUNCTION_LEN 96
#ifndef MU_PROFILE_TRACE_CAP
#  define MU_PROFILE_TRACE_CAP  4096u
#endif
MU_STATIC_ASSERT((MU_PROFILE_TRACE_CAP & (MU_PROFILE_TRACE_CAP - 1u)) == 0u,
                 "MU_PROFILE_TRACE_CAP must be a power of two");

typedef struct MuProfileEntry {
    char function[MU_PROFILE_FUNCTION_LEN];
    char name[MU_PROFILE_NAME_LEN];

    uint64_t total_ns;
    uint64_t min_ns;
    uint64_t max_ns;
    uint64_t last_ns;
    uint32_t calls;
} MuProfileEntry;

typedef struct MuProfileScope {
    const char *function;
    const char *name;
    uint64_t start_ns;
    uint64_t start_tsc;
    bool active;
} MuProfileScope;

typedef struct MU_ALIGN(MU_CACHE_LINE_SIZE) MuProfileTraceEvent {
    char     name[32];
    uint64_t start_ns;
    uint64_t dur_ns;
    uint64_t tsc_delta;
    uint32_t tid;
    uint32_t seq;
} MuProfileTraceEvent;

MU_STATIC_ASSERT(sizeof(MuProfileTraceEvent) == 64u, "MuProfileTraceEvent must be 64 bytes");

// Implemented once in mu_profile.c.
MuProfileScope mu_profile_begin(const char *function, const char *name);
void mu_profile_end(MuProfileScope *scope);

uint32_t mu_profile_count(void);
const MuProfileEntry *mu_profile_get(uint32_t index);
void mu_profile_reset(void);

/* Lock-free bounded timeline trace ring + Chrome JSON / Perfetto export. */
MuProfileScope mu_profile_trace_begin(const char *function, const char *name);
void mu_profile_trace_end(MuProfileScope *scope);
uint32_t mu_profile_trace_count(void);
bool mu_profile_trace_get(uint32_t index, MuProfileTraceEvent *out_event);
void mu_profile_trace_clear(void);
bool mu_profile_export_chrome_json(const char *path);

// Usage: MU_TIMER("Camera update") { ... }
// The for-loop's final expression records the elapsed time.
#define MU_TIMER(name) \
    for (MuProfileScope _mu_scope = mu_profile_begin(__func__, name); \
         _mu_scope.active; \
         mu_profile_end(&_mu_scope))

#define MU_TRACE_SCOPE(name) \
    for (MuProfileScope _mu_tscope = mu_profile_trace_begin(__func__, name); \
         _mu_tscope.active; \
         mu_profile_trace_end(&_mu_tscope))

MU_END_EXTERN_C
