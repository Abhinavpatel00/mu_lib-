# mylib (`mu`)

A C99 single-header collection of data structures, allocators, math, ECS, and
concurrency primitives for engine and tools code. One umbrella header:

```c
#include "mu.h"
```

Full documentation lives in [docs/README.md](docs/README.md).

## Pick by access pattern

| Need                     | Use                          |
|--------------------------|------------------------------|
| Dense hot iteration      | `array` / frame arena        |
| Non-owning view          | `mu_span`                    |
| Stable handles           | `mu_bulk_storage`            |
| Dense active IDs         | `mu_sparse_set`              |
| Sparse 64-bit IDs        | `mu_sparse_array`            |
| Unique work queue        | `mu_worklist`                |
| Fixed-size churn         | `mu_slab`                    |
| Delayed destruction      | `mu_deferred_free`           |
| Ordered intrusive tree   | `mu_rb_tree`                 |
| Overlapping intervals    | `mu_rb_tree` interval tree   |
| Reclaimable size classes | `mu_slab_manager`            |
| Dense/ranged IDs         | `mu_id_alloc`                |
| Huge sparse ID sets      | `mu_sparse_bitset`           |
| Dependency graph         | `mu_dag`                     |
| Range -> pointer         | `mu_range_remap`             |
| key -> one value         | `mu_ht_*` / `mu_swiss_map`   |
| static keys, perfect O(1)| `mu_phf`                     |
| key -> many values       | `mu_multi_index`             |
| packed booleans          | `mu_bitset`                  |
| ranged IDs               | `mu_id_pool`                 |
| variable children        | `mu_chunked_u32_array`       |
| packed strings           | `mu_string_arena`            |
| intrusive lists          | `mu_pool_link` / `mu_index_list` |
| game audio               | `mu/mu_audio.h` (miniaudio opt-in) |

## Quick reference

| Data structure | When to use | How it works (brief) |
|---|---|---|
| `array` | Dense hot iteration, cache‑friendly storage | Contiguous dynamic array; grows exponentially; O(1) push/pop at end; iteration via pointer range |
| `mu_span` | Non‑owning view / slice of data, fast iteration | `{ ptr, count }` two-field fat pointer (`mu_span` counts bytes, `mu_span_<t>` counts elements); zero allocation |
| `mu_bulk_storage` | Stable weak handles to pooled slots | `slots[]` + `generations[]` + `live[]` + free list; weak `(id, generation)` handles survive slot growth (raw pointers do not) |
| `mu_sparse_set` | Fast membership test + iteration over active IDs | Dual arrays: dense (packed active IDs) and sparse (`value -> dense idx`); O(1) contains/insert/remove |
| `mu_sparse_array` | Sparse 64‑bit indexed data, stable addresses without relocation | Multi-level radix tree of `node_size` internal/leaf pages; lock-free reads, spinlock-serialized growth |
| `mu_worklist` | Unique work items, double-ended push/pop without duplicates | Contiguous circular ring (`entries[]`) + `uint64_t` membership bitset (`present[]`); O(1) unique push/pop |
| `mu_slab` | Fixed‑size block allocation, per-thread cache | Linked pages with per-thread `local_free` stack + mutex/spinlock parent pool; O(1) alloc/free |
| `mu_deferred_free` | Frame‑delayed retirement of pointers | Fixed N-frame ring of pointer arrays; single-threaded batched `free()` after latency expires |
| `mu_rb_tree` | Ordered red‑black tree, interval queries, intrusive updates | Packed `(uintptr_t parent \| 1)` color bit + `left`/`right` intrusive node + optional augmented update callback |
| `mu_slab_manager` | Size‑classed slab allocator with idle reclaim | Power-of-two order groups built on `mu_slab`, plus generation-tracked reclaim scan |
| `mu_id_alloc` | Bitmap‑based ID allocation & sparse segment option | Bitfield of occupied IDs with `lowest_free_idx` hint + optional spinlock MT wrapper (`no generations`) |
| `mu_sparse_bitset` | Huge sparse ID sets (>64k) where a full bitset is too big | Intrusive red‑black tree of 1024‑bit nodes; allocates only touched 1024‑bit windows |
| `mu_dag` | Dynamic dependency graph, bottom‑up traversal | Intrusive node lists + per-node edge arrays with reference counts (`mu_csr` + `mu_toposort` handle static graphs) |
| `mu_range_remap` | Map disjoint closed ranges `[start, end]` to pointers | Flat sorted array of `{ start, end, ptr }` entries; O(log n) binary search |
| `mu_ht_*` / `mu_swiss_map` | Generic/built-in SwissTable maps & sets (SSE2/NEON/SWAR) | 7-bit H2 metadata ctrl, triangular probing, 87.5% max load, `was_never_full` deletion, single alloc |
| `mu_phf` | Perfect hash for static key sets, guaranteed O(1) worst‑case | Two‑level scheme: first hash selects bucket, second hash picks displacement slot within `n` |
| `mu_multi_index` | Key → many values with O(1) remove by node index | Hash map from key to circular doubly‑linked node index pool (`mu_multi_index_node[]`) |
| `mu_bitset` | Packed booleans, bit‑level operations, mask operations | Array of `uint64_t`; bit index = `word*64 + bit`; SIMD-friendly word ops |
| `mu_id_pool` | Contiguous ID or range allocation (e.g. bindless slots) | Sorted array of free `[first, last]` ranges; O(ranges) range alloc, O(log ranges) merged free |
| `mu_chunked_u32_array` | Variable‑size children sharing one chunk pool | Linked pool chunks holding fixed `uint32_t` slices; O(1) push/pop at tail |
| `mu_string_arena` | Packed, NUL‑terminated strings without malloc per string | Contiguous `data[]` arena + `offsets[]` table indexed by integer ID |
| `mu_pool_link` / `mu_index_list` | Intrusive doubly‑linked / freelist index links | Flat array of `{ prev, next }` `uint32_t` indices instead of raw pointers |

## Additional containers

| Data structure | When to use | How it works (brief) |
|---|---|---|
| `mu_bloom` | Probabilistic set membership gate | Classic/split-block (`mu_bloom_simd256`) bitfilter on `uint64_t` words |
| `mu_chunked_bitset` | Growing bitset with cache-line summary word | 512‑bit payload chunks + 1‑bit‑per‑chunk summary bitmap for skipping empty chunks |
| `mu_hier_bitset` | 3‑level dense hierarchy bitset over huge domains | Fixed 2/3‑level summary bitmaps (`ctz`) for fast iteration over `[0, cap)` |
| `mu_length_index` | Ordinal <-> byte offset sequence index (text/spans) | Fixed 256‑length blocks + binary segment tree maintaining subtree `{count, sum}` totals |
| `mu_min_containers` | Minimal standalone dynamic array + fixed hash64 map | Headerless pointer-prefixed stretchy buffer + power-of-two open-addressed `uint64_t` table |

## Pick by AI problem

| Problem | Use |
| --- | --- |
| Score desires / pick an action | `mu_utility` (response curves + aggregation) |
| Movement, flocks, formations | `mu_steering` |
| See / hear / notice | `mu_senses` (vision cone, hearing, awareness ladder) |
| Structure a decision | `mu_behavior` (BT), `mu_htn`, `mu_goap`, `mu_production`, `mu_petri` |
| Plan under uncertainty | `mu_mcts`, `mu_rhea` |
| Pace the experience | `mu_director` (tension curve + event pools) |
| Win a skirmish | `mu_micro` (target ledger, kiting, flee) |
| Tune parameters live | `mu_bandit` (online), `mu_genetic` (offline) |
| Rate skill / balance bots | `mu_elo` |
| Replays, rollback, lockstep | `mu_replay` + `mu_fixed` + `mu_bitserial` |
| Mood / personality bias | `mu_mood` |
| Model the player | `mu_playermodel` (features, CUSUM drift) |
| Procedural content | `mu_wfc`, `mu_stochastic_grammar`, `mu_lsystem`, `mu_pcg`, `mu_ngram` |
| World scores / tactics | `mu_influence` |
| Shared agent knowledge | `mu_blackboard` |

## Layout

- `mu.h` — umbrella header for the core (`mu/` directory)
- `mu/` — every library header and its implementations (containers, allocators,
  math, RNG, profiling, ECS, threading)
- `mu/ai/` — the AI stack: decisions (utility, behavior trees, HTN, GOAP, MCTS,
  production rules, Petri nets), movement (steering), perception (senses),
  pacing (director), combat micro, tuning (bandits, genetic), rating (elo),
  netcode substrate (replay), affect (mood), player modeling, PCG (WFC,
  grammars, L-systems), and RHEA
- `mu/mu_audio.h` — opt-in miniaudio backend, fixed-capacity game mixer
- `docs/` — detailed per-module documentation (`docs/ai.md` is the AI tour)

## Building the tests

```sh
cc -std=c99 -O2 -I. -Imu -D_POSIX_C_SOURCE=200809L test.c mu.c -o test -lm -lpthread && ./test
c++ -std=c++17 -O2 -I. -Imu -D_POSIX_C_SOURCE=200809L -pthread test.cpp mu.c -o test_cpp -lm && ./test_cpp
```

Per-module gates live in `perf_test/` (e.g. `make -C perf_test ai-test`,
`headers-test`, `ds-test`, `wfc-test`). The optional audio gate needs miniaudio:
`make -C perf_test fetch-miniaudio audio-test`.
