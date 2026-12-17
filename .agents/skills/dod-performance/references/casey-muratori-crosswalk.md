# Casey Muratori → this repository

The Performance-Aware Programming series and the essays below are the source
for several rules here. This page maps each lesson to the rule that enforces it
and the `mu_*` piece that implements it, so nobody re-derives the doctrine or
re-implements the tool.

The talks are evidence and procedure; `AGENTS.md` §1 is still the authority
(`docs/DOD_REFERENCE.md` §1 carries the longer rationale).

| Talk / essay | Lesson | Enforced in | Exists today |
|---|---|---|---|
| **"Clean" Code, Horrible Performance** | Organize by operation, not type. Fuse cases that differ only by a coefficient into a table; duplicating a hot loop for another layout is not a DRY violation. | `docs/DOD_REFERENCE.md` §4.4, §4.9, §12.6 | plain C; no library piece needed |
| **Waste** / **Removing Waste** | Five multipliers, in order: waste, IPC, SIMD, cache, threads. Delete redundant work before accelerating what remains. | `docs/DOD_REFERENCE.md` §1 R12, §2.5 | method only |
| **Instructions Per Clock** / **Analyzing Dependency Chains** | Break serial chains with 4–8 independent accumulators; Estrin over Horner. | `docs/DOD_REFERENCE.md` §5.9 | `perf_test/bench_branch_ilp_alu.c` |
| **In-order Interleaving** / **Block Interleaving** | Independent streams keep the scheduler fed; round-robin and block interleaving trade register pressure against cache footprint. | `docs/DOD_REFERENCE.md` §5.9 | no dedicated bench |
| **Single Instruction, Multiple Data** / Part 5 SIMD | Predicate → mask → blend, branchless abs, shuffles, transpose, gather. | `docs/DOD_REFERENCE.md` §7 | `mu/mu_simd.h` (4-wide baseline); wider kernels stay at the call site |
| **Caching** / **Cache Sets and Indexing** / **Unaligned Load Penalties** | Locality before instruction count; pad power-of-two pitches; unaligned loads that cross a line are not free. | `docs/DOD_REFERENCE.md` §2.5, §6.1, §6.12 | `mu/mu_columnar.h`; `perf_test/bench_alignment.c` measures the split-load cost |
| **Repetition Testing** | Report cold and warm separately; latency floors come from the minimum over many repetitions, not one lucky run. | `docs/DOD_REFERENCE.md` §2.6 | `mu/mu_bench.h` (median of batch means, stability cutoff, faults/RSS); `perf_test/bench_cold_warm.c` |
| **Page Faults** / **Powerful Page Mapping** / **Faster Reads with Large Pages** | First touch costs a fault; huge pages cut TLB and prefetch boundaries. | `docs/DOD_REFERENCE.md` §2.6, §6.13, §9.8 | `mu_bench_os_counters_now()` (minor/major faults, RSS); `mu/mu_vm.h`, `mu/mu_vm_arena.h` |
| **Memory-Mapped Files** / **2x Faster File Reads** / **Overlapping File Reads** | Map instead of copy; overlap I/O with computation. | `docs/DOD_REFERENCE.md` §6.13 | `mu/mu_files.h` (`mu_files_mmap_read`), `mu/mu_mmap_store.h` |
| **Reading ASM** / **Estimating Cycles** / **How to Use uops.info** | Read the hot loop; instruction costs come from the target µarch, not memory. | `docs/DOD_REFERENCE.md` §2.6, §12.7 | `perf_test/` + `perf annotate` workflow; `mu_bench --pmu` for cycles/instructions/IPC |
| **Selectively Preventing Optimizations** / **Dead Code Elimination Prevention** | A store to a static nothing reads is dead; `volatile` is not a barrier; `-flto` can defeat a local asm barrier. | `docs/DOD_REFERENCE.md` §2.6 | `MU_OPAQUE(x)` / `MU_SINK(x)` in `mu_macros.h`; `MU_BENCH_DO_NOT_OPTIMIZE` stays benchmark-local; `perf_test/test_macros_opaque.c` |
| **Branchless Absolute Value** / **SIMD Predicates** | Predication and masks instead of data-dependent branches. | `docs/DOD_REFERENCE.md` §5.3, §7 | `mu/mu_simd.h` |
| **Turns are Better than Radians** | Wrap angles in turns at API boundaries; convert at the libm call. | `docs/DOD_REFERENCE.md` §12.14 | `mu/mu_math.h` (`mu_turn_wrap`, `mu_turn_delta`, `mu_turn_lerp`, `mu_sin_turns`, `mu_cos_turns`, `mu_atan2_turns`, radian conversions); `perf_test/test_turns.c` |
| **The Pit of Success** | The fast, correct path is the default, not an opt-in. | `docs/DOD_REFERENCE.md` §12.6 | `mu_bench` auto-sizing; `mu_vm_arena` one-call reserve/commit |
| **Performance Excuses Debunked** | "Fast enough" and "the compiler will handle it" are hypotheses until measured. | `docs/DOD_REFERENCE.md` §2.4, §2.6 | method only |

## Implemented, with local evidence

Measured on `11th Gen Intel(R) Core(TM) i3-1125G4` (Tiger Lake, 2.0 GHz base,
4C/8T), pinned to CPU 0, GCC 16.2.1, `-O3 -march=native -std=c11
-Wall -Wextra -Werror`, `CLOCK_MONOTONIC_RAW`. These are local floors, not
universal constants; re-run before quoting them for another machine.

| Addition | Command | Result on this machine |
|---|---|---|
| `MU_OPAQUE` / `MU_SINK` | `make -C perf_test opaque-test` | 10 checks pass; the `-O3 -flto` binary still contains 8 FP ops in the noinline keep-alive kernel (objdump gate). Wall time is frequency-dependent; the gate is the surviving work, not the number |
| Turns helpers | `make -C perf_test turns-test` | 65 checks pass (wrap ties, shortest delta/lerp, trig and quadrant agreement) |
| Faults/RSS + PMU | `bench_fast_math --pmu --samples=5` | per-benchmark `pf minor/major`; `cyc/op`, `ins/op`, IPC, branch-miss %, cache-miss % where `perf_event_open` is permitted (`exclude_kernel=1`, works at `perf_event_paranoid=2`). RSS uses Linux `VmHWM`, not the exec-inherited `ru_maxrss` |
| Cold vs warm | `make -C perf_test cold-warm-bench` (64 MiB, 5 runs) | cold fill **896 ns/page, 16384 minor faults**; warm fill **432 ns/page, 0 faults**; warm scan **231 ns/page, 17.8 GB/s**; peak RSS 66.4 MiB |
| Data alignment | `make -C perf_test align-bench` (16 KiB L1 window, 128 passes) | 32-byte AVX load: off 0 **15.4 µs**, off 4 **25.8** (1.68x), off 16 **25.5** (1.66x), off 32 **15.7**, off 48 **26.1** (1.70x), page-crossing off 4072 **20.1** (1.31x). Ratios are stable across runs; absolute µs move with core frequency |
| Code layout | same run, `code.pad_*` | 0–56 bytes of padding around the aligned loop: **2.97–3.13 µs**, ~1.05x spread; no alignment cliff on this core |

## Remaining gaps

- **Loop-start alignment** could not be isolated with this compiler: GCC 16
  emits `.p2align 5` before the loop even with `-falign-loops=1` and
  `-fno-align-labels/-jumps/-functions`, so the padding changes the surrounding
  layout, not the loop start. A real A/B needs hand-written asm or a compiler
  that honours the flag; until then report it as code layout, as above.
- **Interleaving** still has no dedicated benchmark. §5.9 is the rule; add a
  paired interleaved/blocked stream bench when a real kernel needs the number.
- `mu_bench` samples one benchmark's batches consecutively, not interleaved
  round-robin across benchmarks. Order effects are visible on a noisy VM; use
  `--filter` per case or re-run in reverse order when comparing close rows.

Do not add the remaining items speculatively. Add one when a real workload
needs it, with before/after numbers per §2.4.
