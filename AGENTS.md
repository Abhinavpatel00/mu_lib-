# AGENTS.md — Data-Oriented C Contract (`mu_lib`)

> **Prime directive:** Lay data out for the loop you will run, remove branches the layout makes unnecessary, own memory explicitly, reuse `mu` (`mu_lib`), and measure every optimization claim.
> **Token discipline:** Read `.agent-map` first. Load `docs/DOD_REFERENCE.md` or `.agents/skills/*/SKILL.md` **only** when the task needs deep theory, SIMD, game-engine ECS/rendering, or multithreading. Use `.agents/skills/quota-saver/SKILL.md` when low on quota.

---

## 1. Binding Rules

1. **Data layout before algorithms.** Choose SoA vs AoS from the loop's access pattern.
2. **IDs over long-lived pointers.** Cross-frame/stored refs are value IDs/handles (with generation); pointers are call-scoped only.
3. **Existence over flags.** Active work lives in dedicated tables/bitsets/sparse-sets; never scan everything and branch on `bool`/`enum` flags in hot loops.
4. **No defensive null checks or `if` ladders that cannot fire in a working build.** Setup failures are fatal where they happen; validate once at boundaries. `assert`/`MU_ASSERT` invariants in debug only.
5. **No unpredictable data-dependent branches in hot loops.** Sort, bucket, partition, or use predication/`min`/`max` when the branch is random; predictable branches that skip work are often faster than branchless code. Mispredict cost tracks input distribution, not source style: the same filter ran 8× slower on shuffled input (0.06% → 24.7% branch-misses); fix the data order, not the return style. Evidence: `perf/branches/RESULTS.md` (50% random: branchless 8–10× faster; predictable patterns: branchy 2–70% faster).
6. **No pointer chasing.** Store graphs/trees in flat arrays (`mu_csr.h`, `mu_eytzinger.h`).
7. **1NF cells.** One atomic value per cell; no arrays-in-rows or nullable members.
8. **Optional facts = table membership**, not nullable fields.
9. **Explicit stream direction.** Separate read-only, read-write, and write-only streams.
10. **`restrict` on non-aliasing pointer pairs** so the compiler can vectorize.
11. **Own your memory.** One allocator strategy per region (arenas, pools, handles); no scattered `malloc` in hot code.
12. **Remove waste, then measure before & after.** Delete redundant passes before optimizing; no optimization claim without a number.
13. **Prefer `mu` (`mu_lib`).** Reuse `mu/*.h` or add small reusable primitives there rather than reinventing locally.
14. **Never apply rules blindly.** SIMD, SoA, branchless, and streaming stores all have losing cases — verify with measurements.
15. **No unnecessary helper functions.** A helper needs `>=2` call sites, a callback signature, or a distinct transform; length alone is not a reason.
16. **Name the value, not the number.** Tunables/thresholds/capacities get names (`static const` default; macro only for preprocessor/multi-token use).

---

## 2. C Style, Build & ABI

- **Build profiles:** correctness gate `cc -std=c99 -O2 -Wall -Wextra -Werror -fno-strict-aliasing`; performance claims `cc -std=c11 -O3 -march=native -Wall -Wextra -Werror` (the `perf_test/Makefile` profile). Never compare numbers across profiles; `-fno-strict-aliasing` is consumer-compat, not a perf flag. No global `-ffast-math`: use `mu_fast_math.h` or intrinsics with a stated error budget; add `-Wdouble-promotion` when auditing float kernels. `mu_macros.h` defines `_POSIX_C_SOURCE 200809L`, so include a `mu` header before libc; no `-D_POSIX_C_SOURCE=199309L` is needed.
- **Verify repo:** `sh perf_test/check_headers.sh` (all `mu/*.h` standalone in C99/C11/C++14) · `make -C perf_test <module>-test` (e.g. `ds-test`, `scratch-test`, `offset-test`, `math-test`).
- **Linkage:** Most `mu/*.h` are header-only; compile `mu.c` (1 TU) only when using `mu_bitset`, `mu_bulk_storage`, `mu_chunked_array`, `mu_id_pool`, `mu_multi_index`, `mu_sparse_set`, `mu_offset_allocator`, or `mu_profile`.
- **Fixed-width types** (`uint32_t`, `int32_t`, `size_t`) in data/serialized structs; never raw `int` in persisted layouts.
- **SysV x86-64 ABI:** Keep hot by-value structs `<= 16` bytes (e.g. `{ ptr, uint32_t len }`) so they pass/return in 2 registers. Win64 only passes exact 1/2/4/8-byte structs in registers, so use `<= 8` bytes for portable hot values. Benchmarked: 8/16 B by value equal/faster, 24 B+ 1.1–1.75× faster by pointer (`perf/byvalue/RESULTS.md`).
- **Value vs pointer:** Small POD `<= 16` B (`Vec4`, `{ptr, size_t}`) pass/return **by value** — register-resident, no loads; a `const T*` here adds an indirection per field (e.g. `sum(Vec4)` = 7 insns vs `sum(const Vec4*)` = 4 loads + 3 adds). Large/owning structs pass as `const T*` (the C spelling of `const T&`; a by-value 64 B arg emits a 64 B stack copy per call). Spans pass by value as `(const T* p, size_t n)`. Output params use `T*`. Evidence: `perf/byvalue/RESULTS.md`.
- **`const T*` is not non-null and not non-aliasing:** C cannot enforce "must exist" like a reference. Use `assert`/`MU_ASSERT`, `__attribute__((nonnull))`, or `[static 1]` for diagnostics; use `restrict` for the no-alias promise.
- **Judge codegen, not style:** At `-O2`, early-return and single-return functions compile to identical instruction streams; GCC converts early returns to `cmov` and branchless ternaries to `ja` on its own. A `<=16`-byte by-value copy may be SROA'd into registers or deleted outright; check `-O2 -S` before blaming a signature or a return style.
- **Comments:** Explain **why** (invariant, hardware reason, tradeoff), never *what*.
- **Alignment & proofs:** `MU_STATIC_ASSERT` layout/size facts; `MU_ALIGN(64)` / `MU_CACHE_ALIGNED_MALLOC` for hot arrays; `MU_ASSUME` / `MU_UNREACHABLE` only when proven.
- **Measurement:** use `mu_bench.h` (`MU_BENCH_DO_NOT_OPTIMIZE`, `MU_BENCH_BARRIER`, median/CV, faults/RSS, optional PMU). Pin with `taskset -c 0`, warm up, initialize with non-zero data, use `>= 21` paired reps, report CPU/compiler/flags and min or median + CV, cold vs warm separately. Never measure under ASan/UBSan/TSan; inspect the hot loop with `objdump -d` under shipping flags so the work did not disappear.
- **Sanitizers:** `cc -std=c11 -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer` (`-fsanitize=thread` for Part II). No UB in hot loops: signed overflow, shift `>=` width, strict-aliasing pointer casts (use `memcpy` for type punning), or over-read past an allocation even in a SIMD tail.
- **Runtime dispatch:** explicit ISA kernels live behind `mu_cpu.h` (`MU_CPU_TARGET(...)` on the definition, `mu_cpu_caps()` cached once at startup) with a scalar/SSE2 fallback. `-march=native` is for local benchmarks only; test the fallback path.
- **Hot-row hygiene:** no C bitfield structs in hot arrays (layout/signedness are implementation-defined; adjacent bit-fields are one memory location, so concurrent updates race — TSan; updates are RMW). Keep `float` data in `float` (`0.0f`); prefer `MU_*` helpers (`MU_ASSUME`, `MU_UNREACHABLE`, `MU_COLD`, `MU_HOT`, `MU_OPAQUE`, `MU_SINK`) over raw compiler builtins in engine code. Evidence: `perf/bitfields/RESULTS.md` (GCC 16 toggle loops 1.6–2.25× slower; Clang equal; reads equal; layout/concurrency is the main reason).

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
| SIMD / math / RNG / perf | `mu_simd.h`, `mu_fast_math.h`, `mu_fast_codec.h`, `mu_pcg.h`, `mu_perf.h` |
| *[MT — Part II only]* Queues / sync / slab / tasks | `mu_spsc_queue.h`, `mu_atomic.h`, `mu_sync.h`, `mu_deferred_free.h`, `mu_slab.h`, `mu_task_scheduler.h` |

---

## 4. Review Checklist (Before "Done")

- [ ] Hot loop touches only needed data; SoA/AoS matches access; no pointers in hot rows.
- [ ] No random branches or bool/enum dispatch in hot loops; state is existence; indirect calls/vtables are specialized too.
- [ ] `restrict` is true (no aliasing), or an in-place variant exists; tails never read past the allocation.
- [ ] No single-use helper functions; setup is straight-line; no dead null checks; no magic numbers; no UB (signed overflow, bad shifts, type-punning casts).
- [ ] Compiles clean (`-Wall -Wextra -Werror`); passes `-fsanitize=address,undefined` (`-fsanitize=thread` for Part II).
- [ ] Hot loop inspected in asm under shipping flags; non-zero inputs + DCE barrier; cold/warm measured; dispatch fallback tested.
- [ ] Edge cases tested (`n = 0`, `1`, non-multiple-of-SIMD-width tails, wrap-around); measurements reported if performance changed.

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
- `perf_test/PERF_PROOFS.md` — runnable evidence; `make -C perf_test run-proofs` / `run-mt-proofs`.
