# `mu/mu_alloc_stats.h` — opt-in allocation accounting

`mu_alloc_stats` wraps an allocator per context and reports live/peak bytes,
peak live allocations, cumulative requested bytes, allocation/reallocation/free
calls, and failures. It never replaces process-wide `malloc`/`free`; no dynamic
loader, linker ordering, hidden bookkeeping for unrelated allocations, or
instrumentation of allocations made outside its explicit API.

```c
#include "mu/mu_alloc_stats.h"

mu_alloc_stats stats;
mu_alloc_stats_init(&stats, NULL, NULL, NULL, NULL); /* standard C heap */
void* p = mu_alloc_stats_calloc(&stats, 32, sizeof(float));
mu_alloc_stats_snapshot s = mu_alloc_stats_get(&stats);
/* use p */
mu_alloc_stats_free(&stats, p);
```

Provide all three allocator callbacks to wrap a custom heap; pass all `NULL` to
use libc. Every pointer must be allocated, reallocated, and freed through the
same stats object. `calloc` checks multiplication overflow. A failed realloc
leaves its original pointer and live counters unchanged. `realloc(p, 0)` frees
and returns `NULL`; zero-sized allocation requests return `NULL` without a
failure count.

The stats object is deliberately caller-owned and not internally synchronized:
use one per thread or guard it with the allocator's lock. This avoids hidden
global state and keeps the header C99-compatible. It tracks allocations made
through this wrapper only; keep the stats object at a stable address and do not copy it while tracked allocations are live. It does not replace `mu_mmgr.h`, which provides
source-level allocation diagnostics and leak tracking.

Run `make -C perf_test alloc-stats-test` for checks covering alignment,
reallocation preservation on failure, overflow, zeroing, and counters.
