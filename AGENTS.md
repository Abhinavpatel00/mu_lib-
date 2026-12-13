# AGENTS.md — Data-Oriented C Contract (`mu_lib`)

> **Prime directive:** Lay data out for the loop you will run, remove branches the layout makes unnecessary, own memory explicitly, reuse `mu` (`mylib`), and measure every optimization claim.
> **Token discipline:** Read `.agent-map` first. Load `docs/DOD_REFERENCE.md` or `.agents/skills/*/SKILL.md` **only** when the task needs deep theory, SIMD, game-engine ECS/rendering, or multithreading. Use `.agents/skills/quota-saver/SKILL.md` when low on quota.

---

## 1. Binding Rules

1. **Data layout before algorithms.** Choose SoA vs AoS from the loop's access pattern.
2. **IDs over long-lived pointers.** Cross-frame/stored refs are value IDs/handles (with generation); pointers are call-scoped only.
3. **Existence over flags.** Active work lives in dedicated tables/bitsets/sparse-sets; never scan everything and branch on `bool`/`enum` flags in hot loops.
4. **No defensive null checks or `if` ladders that cannot fire in a working build.** Setup failures are fatal where they happen; validate once at boundaries. `assert`/`MU_ASSERT` invariants in debug only.
5. **No data-dependent branches in hot loops.** Sort, bucket, partition, or use predication/`min`/`max`.
6. **No pointer chasing.** Store graphs/trees in flat arrays (`mu_csr.h`, `mu_eytzinger.h`).
7. **1NF cells.** One atomic value per cell; no arrays-in-rows or nullable members.
8. **Optional facts = table membership**, not nullable fields.
9. **Explicit stream direction.** Separate read-only, read-write, and write-only streams.
10. **`restrict` on non-aliasing pointer pairs** so the compiler can vectorize.
11. **Own your memory.** One allocator strategy per region (arenas, pools, handles); no scattered `malloc` in hot code.
12. **Remove waste, then measure before & after.** Delete redundant passes before optimizing; no optimization claim without a number.
13. **Prefer `mu` (`mylib`).** Reuse `mu/*.h` or add small reusable primitives there rather than reinventing locally.
14. **Never apply rules blindly.** SIMD, SoA, branchless, and streaming stores all have losing cases — verify with measurements.
15. **No unnecessary helper functions.** A helper needs `>=2` call sites, a callback signature, or a distinct transform; length alone is not a reason.
16. **Name the value, not the number.** Tunables/thresholds/capacities get names (`static const` default; macro only for preprocessor/multi-token use).

---

## 2. C Style, Build & ABI

- **Compile flags:** `cc -std=c99 -O2 -Wall -Wextra -Werror -fno-strict-aliasing -march=native -D_POSIX_C_SOURCE=199309L`
- **Verify repo:** `sh perf_test/check_headers.sh` (all `mu/*.h` standalone in C99/C11/C++14) · `make -C perf_test <module>-test` (e.g. `ds-test`, `scratch-test`, `offset-test`, `math-test`).
- **Linkage:** Most `mu/*.h` are header-only; compile `mu.c` (1 TU) only when using `mu_bitset`, `mu_bulk_storage`, `mu_chunked_array`, `mu_id_pool`, `mu_multi_index`, `mu_sparse_set`, `mu_offset_allocator`, or `mu_profile`.
- **Fixed-width types** (`uint32_t`, `int32_t`, `size_t`) in data/serialized structs; never raw `int` in persisted layouts.
- **SysV x86-64 ABI:** Keep hot by-value structs `<= 16` bytes (e.g. `{ ptr, uint32_t len }`) so they pass/return in 2 registers.
- **Comments:** Explain **why** (invariant, hardware reason, tradeoff), never *what*.
- **Alignment & proofs:** `MU_STATIC_ASSERT` layout/size facts; `__builtin_assume_aligned` / `__builtin_unreachable` only when proven.

---

## 3. `mu/*.h` Quick Matrix (Pick by Access Pattern)

| Need | Header (`mu/*.h`) |
|---|---|
| Hot dynamic array / stack scratch / slice | `mu_array.h`, `mu_small_vec.h`, `mu_span.h` |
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
- [ ] No random branches or bool/enum dispatch in hot loops; state is existence.
- [ ] No single-use helper functions; setup is straight-line; no dead null checks; no magic numbers.
- [ ] Compiles clean (`-Wall -Wextra -Werror`); passes `-fsanitize=address,undefined` (`-fsanitize=thread` for Part II).
- [ ] Edge cases tested (`n = 0`, `1`, non-multiple-of-SIMD-width tails, wrap-around); measurements reported if performance changed.

---

## 5. On-Demand Reference & Skills

Load **only** the file needed for the current task:
- `docs/MU_API_CHEATSHEET.md` — exact 1-line C signatures for top `mu/*.h` modules.
- `docs/DOD_REFERENCE.md` — full DOD manual, quantitative models, examples, §M.1–§M.12 concurrency.
- `.agents/skills/dod-performance/SKILL.md` — single-threaded DOD & memory layout.
- `.agents/skills/simd-hardware-c/SKILL.md` — x86-64, SWAR, BMI2, AVX2/AVX-512.
- `.agents/skills/game-engine-dod/SKILL.md` — frame, ECS, culling, animation, rendering.
- `.agents/skills/multithreading-dod/SKILL.md` — Part II multithreading.
- `.agents/skills/quota-saver/SKILL.md` — ultra-lean low-token mode + `.agent-map`.
