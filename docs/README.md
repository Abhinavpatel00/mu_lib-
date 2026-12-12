# `mu` Library Documentation

C99-first collection of data structures, allocators, math, ECS, and concurrency
primitives for engine and tools code. One umbrella header for the core:

```c
#include "mu.h"   /* core: containers, allocators, bitsets, spans, RNG, perf */
```

Standalone opt-in subsystems not included by `mu.h`:

```c
#include "mu/mu_ecs.h"               /* entities, pools, transforms, prefabs      */
#include "mu/mu_thread_system.h"     /* worker pool + atomics + primitives        */
#include "mu/mu_atomic.h"            /* C11/MSVC atomic wrappers (via mu_sync.h) */
#include "mu/mu_spsc_queue.h"        /* lock-free SPSC ring queue                 */
#include "mu/mu_mpmc_queue.h"        /* Vyukov MPMC ring + zero-copy Bip-Buffer   */
#include "mu/mu_task_scheduler.h"    /* priorities, dependencies, parallel_for    */
#include "mu/mu_parallel_scan.h"     /* multi-core Blelloch/SIMD prefix scan      */
#include "mu/mu_mmap_store.h"        /* RW/RO/CoW mmap storage + madvise + sync   */
#include "mu/mu_geometric_algebra.h" /* PGA / conformal math (on mu_math)        */
#include "mu/mu_noise_math.h"        /* 1D-4D noise, cellular, fBm, warp, curl    */
#include "mu/mu_roguelike.h"         /* grid gen, FOV, pathing, schedulers        */
#include "mu/allocators.h"           /* arena, pool, buddy (mu.h uses mu_allocators.h) */
#include "mu/mu_frame_allocator.h"   /* per-frame ring of bump arenas             */
#include "mu/mu_vm.h"                /* virtual memory reserve/commit/release/alias */
#include "mu/mu_vm_arena.h"          /* monotonic VM-backed bump arena            */
#include "mu/mu_offset_allocator.h"  /* two-level bin free-space allocator        */
#include "mu/mu_mmgr.h"              /* leak/corruption tracking malloc shim      */
#include "mu/mu_min_containers.h"    /* standalone stretchy buffer + hash64       */
#include "mu/mu_csr.h"               /* compressed sparse row static graphs       */
#include "mu/mu_sorted_map.h"        /* static/sorted parallel arrays map         */
#include "mu/mu_intern.h"            /* string interner -> dense uint32 ids       */
#include "mu/mu_union_find.h"        /* iterative disjoint-set union-find         */
#include "mu/mu_bitserial.h"         /* bit-level serialization stream            */
#include "mu/mu_indexed_heap.h"      /* handle-indexed decrease-key binary heap   */
#include "mu/mu_line_array.h"        /* editor line-offset array                  */
#include "mu/mu_loom.h"              /* relative-length ordered text buffer       */
#include "mu/mu_text_editor.h"       /* core text editor state + commands         */
#include "mu/mu_quill.h"             /* minimal markup / rich text formatting     */
#include "mu/mu_profile.h"           /* MU_TIMER + MU_TRACE_SCOPE (+ mu_profile.c)*/
#include "mu/mu_rand.h"              /* deterministic PRNG alongside mu_pcg32     */
#include "mu/ai/mu_wfc.h"            /* wave function collapse procedural gen     */
#include "mu/mu_audio.h"             /* opt-in miniaudio mixer/device + PCM assets*/
```

Standalone-capable headers that are also included in `mu.h` (for direct single-header includes):
`mu_skiplist.h`, `mu_dlist.h`, `mu_bplus_tree.h`, `mu_stable_vec.h`, `mu_handle_pool.h`, `mu_columnar.h`, `mu_compress.h`, `mu_dbvh.h`, `mu_eytzinger.h`, `mu_four_heap.h`, `mu_timer_wheel.h`, `mu_net.h` (POSIX LAN sockets, poll-based), `mu_xor_filter.h`, `mu_scope_stack.h`, `mu_log.h`, `mu_shapes.h`, `mu_spline.h`, `mu_morph2d.h`, `mu_ccd.h`, `mu_bvh.h`, `mu_kdtree.h`, `mu_rtree.h`, `mu_loose_octree.h`, `mu_geom_extra.h`, `mu_spatial_hash.h`, `mu_spatial_grid3.h`, `mu_spatial_hash3.h`, `mu_sparse_voxel_grid.h`, `mu_svo.h`, `mu_voxel_dag.h`, `mu_sdf_volume.h`, `mu_vdb_tree.h`, `mu_easing.h`, `mu_time.h`, `mu_fixed.h`, `mu_bignum.h`, `mu_save.h`, `mu_input.h` (and `mu/mu_bench.h` intentionally left out of `mu.h` as a one-TU harness).

`mu/mu_grid.h` is the chunked tile container and owns the `mu_grid_*` namespace.
`mu/mu_spatial_hash.h` owns the distinct `mu_spatial_hash2_*` namespace. The
spatial hash no longer defines legacy `mu_grid_*` aliases, so both headers can
be included in either order without type, function, or macro collisions.

## Documentation index

| Doc | Contents |
|-----|----------|
| [core.md](core.md) | `mu/mu_common.h` macros, bit intrinsics, `mu/mu_allocators.h` (linear/ring), `mu/mu_perf.h` (`rdtsc`), `mu/mu_profile.h` (`MU_TRACE_SCOPE` Chrome JSON), `mu/mu_pcg.h` |
| [alloc-stats.md](alloc-stats.md) | `mu/mu_alloc_stats.h`: opt-in per-allocator current/peak/cumulative accounting without global malloc interposition |
| [intrusive.md](intrusive.md) | `mu/mu_dlist.h`: intrusive doubly-linked list, the AGENTS.md 3.15 rule, and the measured intrusive-vs-node-owning numbers |
| [skiplist.md](skiplist.md) | `mu/mu_skiplist.h`: intrusive skip list with widths (order statistics), pooled recycled level blocks, embedded nodes |
| [bench.md](bench.md) | `mu/mu_bench.h`: ubench-style micro-benchmark harness, the input-operand barrier, auto-sized batches, 99% CI, CSV |
| [log.md](log.md) | `mu/mu_log.h`: levels, per-category thresholds, 4 sink kinds, ring buffer, structured kv, compile-time strip |
| [time.md](time.md) | `mu/mu_time.h`: steady vs wall clock, proleptic Gregorian calendar, ISO 8601 timestamps, duration formatting; fixes `mu_log.h`'s "monotonic" timestamp; measured vs glibc (format 5.7x/8.1x, parse 4.1x, 8 179 268-check gate) |
| [roadmap.md](roadmap.md) | what a **game** still needs from `mu`: the grep-backed gap table (save/load, input, camera, geometry queries, sequencing, audio, animation, assets), the five I would build in order with API shape + gate plan + bench plan, the half-day ones, and what I would not build |
| [save.md](save.md) | `mu/mu_save.h`: chunked save container with per-chunk + whole-file CRC32C (table 1.7 GB/s vs SSE4.2 8.7 GB/s), versioned chunks, atomic writes; `mu/mu_compress.h`: LZ4-style block codec & FOR integer packing |
| [fixed.md](fixed.md) | `mu/mu_fixed.h`: Q16.16 arithmetic, turns-based angles, table sin/cos (1 LSB), CORDIC atan2, integer sqrt; 262 249-check gate, no-libm link check, optimization-level determinism digest; measured vs glibc (sin 2.7× faster, atan2 1.6× slower, sqrt 44× slower) |
| [bignum.md](bignum.md) | `mu/mu_bignum.h`: fixed-capacity unsigned base-1e9 big integers for lifetime totals, add/sub/mul/div-u32/pow, decimal parse/print, compact K/M/B/T/scientific display, saturating overflow; 8 079-check gate |
| [input.md](input.md) | `mu/mu_input.h`: device state with an ordered timestamped event ring, per-frame tap latch, actions-as-data maps with per-axis deadzones, stateless repeat; platform-free core + 6-call adapter contract (`demos/common/platform.c`); 170 ns/frame measured; the two bugs the live `xdotool` run caught |
| [audio.md](audio.md) | `mu/mu_audio.h`: miniaudio-backed fixed-capacity voice mixer, SoA active voice sets, SPSC command/reclaim queues, generation handles, owned PCM, buses, whole-file decode and headless correctness gate |
| [scope-stack.md](scope-stack.md) | `mu/mu_scope_stack.h`: scoped linear allocator with destructors, `cleanup`-based auto rewind, longjmp purge |
| [easing.md](easing.md) | `mu/mu_easing.h`: 33 Penner curves (par\_easings.h extended and corrected), curves as data, analytic velocities, parametric back/elastic, CSS cubic-bezier, Fritsch-Carlson monotone spline, CSS steps, baked LUTs; measured vs `par_easings.h` (geomean 1.27x) |
| [shapes.md](shapes.md) | `mu/mu_shapes.h`: procedural primitives and sweeps, spline tubes, SDF→mesh, L-systems, mesh operations, tangent frames, topology validation |
| [spline.md](spline.md) | `mu/mu_spline.h`: cubic Bezier, centripetal Catmull-Rom, analytic tangents, arc-length resampling, spline-to-tube procedural meshes |
| [morph2d.md](morph2d.md) | `mu/mu_morph2d.h`: allocation-once polygon ring preparation, winding normalization, point matching, and allocation-free 2D morph evaluation |
| [ccd.md](ccd.md) | `mu/mu_ccd.h`: convex support maps, GJK distance, fixed-workspace EPA penetration estimates, and cached search directions |
| [spatial.md](spatial.md) | Geometry queries; dense/sparse 3D grids; static/dynamic BVH (`mu_bvh`, `mu_dbvh`), KD-tree, R-tree, loose octree; sparse occupancy bricks, SVO/DAG, SDF volume and VDB-style tree |
| [normals.md](normals.md) | `mu_mat3_cofactor` / `mu_mat4_normal`: cofactor instead of inverse-transpose (2.9x, and correct under reflection) |
| [debug-break.md](debug-break.md) | `mu/mu_debug_break.h`: portable software breakpoint / `MU_DEBUG_BREAK()` |
| [allocators.md](allocators.md) | `mu/allocators.h` arena/pool/buddy, `mu/mu_offset_allocator.h`, `mu/mu_mmgr.h` |
| [easy_memory.md](easy_memory.md) | gap analysis vs [EasyMem/easy_memory](https://github.com/EasyMem/easy_memory): the three gaps and what happened to each — tail scratchpad shipped (`mu_arena_alloc_top`, 2.128 vs 2.126 ns), alignment-quality tie-break measured and shipped *off* (identical grants, 2.7–17.5% more visits), per-block 32 B header and LLRB declined; fragmentation numbers (73.9% vs 68.5% payload density) |
| [containers.md](containers.md) | `array`, `mu_span`, `mu_string_arena`, `mu_pool_link`/lists/freelists, `mu/mu_min_containers.h` |
| [sets-and-ids.md](sets-and-ids.md) | `mu_bitset`, `mu_sparse_set`, `mu_bulk_storage`, `mu_id_pool`, `mu_handle_pool`, `mu_bplus_tree`, `mu_stable_vec`, `mu_columnar`, hash tables (`mu_ht_*`, `mu_swiss_map`, `mu_swiss_set`, `mu_dense_map`, `mu_hash64`, `mu_phf`), `mu_multi_index`, `mu_chunked_u32_array` |
| [worklist.md](worklist.md) | `mu_worklist`: unique double-ended work queue |
| [sparse-array.md](sparse-array.md) | `mu_sparse_array`: paged 64-bit sparse array with stable addresses |
| [slab.md](slab.md) | `mu_slab`: fixed-size block allocator with per-thread caches |
| [deferred-free.md](deferred-free.md) | `mu_deferred_free`: frame-delayed retirement queue |
| [rb-tree.md](rb-tree.md) | `mu_rb_tree`: intrusive red-black tree, augmented updates, interval tree |
| [slab-manager.md](slab-manager.md) | `mu_slab_manager`: multi-heap, size-classed, reclaimable slab allocator |
| [id-alloc.md](id-alloc.md) | `mu_id_alloc`, `mu_id_alloc_mt`, `mu_id_alloc_sparse`: bitmap ID allocators |
| [sparse-bitset.md](sparse-bitset.md) | `mu_sparse_bitset`: 1024-bit-node sparse bitset |
| [dag.md](dag.md) | `mu_dag`: dynamic dependency graph with bottom-up traversal |
| [range-remap.md](range-remap.md) | `mu_range_remap`: sorted range-to-pointer map |
| [math.md](math.md) | `mu/mu_noise_math.h`, `mu/mu_geometric_algebra.h`, `mu_bitpacking.h` quantization; plus the whole-library move onto the array `mu_math.h` API and the digest gates that proved it (`mu_math_legacy.h` deleted) |
| [mu_math.md](mu_math.md) | `mu/mu_math.h` — vec/quat/mat core, three inverse paths, SoA batch kernels; measured vs cglm |
| [noise.md](noise.md) | `mu/mu_noise_math.h` — noise families, the cglm-free migration, what was adopted from SimplexNoise |
| [ecs.md](ecs.md) | `mu/mu_ecs.h`: entity manager, dense/paged sparse pools, 64B-aligned SoA archetype tables, transforms, prefabs, resource registry |
| [concurrency.md](concurrency.md) | `mu/mu_thread_system.h`, `mu/mu_task_scheduler.h` |
| [roguelike.md](roguelike.md) | `mu/mu_roguelike.h`: RNG, grids, generation, FOV, pathfinding, tick scheduler |
| [ai.md](ai.md) | `mu/ai/*`: utility, behavior trees, HTN, GOAP, MCTS, RHEA, steering, senses, replay, WFC |

## Design rules (apply to everything)

- **C99-first, single-header modules.** The core has no third-party dependency
  beyond the OS itself (pthreads or Win32 for threading). Opt-in `mu/mu_audio.h`
  is the explicit exception: it requires the upstream `miniaudio.h`; it is not
  pulled into `mu.h`, so users of the core do not acquire that dependency.
- **Customization via macros, not vtables.** Override `MU_MALLOC` /
  `MU_CALLOC` / `MU_REALLOC` / `MU_FREE` (or legacy lowercase `mu_malloc` /
  `mu_free` when via `mu.h`) before including to redirect allocation.
- **`MU_API` / `MU_STATIC` linkage model.** Define `MU_STATIC` to make all
  `mu_*` symbols `static` (single-TU stashing), or `MU_DLL_EXPORT` /
  `MU_DLL_IMPORT` on Windows for shared libraries.
- **Assert on contract violations** (`MU_ASSERT`), never on recoverable
  runtime conditions. Out-of-memory returns `NULL`/`false`; capacity bugs
  assert loudly.
- **Offsets over pointers** wherever identity must survive serialization or
  realloc (indices, generations, handles).

## Build & test

```sh
# core C tests (mu.c includes every mu/*.c implementation)
cc -std=c99 -O2 -I. -Imu -D_POSIX_C_SOURCE=200809L test.c mu.c -lm -lpthread -o test

# full C++ test suite (bitsets + spans + all containers + scheduler)
c++ -std=c++17 -O2 -I. -Imu -D_POSIX_C_SOURCE=200809L -pthread test.cpp mu.c -lm -o test_cpp
./test_cpp     # Summary: N/N checks passed
```

Note: `mu/mu_perf.h` uses `clock_gettime`; strict `-std=c99` needs
`-D_POSIX_C_SOURCE=199309L` on glibc.
