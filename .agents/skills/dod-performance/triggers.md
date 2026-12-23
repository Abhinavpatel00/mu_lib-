# Trigger index — symptom → rule → file

<!-- Architecture adapted from Intel's `performance-patterns` skill
     (https://github.com/intel/intel-performance-skills, (C) 2026 Intel
     Corporation, MIT). The three-tier routing idea and the quick-match table
     format are theirs. The rows below are ours: every pattern Intel catalogs
     was already documented in `docs/DOD_REFERENCE.md`, most in more depth, so this file
     imports the *index*, not the content. -->

`docs/DOD_REFERENCE.md` is ~2,900 lines and `dod-performance/SKILL.md` is a procedure.
Neither answers "I am looking at this symptom — which rule applies?" This file does.
Load it first, match a row, then read only the cited section.

**Do not fix from memory.** The cited section carries the mechanism, the
measured speedup, and the traps. Several of these have a losing case that is
only documented there.

---

## A. From source — no profiling data

Our normal case: this environment has **no hardware PMU** (`perf` unavailable,
no root). Source signals are the primary trigger, not a fallback.

| Signal in the code | Rule | Read |
|---|---|---|
| `for (rows) if (row.flag) ...`, `switch (row.type)` in a per-row loop | Flag / enum-as-flow — split tables, specialize the kernel | `docs/DOD_REFERENCE.md` §1 #3, §4.1, §4.4, §4.5 |
| `switch (type)` cases differ only by a coefficient | Fuse into a table; duplicate the missing field so one expression covers all cases | §4.9 |
| `->next`, `->child`, `node->parent` walked in a hot loop | Pointer chasing — arrays, CSR, wide nodes (8–13× slower than independent array in `bench_microarch.c`) | §6.2, §10.15, §10.17, `perf_test/BLOG_MICROARCH.md` §10 |
| One FP accumulator: `sum += a[i]*b[i]`, running max/min | Serial dependency chain — 4–8 accumulators, Estrin | §5.9 |
| Several independent input streams in one loop, IPC still low | In-order or block interleaving | §5.9 |
| `_mm_*` / scalar float loop on an AVX2/AVX-512 host | Narrow SIMD — zipper upconversion | §7.16, §7.14 (lane trap) |
| Inline asm or intrinsics using `ymm`/`zmm0–15`, no `vzeroupper` before return or SSE call | Missing `vzeroupper` | §6.16 |
| Two+ pointer params, one written, no `restrict` | Missing `restrict` — overlap-check preamble kills vectorization | §6.4, §12.11 |
| `%` or `/` by a runtime value inside a loop | Division — mask, `fastrange32`, `fastmod`, Montgomery | §5.10 |
| Narrow store then wide load of the same bytes (`2×u32` → `u64`/`__m256`) | STLF stall / 4K aliasing (18.1× slower than matched 64→64 when partial/wide) | §6.11, `perf_test/BLOG_MICROARCH.md` §1 |
| Loads/fields straddling a 64 B cache line in a hot loop | Split-line load consumes two line accesses (2.01× slower) — align/pad | §6.12, `perf_test/BLOG_MICROARCH.md` §3 |
| 2D array with power-of-2 row pitch, accessed vertically | Cache-set thrashing — pad the pitch (2.10–2.89× faster) | §6.12, §3.9, `perf_test/BLOG_MICROARCH.md` §7 |
| `data[idx[i]]` gather with no prefetch | MLP / MSHR distance — tune lead distance (`+64` = 1.14×; `+8` = 0.91×) | §6.3, §6.14, `perf_test/BLOG_MICROARCH.md` §11 |
| `MU_PREFETCH` / `__builtin_prefetch` on a linear unit-stride stream | Measured dead end — hardware prefetcher already wins; remove | §6.8, §6.14, `perf_test/BLOG_MICROARCH.md` §9 |
| Deep recursion / call chain >16–32 frames in a hot path | Return Address Stack overflow — iterate/flatten (4.2× slower/level at depth 64) | §6.18, `perf_test/BLOG_MICROARCH.md` §6 |
| Long filler chain between two independent cold loads | Finite OoO window cliff — keep hot dependency window compact (+32.6% at 240→256 adds) | §6.18, `perf_test/BLOG_MICROARCH.md` §4 |
| Write-only multi-MB output buffer | RFO / write-allocate — streaming stores **2.53×** faster standalone, **1.63×** hot-L2 survival | §6.7, §6.15, `perf_test/BLOG_MICROARCH.md` §8 |
| `cmov` selecting between two *out-of-cache* addresses | CMOV trap — control dependence beats data dependence | §5.8 |
| Hot function calls an error reporter with no `cold` | Cold-path outlining (attribute on the **definition**) | §5.4, §5.12, §12.11 |
| `malloc`/`free` paired inside a loop | Per-frame churn — arena rewind, pool | §9.1, §9.7, §9.10 |
| Nullable field for optional data | Optional = membership in another table | §4.3, §12.5 |
| `bool` array used as a processing filter | Bitset / sparse set / existence table | §4.1, §4.2, §10.14 |
| Index built before any query needs it | Build indexes for hot repeated queries only | §10.2 |
| `qsort` / `std::sort` on numeric keys | Radix (`mu_sort.h`); SIMD quicksort is external (`numpy/x86-simd-sort`, not shipped) | §10.16, §10.7 |
| Function named `crc32c`, `cosine_similarity`, `hamming`, `jaccard`, `iou` | Known kernel — SIMD replacement exists | §7.15, §7.16 |
| Hand-written hash table | SwissTable / `unordered_dense` | §10.10, §13.1 |
| Linear/binary search over >1 MB static sorted data | Eytzinger + prefetch, or 16-ary S+Tree | §10.11 |
| Struct with fields consumed by different passes | Hot/cold split, SoA, or AoSoA | §3.2, §3.3, §3.11 |
| Chunked buffer with a **fixed** chunk size, editing a small document | Copy volume per edit scales with chunk size | `text-buffer-dod/references/chunked-text-buffers.md` |
| Fields written by different threads, no 64 B separation | False sharing | §6.6, §M.2 |
| `while (!cmpxchg(&lock,...))` with no prior read | TTAS | §M.3 |
| Mutex around a read-mostly lookup | Escalation ladder: mutex → rwlock → seqlock | §M.4 |
| `notify_all` / `pthread_cond_broadcast` to a pool | Thundering herd | §M.11, §18 |
| Global `count++` / atomic on a stats field | Per-CPU / per-thread stats, reduce at read | §M.2, §18 |
| Hot symbol lives in a system `.so` | Check the installed version before optimizing our code | §2.6 (the `libcrypto` pre-3.3 case) |
| Same literal repeated with no name (`0.58f`, `780.0f`, `1u << 5`) | Name the decision; `static const` by default, macro only for preprocessor/multi-token use | `AGENTS.md` §1 #16, `docs/DOD_REFERENCE.md` §12.13 |
| Angle wrapped with `fmodf(x, 2π)` or π constants in caller code | Store turns at boundaries; convert at the libm call | §12.14 |
| Two hot loops share a body but use different layouts | Intentional duplication, not a DRY violation | §12.6 |
| `float` math with `0.0`, `1.0`, `double` temporaries, or `printf("%f")` in the loop | Double promotion — stay in `float`; compile kernels with `-Wdouble-promotion` | §12.7 |
| `sinf`/`cosf`/`powf`/`expf`/`logf` per element | Libm call — vector math, rational approximation, or turns at the API | §12.14, §7.16 |
| `_mm256_i32gather_ps` on contiguous/AoS data, or random-index gather | Gather is slow and microcoded; transpose to SoA or use scalar loads | §6.14, §7.7 |
| Function pointer, vtable, or callback invoked per element | Indirect call — specialize, batch by callee, or replace with a coefficient table | §4.9, §5.1 |
| `%` or `/` by a loop-invariant value | Hoist the reciprocal / Lemire; the compiler may not strength-reduce | §5.10 |
| Hot struct has C bitfields or straddles a 64 B line | Packing/RMW and split loads — explicit masks + padding/alignment | §3.2, §6.12 |
| Large `float tmp[N]` / `char buf[N]` local in a hot function | Stack probe, cache footprint, stack overflow — arena or caller scratch | §9.1, §9.7 |
| Signed overflow, shift `>=` width, or pointer cast used for type punning | Undefined behaviour — unsigned math, `memcpy`, or a union with a documented ABI | §12.7 |
| Shipping `-march=native` binary, or AVX-512 assumed on every x86 | Illegal instruction / hybrid downclock — runtime dispatch + scalar/SSE2 fallback | §12.11 |
| `restrict` on a kernel that is also called in-place | Lying `restrict` is UB; add an in-place variant | §6.4 |
| Audio/physics decay tails fall into subnormal range | Denormal stalls — FTZ/DAZ at the subsystem boundary, strict IEEE for saves | §7.16 |

## B. From a profile — when a PMU is available

| Profile signal | Rule | Read |
|---|---|---|
| `vaddsd`/`vmulsd` >50 % of a hot loop (ignore zeroing `vxorpd`) | Scalar FP — vectorize | §7.1, §7.2, §7.3 |
| `src == dst` register on >40 % of samples + IPC < 0.5 | Serial accumulator | §5.9 |
| `xmm`/`ymm` on a wider CPU | Narrow SIMD | §7.16 |
| In-loop horizontal `shufps`/`vhaddps` right after `vmulps` | Layout — SoA, not in-loop transpose | §7.5, §7.7 |
| Overlap-check preamble before the vector body | Missing `restrict` | §6.4 |
| >30 % load wall, high LLC MPKI | Bandwidth/locality first — roofline, then layout | §2.5, §2.6, §6.1 |
| `HITM` / `perf c2c` cluster on one line | False sharing | §6.6, §M.2 |
| `other_assists.avx_to_sse` non-zero | Missing `vzeroupper` | §6.16 |
| `Frontend_Bound` > 15 % | I-cache / µop-cache — code size, cold outlining | §6.9, §5.12, §6.16 |
| `Bad_Speculation` > 15 % | Unpredictable branch — sort, predicate, or split | §5.1, §5.2, §5.3 |
| `Backend_Bound` > 20 %, memory-bound | Roofline / ECM before touching instructions | §2.6 |
| Hot symbol inside a system `.so` with a version gap | Library upgrade, not our code | §2.6 |
| `BR_INST_RETIRED.NEAR_TAKEN` high on an error path | Confirm <0.1 % taken rate, then `cold` | §5.12, §12.11 |

No PMU? Substitute `-g -fdump-tree-profile_estimate-lineno -dumpdir dump/` for
branch-probability questions (works on any arch, no counters), and
`perf_test/bench_memory_cache.c` / `bench_cold_warm.c` for locality questions.
Neither substitutes for a wall-clock A/B.

## C. Worth fixing without profiling confirmation

Structure alone predicts the problem strongly enough to justify the change.
**Still measure before/after** (§1 #12) — this list authorizes *attempting* the
fix, not skipping the measurement.

1. Missing `restrict` on non-aliased pointer params — §6.4
2. Missing `vzeroupper` after `ymm`/`zmm0–15` use — §6.16
3. Single FP accumulator in a hot loop — §5.9
4. `%`/`/` by a runtime value in a loop — §5.10
5. Per-row `if (flag)` / `switch (type)` — §4.1, §4.4
6. Pointer-chased hot loop — §6.2
7. `malloc`/`free` inside a loop — §9.7
8. Power-of-2 row pitch with vertical access — §6.12
9. Narrow store → wide load of the same bytes — §6.11
10. `cold` missing on an error path — §5.12
11. Fixed chunk size in a chunked buffer whose documents vary by 1000× —
    `text-buffer-dod`
12. Hot loop reports a suspiciously good number / asm shows it empty — dead
    work, not speed: use a real barrier and inspect at `-O3 -flto` — §2.6
13. Benchmark touches fresh pages on every run — cold vs warm; count faults
    and RSS — §2.6
14. A second pass recomputes what the first pass already had — remove or fuse
    the pass before optimizing either one — §2.5

## D. Measured dead ends — do not retry

This section has no counterpart in Intel's catalog. It exists because we
already paid for these measurements. Re-proposing them wastes a round.
Ratios are local evidence from the listed harness; rerun on your CPU/flags
before treating them as a target.

| Tried | Result | Evidence |
|---|---|---|
| SoA hot-field mirror beside `mu_ted`'s AoS segments, 5 variants | **0.84–0.90×** on range_edit. The segment header shares a cache line with the `offs[]` the descent reads anyway. The maintain-but-never-read control still lost ⇒ cost is write-side rebuild, not read-side misses. | `text-buffer-dod/references/chunked-text-buffers.md` §7 |
| `mu_loom` fanout 32 | Lost | `text-buffer-dod/references/chunked-text-buffers.md` §7 |
| Whole-region balanced chunking in `mu_loom` | 8955 vs 4272 ns greedy. Balancing *only* the 2-leaf split case is a win. | `text-buffer-dod/references/chunked-text-buffers.md` §7 |
| Branchless `__find64` | No effect | `text-buffer-dod/references/chunked-text-buffers.md` §7 |
| Software prefetch on a unit-stride stream | Never helps; hardware prefetcher already covers it. Copy A/B **1.00×**; `mu_sort.h` linear `MU_PREFETCH_READ` A/B **0.996–1.007×** (7 cases, 5 alternating pinned rounds) and was removed | §6.14, `perf_test/BLOG_MICROARCH.md` §9, `results_microarch.csv` |
| Deferring `trim_tail_start` to segment exit to fix the lost line start | Fixed **zero** failures. Real cause was the boundary start in `seg_insert`. | `text-buffer-dod/references/chunked-text-buffers.md` §5 |
| AVX-512 `unpacklo/hi_epi32` + `shuffle_i32x4` to interleave two arrays | Cannot produce `o0,l0,o1,l1,…`. Use two `permutex2var_epi32`. | local measurement (no artifact in tree) |

## E. Where the write-time checklist lives

Intel splits review-time and write-time guidance into separate files. Ours is
already split, just not by filename:

* **Writing new code** → `dod-performance/SKILL.md` Steps 1–7 (in order).
* **Reviewing code you are about to call done** → `AGENTS.md` §4 and
  `docs/DOD_REFERENCE.md` §15.
* **Choosing a container** → `docs/DOD_REFERENCE.md` §13.1, `references/mu-map.md`.
* **Writing SIMD** → load `simd-hardware-c`, then §7.14 and §7.16.
* **Anything multithreaded** → stop, finish single-core first, then load
  `multithreading-dod` and Part II.
