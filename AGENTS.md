# AGENTS.md — Data-Oriented C Contract (`mu_lib`)

> **Prime directive:** Lay data out for the loop you will run, remove branches and dependencies the layout makes unnecessary, own memory explicitly, reuse `mu` (`mu_lib`), and measure every optimization claim.
> **Token discipline:** Read `.agent-map` first. Load `docs/DOD_REFERENCE.md` or `.agents/skills/*/SKILL.md` **only** when the task needs deep theory, SIMD, game-engine ECS/rendering, or multithreading. Use `.agents/skills/quota-saver/SKILL.md` when low on quota.

---

## 1. Binding Rules

1. **Data layout before algorithms.** Choose SoA (1–6 linear streams), hot/cold AoS (`<= 32 B` hot), or tiled `AoSoA8/16` from the hot loop's access pattern and cache-line footprint.
2. **IDs over long-lived pointers.** Cross-frame/stored refs are compact integer IDs or generational handles; pointers are call-scoped only.
3. **Existence over flags.** Active work lives in dedicated dense tables, sparse sets, or bitsets; never scan dead items to branch on `bool`/`enum` flags in hot loops.
4. **Contracts over defensive null chains.** Validate external/I/O inputs once at boundaries. Application setup fails fast (`MU_PANIC`); library primitives return explicit status/`NULL` on recoverable failure and `MU_ASSERT` invariants in debug only — never swallow impossible nulls per-accessor.
5. **Control flow & indirect-call discipline.** Avoid unpredictable data-dependent branches and per-element indirect calls/vtables in hot loops: sort/bucket/partition, specialize homogeneous tables, replace coefficient-only `switch`es with lookup tables, or use branchless masks/`min`/`max`. Predictable branches that skip real work (cold paths, homogeneous runs, rare hits) often beat branchless code — judge by mispredict rate and emitted asm (`perf/branches/RESULTS.md`).
6. **No pointer chasing.** Store graphs, trees, and adjacency lists in flat arrays (`mu_csr.h`, `mu_eytzinger.h`, wide cache-line nodes).
7. **Flat 1NF hot rows.** One atomic value per cell; no variable-length nested lists or nullable pointers inside hot rows (use side tables, `mu_csr.h`, or `mu_multi_index.h`; fixed-width SIMD packs like `AoSoA8` are fine).
8. **Optional facts = table membership** (sparse set, side table, or bitset), never nullable fields or sentinel flags.
9. **Explicit stream direction.** Separate read-only (`const`), read-write, and write-only streams in loop signatures.
10. **Honest `MU_RESTRICT`.** Mark non-aliasing pointer pairs `MU_RESTRICT` so the compiler vectorizes without overlap-check fallbacks; **never lie to `restrict`** (calling an aliased/in-place buffer is UB — provide a dedicated in-place kernel).
11. **Own your memory.** One allocator strategy per region/lifetime (`mu_frame_allocator.h`, `mu_vm_arena.h`, `mu_scratch.h`, `mu_offset_allocator.h`); zero `malloc`/`free` inside frame or hot loops.
12. **Attack order: waste → layout/cache → ILP → SIMD → threads; measure every claim.** Delete redundant passes and recomputation first, match the fix to the bottleneck (bandwidth/latency vs dependency chains vs compute), and back every optimization claim with before/after numbers.
13. **Prefer `mu` (`mu_lib`).** Reuse canonical `mu/*.h` primitives or add small reusable ones there; avoid deprecated `allocators.h` / `mu_allocators.h` and never invent competing local containers.
14. **Never apply rules blindly.** SIMD, SoA, branchless, software prefetch, unrolling, and non-temporal stores all have losing cases — verify against the roofline/profile and A/B benchmark.
15. **Keep hot code inline-visible; outline cold paths.** Do not fragment straight-line code into single-use cross-TU helpers (blocks inlining, register allocation, and vectorization without LTO); extract for `>=2` call sites, callbacks, or distinct transforms (`static inline` in hot headers). Outline cold error/log callees with `MU_COLD` + `MU_NOINLINE` on the **definition** to keep hot loops compact in L1i/DSB.
16. **Name the value, not the number.** Tunables, thresholds, capacities, and bit masks get named `static const` values (macros only for preprocessor/multi-token literals); leave trivial `0`/`1`/`-1` structural literals unnamed.
17. **Create allocates, init initializes.** Functions that create an object and allocate its memory are `create_xxx()`; the matching destroyer is `destroy_xxx()`. Functions that don't allocate memory and only initialize or shut down an object that already exists are `init_xxx()` and `shutdown_xxx()`.
18. **Counts are `num_`.** Functions that return a count are prefixed `num_` (e.g. `num_items()`).
19. **Parameter order.** Order parameters as `f(object, parameters, options, helpers, more_return_values)`: the operated-on object first, then required parameters, optional options, helper/context arguments, and secondary return values last.
20. **Multiple returns: struct by default, output pointers case-by-case.** Returning a small POD struct is usually more readable than output parameters — it names the values, makes dependencies explicit, and avoids aliasing and out-parameter bugs (`docs/DOD_REFERENCE.md` §6.5). But a dedicated struct adds a type and cognitive load, especially if it is used in only one place; decide case-by-case whether a returned struct or return-value pointers at the end of the parameter list makes the call site clearer.
21. **Byte counts are `_bytes`, not `_size`.** Prefer `_bytes` in names to distinguish a byte count from an element count (`_size` reads as element count).

---

## 2. C Style, Build, Hardware & Measurement

- **Build profiles:** Correctness gate `cc -std=c99 -O2 -Wall -Wextra -Werror -fno-strict-aliasing` (`-fno-strict-aliasing` is consumer-compat only, not a perf baseline); perf claims `cc -std=c11 -O3 -march=native -DNDEBUG -Wall -Wextra -Werror` (`-DNDEBUG` compiles out `MU_ASSERT`; never compare across profiles). No global `-ffast-math` (use `mu_fast_math.h` or intrinsics with a stated error budget; audit float kernels with `-Wdouble-promotion`). Include a `mu` header before libc so `mu_macros.h` sets `_POSIX_C_SOURCE 200809L`.
- **Verify & linkage:** `sh perf_test/check_headers.sh` (all `mu/*.h` standalone in C99/C11/C++14) · `make -C perf_test <module>-test`. Most `mu/*.h` are header-only; compile `mu.c` (1 TU) only when using `mu_bitset`, `mu_bulk_storage`, `mu_chunked_array`, `mu_id_pool`, `mu_multi_index`, `mu_sparse_set`, `mu_offset_allocator`, or `mu_profile`.
- **ABI & parameter passing:** Use fixed-width types (`uint32_t`, `int32_t`, `size_t`) in data/serialized structs; never raw `int` on disk/wire. Across non-inlined ABI boundaries, pass/return POD structs `<= 16 B` (`mu_span`, `Handle64`) by value on SysV x86-64 / AArch64 (`<= 8 B` on Win64 x64); pass larger/owning structs by `const T*` (`MU_RESTRICT`), spans as `(const T* p, size_t n)`, and outputs as `T*` (`perf/byvalue/RESULTS.md`). `const T*` does not imply non-null or non-aliasing: enforce contracts with `MU_ASSERT` at boundaries and `MU_RESTRICT` where disjoint.
- **Cache, STLF, TLB & prefetch:** Align hot arrays to `64 B` (`MU_ALIGN(64)` / `MU_CACHE_ALIGNED_MALLOC`); split-line loads cost **2.01×** throughput. Pad 2D power-of-2 row strides (`+64 B`) to prevent set-conflict thrashing (**2.89×** faster in `perf_test/results_microarch.csv`). Avoid Store-to-Load Forwarding (STLF) stalls: matched 64-bit store→load forwards cleanly, partial/wide overlap costs **18.1×**; never write narrow pieces and immediately read wide. Avoid `4096 B` aliasing between `src` and `dst`. Let the hardware prefetcher handle linear unit-stride streams (`MU_PREFETCH` on linear streams: **~1.00×** on copy, **0.996–1.007×** on `mu_sort.h` A/B -> removed); reserve `MU_PREFETCH` for irregular gather/tree hops and tune the distance empirically (gather `+64` gave **1.14×**, `+8` regressed to **0.91×**). Advise `MADV_HUGEPAGE` (`mu_vm_arena_enable_hugepages`) on multi-MB random-access arenas (**2.89×** vs 4 KiB pages), and use non-temporal stores (`_mm256_stream_ps` + `_mm_sfence()`) only for multi-MB write-only buffers that would evict hot L2 (**2.53×** standalone write; **1.63×** hot-L2 survival in Suite 1).
- **ILP, SIMD & FP hygiene:** Break serial FMA/ALU dependency chains with `4–8` independent accumulators or Estrin's tree (IEEE-754 forbids compiler reassociation). Keep hot dependency windows compact: a cold-load sandwich showed an effective OoO-window cliff between 240 and 256 filler adds (**+32.6%**; structure not isolated without PMU). Avoid deep hot recursion/call chains beyond ~16–32 frames (RAS overflow: **4.2×** slower/level at depth 64 vs 16). Keep `float` data in `float` (`0.0f`); flush denormals (FTZ/DAZ) at audio/sim boundaries and restore on exit (keep strict IEEE for saves/replays). Emit `_mm256_zeroupper()` at AVX→SSE boundaries if mixing legacy SSE. Never read past owned allocations in SIMD tails (pad owned capacity or use masked tails).
- **Codegen, proofs & comments:** Check `-O2`/`-O3 -S` or `objdump -d` before blaming source style (compilers `cmov` early returns and SROA small structs). Use `MU_STATIC_ASSERT` for layout/size facts, `__builtin_assume_aligned` / `MU_ASSUME` only when proven, and `MU_*` helpers (`MU_ASSUME`, `MU_UNREACHABLE`, `MU_COLD`, `MU_HOT`, `MU_OPAQUE`, `MU_SINK`) over raw builtins. Comments explain **why** (invariant, hardware reason, tradeoff), never *what*.
- **Hot-row hygiene:** No C bitfield structs in hot, serialized, or concurrently updated arrays (implementation-defined layout/signedness, shared-location RMW races under C11/TSan, slower toggles on GCC 16; `perf/bitfields/RESULTS.md`) — use explicit fixed-width masks or SoA.
- **Sanitizers & UB:** `cc -std=c11 -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer` (`-fsanitize=thread` for Part II). Zero UB in hot loops (no signed overflow, shifts `>=` width, or strict-aliasing pointer casts — use `memcpy` for type punning).
- **Runtime dispatch:** Explicit ISA kernels live behind `mu_cpu.h` (`MU_CPU_TARGET(...)` on definition, `mu_cpu_caps()` cached **once** at startup — it re-probes CPUID/XGETBV per call) with a tested scalar/SSE2 fallback. `-march=native` is for local benchmarks only; on hybrid CPUs pin one core class and A/B AVX-512 vs AVX2.
- **Measurement discipline:** Use `mu_bench.h` (`MU_BENCH_DO_NOT_OPTIMIZE`, `MU_BENCH_BARRIER`, `MU_OPAQUE`/`MU_SINK`, faults/RSS, `--pmu`). Pin to a single homogeneous core (`taskset -c 0`), warm up, initialize buffers with **non-zero** data, run `>= 21` paired round-robin reps, and measure **cold (first-touch faults + RSS) vs warm** separately. Report CPU/µarch (+ P/E), measured core GHz (`cycles/task-clock`, not invariant `rdtsc`), compiler/flags, working set, baseline, **min** (latency floor) or **median + CV** (throughput), and **geomean** (ratios). Never measure under sanitizers, and inspect the hot loop with `objdump -d` under shipping flags (`-O3`/`-flto`) to verify work was not deleted or demoted to scalar.
- **CPU benchmark result storage:** Save every CPU benchmark run under `mobilecpu/<cpuname>/results_<benchmark>.txt` (raw stdout) and optional `results_<benchmark>.csv` (structured), where `<cpuname>` is lowercase (e.g. `cortex-a75`, `cortex-a55`). Prepend `#` metadata lines: CPU/µarch, device, pin/core, compiler/flags, date, command, and source. Do not leave benchmark numbers only in `/tmp` or generic filenames; variant runs use `results_<benchmark>_<variant>.txt`.
- **Multithreading separation:** Saturate single-core layout/ILP/SIMD first. Compose multithreading in a separate dispatch layer over disjoint `64 B`-aligned slices (`>= 1024` elems / `>= 25 µs` grain); never mix locks or atomics into single-core hot kernels (`docs/DOD_REFERENCE.md` Part II, `.agents/skills/multithreading-dod/`).

---

## 3. `mu/*.h` Quick Matrix (Pick by Access Pattern)

| Need | Header (`mu/*.h`) |
|---|---|
| Hot dynamic array / stack scratch / slice | `mu_array.h`, `mu_small_vec.h`, `mu_span.h` |
| Typed SoA columns (64B-aligned) | `mu_columnar.h` |
| Runtime ISA probe / dispatch | `mu_cpu.h` |
| Benchmark harness / PMU / faults | `mu_bench.h` |
| Chunked stable array | `mu_chunked_array.h` |
| Generational handles / ID pool | `mu_bulk_storage.h`, `mu_id_pool.h`, `mu_id_alloc.h` |
| Sparse active IDs `[0, MAX)` | `mu_sparse_set.h`, `mu_sparse_array.h` |
| Hash table / static perfect hash | `mu_swiss_map.h` (canonical), `mu_perfect_hash.h` |
| Sorted static search / multi-index | `mu_eytzinger.h`, `mu_sorted_map.h`, `mu_multi_index.h` |
| Bitsets (dense / sparse / hier / vertical) | `mu_bitset.h`, `mu_chunked_bitset.h`, `mu_sparse_bitset.h`, `mu_hier_bitset.h`, `mu_bitserial.h` |
| Filters (Bloom / XOR) | `mu_bloom.h`, `mu_xor_filter.h` |
| Graphs / DAG / spatial | `mu_csr.h`, `mu_dag.h`, `mu_toposort.h`, `mu_spatial_hash.h`, `mu_spatial_array.h` |
| Sort / heaps / timer wheel / worklist | `mu_sort.h`, `mu_four_heap.h`, `mu_indexed_heap.h`, `mu_timer_wheel.h`, `mu_worklist.h`, `mu_union_find.h` |
| Arenas / scratch / VM / sub-alloc | `mu_frame_allocator.h`, `mu_scratch.h`, `mu_vm_arena.h`, `mu_offset_allocator.h` |
| Strings / interning | `mu_intern.h`, `mu_string.h` |
| SIMD / math / packing / RNG / perf | `mu_simd.h`, `mu_fast_math.h`, `mu_fast_codec.h`, `mu_bitpacking.h`, `mu_pcg.h`, `mu_perf.h` |
| *[MT — Part II only]* Queues / sync / slab / tasks | `mu_spsc_queue.h`, `mu_atomic.h`, `mu_sync.h`, `mu_deferred_free.h`, `mu_slab.h`, `mu_task_scheduler.h` |

---

## 4. Review Checklist (Before "Done")

- [ ] Hot loop touches only needed data; SoA/AoS/AoSoA matches access; no pointers or bitfields in hot rows.
- [ ] No unpredictable branches, bool/enum dispatch, or per-element indirect calls in hot loops; state is existence.
- [ ] `MU_RESTRICT` is honest (in-place variant exists if needed); SIMD tails never read past owned memory; no STLF/split-load/4K-alias hazards; software prefetch only on tuned irregular streams (never unit-stride).
- [ ] Zero hot-loop allocations, straight-line boundary setup, named tunables, and zero UB (strict aliasing, overflow, shifts).
- [ ] Compiles clean (`-Wall -Wextra -Werror`); passes `-fsanitize=address,undefined` (`-fsanitize=thread` for Part II).
- [ ] Hot loop inspected in `objdump -d` under shipping flags; non-zero inputs + DCE barrier; cold/warm measured separately; dispatch fallback tested.
- [ ] Edge cases tested (`n = 0`, `1`, non-multiple-of-SIMD-width tails, wrap-around); before/after numbers reported for perf work.

---

## 5. On-Demand Reference & Skills

Load **only** the file needed for the current task:
- `docs/MU_API_CHEATSHEET.md` — exact 1-line C signatures for top `mu/*.h` modules.
- `docs/DOD_REFERENCE.md` — full DOD reference manual; every `§X` cited by a skill means this file.
- `.agents/skills/dod-performance/SKILL.md` — single-threaded DOD & memory layout; `triggers.md` is the symptom index.
- `.agents/skills/simd-hardware-c/SKILL.md` — x86-64, SWAR, BMI2, AVX2/AVX-512.
- `.agents/skills/game-engine-dod/SKILL.md` — frame, ECS, culling, animation, rendering.
- `.agents/skills/multithreading-dod/SKILL.md` — Part II multithreading.
- `.agents/skills/text-buffer-dod/SKILL.md` — chunked text buffers / editor latency.
- `.agents/skills/quota-saver/SKILL.md` — ultra-lean low-token mode + `.agent-map`.
- `perf_test/PERF_PROOFS.md` — runnable evidence; `make -C perf_test run-proofs` / `run-mt-proofs`. Microarchitecture cliffs and A/B results: `perf_test/BLOG_MICROARCH.md` + `perf_test/results_microarch.csv` (`make -C perf_test run-microarch`).
