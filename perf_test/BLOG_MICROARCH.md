# Microarchitecture in the Wild: What Sixteen Pinned Benchmarks Actually Prove About Branch Prediction, Bypass Networks, ROB Capacity, Store Forwarding and Hugepages

**Code:** [`bench_microarch.c`](bench_microarch.c)  
**Raw output:** [`results_microarch.csv`](results_microarch.csv)  
**Build & run:**

```bash
cd perf_test
gcc -O3 -march=native -std=c11 -Wall -Wextra -Werror -I.. -I../mu \
    -o bench_microarch bench_microarch.c
taskset -c 0 ./bench_microarch
# or: make run-microarch
```

This is a collection of small, reproducible experiments, not a substitute for
reading Intel's optimization manual or using a full PMU/TMA workflow. Each
case isolates one mechanism, verifies a checksum, and prints both wall time
and serialized TSC ticks. The point is to make the mental model concrete:
**hardware resources are finite, forwarding is not magic, and the compiler
will happily optimize away your benchmark if you let it.**

---

## Testbed and method

- **CPU:** Intel Core i3-1125G4 (11th Gen, Tiger Lake / Willow Cove), 4 cores /
  8 threads, max turbo 3.7 GHz.
- **Caches:** L1d 48 KiB per core, L1i 32 KiB per core, L2 1280 KiB per core
  (20-way, 1024 sets, 64 B lines), L3 8 MiB shared.
- **OS/compiler:** Linux, gcc 16.1, `-O3 -march=native -std=c11`.
- **Pinning:** `taskset -c 0`.
- **Timing:** minimum of 7 repetitions (minimum rejects additive ISR/VM noise),
  measured with `CLOCK_MONOTONIC` (`ns/op`) and serialized `RDTSC`/`RDTSCP`
  with fences (`tsc/op`). The invariant TSC on this machine is 2.0 GHz, so
  **TSC ticks are not core cycles**; `ns/op` is the physical unit. Use ratios
  and the unscaled ns columns when comparing across machines.
- **Checksums:** each case returns a value that is checked every repetition.
  This matters: if the checksum is only consumed on the first of 7 reps, GCC
  may peel the first iteration and dead-code-eliminate the timed body in the
  remaining reps. We hit exactly that bug in an early hugepage test — the
  timer reported ~0.0001 ns/hop because the measured loop had disappeared.
  `res_take()` now consumes every checksum on every rep.

### Three benchmark traps we had to fix

These are part of the results, because each one initially produced a
misleading conclusion:

1. **Dead-code elimination after repetition peeling.** Keeping the result live
   on every rep prevents GCC from deleting later timed iterations.
2. **Compiler recursion folding.** A simple recursive function was turned into
   an O(1) arithmetic formula (`gcc -O3` closed-formed it). The RAS benchmark
   calls through a `volatile` function pointer so real `call`/`ret`
   instructions are emitted.
3. **One accumulator hiding memory latency.** The first 2D pitch test used a
   single `acc += a[...]` chain. The FP-add dependency latency (~4 cycles)
   limited the loop, masking the L1/L2 conflict misses completely. Using 8
   independent accumulators exposed the real 2–3x gap.
4. **A 4 KiB stride conflates L2 set conflicts with TLB misses.** The first
   hugepage test accessed one line at offset 0 of every 4 KiB page; those
   lines all collide in a subset of L2 sets, which dominated the measurement.
   The final test rotates the line offset within each page so the 512 KiB of
   counter lines spread across all 1024 L2 sets, leaving page-walk latency as
   the main variable.

---

## Results at a glance

| Case | Baseline | Optimized / alternate | Ratio | Mechanism |
|---|---:|---:|---:|---|
| STLF: matched 64-bit store→load | 0.300 ns/op | 5.425 ns/op partial overlap | **18.1x slower** | Store-forwarding width/offset mismatch |
| Bypass: `addsd`+`mulsd` dependency | 4.333 TSC/pair sum | 4.331 TSC/pair measured | ~1.00x | No extra bypass penalty here |
| Bypass: `addsd`→`sqrtsd` dependency | 9.218 TSC/pair sum | 11.913 TSC/pair measured | **+29%** | Scheduler/bypass path between FP units |
| Load ports: aligned same line | 0.136 ns/load | 0.273 ns/load split-line | **2.01x slower** | Each split load consumes two line accesses |
| ROB/scheduler sandwich | N=240: 264 TSC | N=256: 350 TSC | **+32.6%** | Finite in-flight window cliff |
| RAS: recursive call depth | depth 16: 1.403 ns/level | depth 64: 5.906 ns/level | **4.2x** | Return-stack overflow/mispredicted returns |
| 2D pitch: padded vs 4096 B stride | 0.302 ns/load | 0.872 ns/load power-of-2 | **2.89x slower** | L1/L2 set conflicts |
| Large write: NT vs normal stores | 0.106 ns/byte | 0.042 ns/byte | **2.53x faster** | No write-allocate/RFO pollution |
| Linear copy: software prefetch | 0.145 ns/byte | 0.145 ns/byte | 1.00x | Hardware stream prefetcher already wins |
| Dependent list vs array (AVX2) | 1.517 ns/elem | 0.113 ns/elem | **13.46x** | Dependent pointer chase vs independent SIMD |
| Dependent list vs array (scalar) | 1.517 ns/elem | 0.186 ns/elem | **8.16x** | Same, without SIMD width |
| Indirect gather: prefetch +64 | 4.446 ns/op | 3.912 ns/op | **1.14x faster** | Distance covers DRAM latency |
| Page walk: 2 MiB vs 4 KiB pages | 11.316 ns/hop | 3.921 ns/hop | **2.89x faster** | TLB/page-walk latency removed |

---

## 1. Store-to-load forwarding: width and offset matter

**Source:** `stlf_u64_u64()` and `stlf_u32_u64()` in `bench_microarch.c`.

```c
BENCH_NOINLINE static uint64_t stlf_u64_u64(void *ps, void *pl, uint32_t n,
                                             uint64_t x)
{
    __asm__ volatile(
        "1:\n\t"
        "movq %[x], (%[ps])\n\t"
        "movq (%[pl]), %[x]\n\t"
        "incq %[x]\n\t"
        "dec %[n]\n\t"
        "jnz 1b\n\t"
        : [x] "+r"(x), [n] "+r"(n)
        : [ps] "r"(ps), [pl] "r"(pl)
        : "memory");
    return x;
}
```

The assembly is exactly the loop we wrote:

```asm
stlf_u64_u64.constprop.0:
    mov    $0x1,%eax
    mov    $0xf4240,%edx
    mov    %rax,(%rdi)        ; store 8 bytes
    mov    (%rsi),%rax        ; load 8 bytes
    inc    %rax
    dec    %edx
    jne    ...
```

Results with a 1,000,000-iteration dependent loop:

| Variant | ns/op | tsc/op |
|---|---:|---:|
| 64-bit store → 64-bit load, same address | **0.300** | 0.600 |
| 64-bit store at +0 → 64-bit load at +1..+7 (partial overlap) | **5.425** | 10.83 |
| 32-bit store → 64-bit load, same address | **5.424** | 10.83 |

**Interpretation.** When a load exactly matches the width and location of an
in-flight store, the store buffer forwards the data with very low latency.
When the load only partially overlaps the store, or is wider than the store,
the line must be assembled or the load stalls/replays; here the cost jumps by
about **18x**. The practical rules are simple: keep store and load widths
consistent, avoid writing an object through separate narrow fields and then
reading it back as a wider type, and pack values in registers before storing
when the consumer will read the full width.

(The cache-line offset sweep at +0..+56 shows a small binary 0.300 vs 0.337 ns
difference between alternating offsets in one run; the dominant effect is
width/partial-overlap, not line offset.)

---

## 2. Bye-bye bypass assumption: latency is not always additive

**Source:** `fp_add_chain()`, `fp_mul_chain()`, `fp_sqrt_chain()`,
`fp_add_mul_chain()`, `fp_add_sqrt_chain()`.

Each chain is emitted with `.rept 100` so loop overhead is amortized; every
instruction depends on the previous result:

```asm
addsd  %xmm1,%xmm0
sqrtsd %xmm0,%xmm0
addsd  %xmm1,%xmm0
sqrtsd %xmm0,%xmm0
...
```

Measured latency per instruction (TSC ticks; 2.0 GHz TSC):

| Chain | ns/instr | TSC/instr |
|---|---:|---:|
| `addsd` | 1.086 | 2.167 |
| `mulsd` | 1.085 | 2.166 |
| `sqrtsd` | 3.532 | 7.051 |
| `addsd` + `mulsd` alternating (per pair) | 2.170 | 4.331 |
| `addsd` + `sqrtsd` alternating (per pair) | 5.966 | 11.913 |

Compare measured pair latency to the sum of the two standalone latencies:

- `addsd` + `mulsd`: expected `2.167 + 2.166 = 4.333`, measured **4.331**
  TSC/pair → essentially additive, no visible extra bypass penalty.
- `addsd` + `sqrtsd`: expected `2.167 + 7.051 = 9.218`, measured **11.913**
  TSC/pair → **29% longer than the sum**.

**Interpretation.** The simple “latency of a dependent pair = sum of
individual latencies” model is not universal. Different execution units and
bypass paths have different forwarding delays; an FP add feeding a sqrt is one
of the visible cases where the receiving uop waits longer than the nominal
execution latency. This is exactly why latency-critical dependency chains
sometimes need manual scheduling/reassociation (or a different algorithm)
rather than trusting the instruction-latency table.

---

## 3. Load ports and cache-line splits

**Source:** `loads_aligned_sameline()`, `loads_aligned_lines()`,
`loads_split_lines()`. Each loop body contains eight independent 64-bit
loads; the generated code is eight `mov` instructions per iteration:

```asm
loads_aligned_sameline:
    mov    (%rdi),%rdx
    mov    0x8(%rdi),%rax
    mov    0x10(%rdi),%rbx
    mov    0x18(%rdi),%r11
    mov    0x20(%rdi),%r10
    mov    0x28(%rdi),%r9
    mov    0x30(%rdi),%r8
    mov    0x38(%rdi),%rcx
    dec    %esi
    jne    loads_aligned_sameline
```

The split variant uses offsets `63, 127, ...`, so every 8-byte load crosses a
64-byte cache line boundary.

| Variant | ns/load | tsc/load | Relative |
|---|---:|---:|---:|
| Aligned, all 8 in one cache line | 0.136 | 0.271 | 1.00x |
| Aligned, 8 different cache lines | 0.137 | 0.273 | 0.99x |
| Unaligned, every load crosses a line | **0.273** | **0.544** | **0.50x throughput** |

**Interpretation.** The load ports can sustain roughly the same throughput
whether the eight aligned loads hit one line or eight different lines; the
limit is the number of load uops, not line diversity. A line-splitting load
costs two cache-line accesses for one instruction, halving throughput. This is
the quantitative version of “keep hot structures aligned and avoid straddling
cache lines in inner loops.”

---

## 4. The out-of-order window cliff

**Source:** `rob_probe()` / `run_rob()`. Two cold cache lines are flushed, then
the timed body is:

```asm
movq (%[p1]), %rax      ; cold load 1
.rept N
addq $1, %r8            ; N independent adds
.endr
movq (%[p2]), %r9       ; cold load 2
lfence
```

The two loads are independent. With a large enough out-of-order window, both
misses are in flight together and the total time is roughly one miss. Once the
N adds occupy enough in-flight slots, the second load cannot be allocated until
the first load completes and older work drains.

| N adds | min TSC/sample | median TSC/sample | min wall ns (cross-check) |
|---:|---:|---:|---:|
| 0 | 168 | 186 | — |
| 64 | 184 | 188 | 99 |
| 128 | 206 | 210 | — |
| 192 | 238 | 244 | 128 |
| 224 | 256 | 260 | — |
| 240 | **264** | **268** | — |
| 256 | **350** | **354** | 182 |
| 288 | 348 | 352 | — |
| 384 | 378 | 384 | — |
| 512 | 446 | 454 | 235 |
| 768 | 590 | 600 | — |

**Interpretation.** Between N=240 and N=256 the measured time jumps by about
**82 TSC ticks (~41 ns, +32%)** even though the instruction count only changes
by 16 adds. This is the finite-capacity effect the talk describes: a small
increase in independent work pushes the second cold load outside the window,
serializing two misses. The wall-clock cross-check shows the same cliff
(128 ns at N=192 vs 182 ns at N=256).

**Caveat:** this benchmark measures the *effective* in-flight capacity of the
frontend/scheduler/ROB path as a whole. It does not by itself identify whether
the limiting structure is the ROB, scheduler, load queue, or a combination;
that requires PMU counters and a more targeted microbenchmark. The general
lesson — “capacity cliffs exist and can cost tens of percent from one extra
instruction” — is directly demonstrated.

---

## 5. Predictable branches are cheap; BTB capacity is not isolated here

**Source:** `branch_probe()`. The body contains N predictable taken branches:

```asm
.rept N
testq %rax, %rax
jz    2f
nop; nop; nop
2:
.endr
```

All branches are consistently taken, so this measures throughput of predicted
branches, not misprediction recovery or BTB capacity:

| N branches | ns/branch | tsc/branch |
|---:|---:|---:|
| 1 | 0.293 | 0.585 |
| 8 | 0.420 | 0.838 |
| 64 | 0.454 | 0.907 |
| 256 | 0.493 | 0.985 |
| 512 | 0.458 | 1.282 |
| 1024 | 0.590 | 1.177 |
| 2048 | 0.639 | 1.276 |

**Interpretation.** Even 2048 predictable taken branches per iteration remain
sub-nanosecond per branch; there is no sharp BTB cliff visible from
conditional branches with a fixed taken outcome. This is consistent with the
front end and branch predictor handling a dense stream of predictable branches,
but it is **not** evidence for or against a particular BTB size. To expose BTB
capacity you need many distinct indirect-branch targets or aliasing
call/jump sites; misprediction costs are covered separately by the existing
branch/ILP benchmark suite.

---

## 6. Return Address Stack overflow: depth 16 → 32

**Source:** `ras_recurse()` and `run_ras()`. To stop GCC from closing the
recursion into a formula, the recursive call goes through a `volatile` function
pointer. The generated code has real `call`/`ret` instructions:

```asm
ras_recurse:
    test   %edi,%edi
    je     .base
    sub    $0x8,%rsp
    inc    %rsi
    dec    %edi
    call   *0x4b1d(%rip)      ; g_ras_recurse
    add    $0x8,%rsp
    inc    %rax
    ret
.base:
    mov    g_ras_sink(%rip),%rax
    xor    %rsi,%rax
    ret
```

| Recursion depth | ns/level | tsc/level | Relative |
|---:|---:|---:|---:|
| 4 | 1.570 | 3.135 | 1.00x |
| 8 | 1.308 | 2.611 | 1.20x |
| 16 | 1.403 | 2.800 | 1.12x |
| 32 | **3.869** | **7.724** | **0.41x** |
| 64 | 5.906 | 11.791 | 0.27x |
| 128 | 6.950 | 13.875 | 0.23x |
| 256 | 7.176 | 14.327 | 0.22x |

**Interpretation.** Up to depth 16, call/return pairs cost ~1.3–1.6 ns per
level. At depth 32 the cost jumps to ~3.9 ns/level, and beyond depth 64 it
stabilizes around ~6–7 ns/level. This is the Return Address Stack overflowing:
returns deeper than the hardware stack are mispredicted and the pipeline has
to recover from a return-branch misprediction on every deeper level. The cliff
between 16 and 32 places the effective capacity below 32 entries (consistent
with a 16-entry RAS on this core), though the test does not pinpoint the exact
entry count. Practical rule: avoid deep recursion and deep call chains in hot
paths, and prefer iterative or flattened state machines where the stack depth
would exceed the hardware RAS.

---

## 7. Power-of-two row pitch and cache-set conflicts

**Source:** `column_sum()` and `run_pitch()`. A 256×256 float matrix is
swept column-wise. The power-of-two pitch is 1024 floats (4096 B per row);
the padded pitch is 1040 floats (+64 B per row). The final version uses 8
independent scalar accumulators so the compiler emits:

```asm
vaddss (%rax),%xmm0,%xmm0
vaddss (%rax,%r11,4),%xmm7,%xmm7
vaddss (%rax,%r10,4),%xmm3,%xmm3
vaddss (%rax,%r9,4),%xmm6,%xmm6
vaddss (%rax,%r8,4),%xmm1,%xmm1
vaddss (%rax,%rdi,4),%xmm5,%xmm5
vaddss (%rax,%rsi,4),%xmm2,%xmm2
vaddss (%rax,%rcx,4),%xmm4,%xmm4
add    %rdx,%rax
```

Results for 20 vertical sweeps (each load count is 20 × 256 × 256):

| Row pitch | ns/load | tsc/load | Relative |
|---|---:|---:|---:|
| Power-of-two: 1024 floats (4096 B) | 0.872 | 1.741 | 1.00x |
| Padded: 1024+16 floats (4160 B) | **0.302** | **0.603** | **2.89x faster** |

(An earlier run measured 0.632 vs 0.302 ns/load, a 2.10x gap; the direction
and magnitude vary with core frequency and cache state, but padding
consistently wins.)

**Interpretation.** A 4096 B stride is a multiple of the cache-set indexing
period, so successive rows map to the same L1 set (and a small subset of L2
sets). With 256 rows competing for a 12-way L1 set, every column step
thrashes; padding by one cache line rotates the set index and removes the
conflict. For any 2D array indexed by a power-of-two stride, adding 64 B (or
otherwise perturbing the pitch) is often the cheapest optimization available.

---

## 8. Non-temporal stores on a large write-only buffer

**Source:** `fill_normal()` and `fill_stream()` in `run_write_stream()`.
A 64 MB destination (larger than the 8 MB L3) is filled with AVX stores.

| Store variant | ns/byte | tsc/byte | Relative |
|---|---:|---:|---:|
| `_mm256_store_ps` (normal) | 0.106 | 0.212 | 1.00x |
| `_mm256_stream_ps` + `_mm_sfence()` | **0.042** | **0.084** | **2.53x faster** |

**Interpretation.** Normal stores allocate destination lines in cache
(read-for-ownership/write-allocate), polluting L3 and consuming fill
bandwidth even though the old contents are never read. Non-temporal streaming
stores bypass that allocation and write full lines directly, giving a large
speedup for this write-only buffer. Caveats: the buffer must be write-only
from the program's perspective, 32-byte aligned for AVX, and a fence
(`_mm_sfence`) is required before other threads or normal loads observe the
data. Normal stores are still preferable if the destination will be read soon.

---

## 9. Software prefetch on a linear copy stream

**Source:** `copy_nopf()` and `copy_pf16()`. Both copy 32 MB with 32-byte
AVX loads/stores; the prefetch version inserts
`_mm_prefetch(src + i + 16*64, _MM_HINT_T0)` every 64 B.

| Variant | ns/byte | tsc/byte | Relative |
|---|---:|---:|---:|
| No software prefetch | 0.145 | 0.289 | 1.00x |
| `_mm_prefetch` 16 lines ahead | 0.145 | 0.289 | 0.99x |

The assembly shows the prefetch is really there:

```asm
copy_pf16:
    vmovdqa (%rsi,%rax,1),%ymm1
    vmovdqa 0x20(%rsi,%rax,1),%ymm0
    prefetcht0 (%rsi)          ; prefetch line 16 ahead in the unrolled loop
    vmovdqa %ymm1,(%rdi,%rax,1)
    vmovdqa %ymm0,0x20(%rdi,%rax,1)
```

**Interpretation.** On a contiguous linear stream the hardware prefetcher is
already keeping the pipeline fed; adding one software `prefetcht0` per 64 B
neither helps nor hurts measurably. The blanket rule “software prefetch
everything” is wrong. Software prefetching is most useful when the access
pattern is irregular or dependent enough that the hardware prefetcher cannot
predict it (see the gather test below), and even then the distance must be
tuned.

---

## 10. Dependent pointer chase vs independent array loads

**Source:** `sum_list()` and `sum_array()` / `sum_array_scalar()`. Both touch
256 elements in L1; the linked list is 256 nodes of 64 B (16 KiB), the array
is 256 `uint64_t` (2 KiB).

The list loop is a true dependency chain:

```asm
sum_list.constprop.0:
    ...
    add    0x8(%rdx),%rax        ; consume payload
    mov    (%rdx),%rdx           ; next pointer depends on previous load
    test   %rdx,%rdx
    jne    ...
```

The array loop has no address dependency, so GCC auto-vectorizes it:

```asm
sum_array.constprop.0:
    vpaddq (%rdx),%ymm0,%ymm0
    add    $0x20,%rdx
    cmp    %rdx,%rcx
    jne    ...
```

| Traversal | ns/elem | tsc/elem | Relative |
|---|---:|---:|---:|
| Linked-list pointer chase | 1.517 | 3.029 | 1.00x |
| Independent array (4 accum, auto-vectorized AVX2) | **0.113** | 0.225 | **13.46x faster** |
| Independent array (4 accum, scalar, no vectorization) | **0.186** | 0.371 | **8.16x faster** |

**Interpretation.** The list pays the full serial load-to-address latency on
every element; the array can issue many independent loads in parallel. Even
without SIMD, scalar independent loads are ~8x faster; AVX2 widens that to
~13x. This is the empirical basis for preferring `SoA`/arrays over
pointer-chasing structures when traversal is hot, and it explains why
hardware prefetchers cannot rescue a dependent linked list: the next address
does not exist until the current value arrives.

---

## 11. Irregular gather: prefetch distance matters

**Source:** `gather_0`, `gather_8`, `gather_16`, `gather_32`, `gather_64`.
A 16 MB random lookup table is indexed by 1M random indices; the prefetch
variants issue `prefetcht0` for `data[idx[i + D]]` D iterations ahead. The
generated loop (D=64) contains:

```asm
gather_64:
    ...
    mov    0x100(%rax),%esi       ; idx[i+64]
    prefetcht0 (%rcx,%rsi,4)      ; prefetch future random load
    mov    -0x4(%rax),%esi        ; idx[i]
    mov    (%rcx,%rsi,4),%esi     ; random load (dependent on idx value)
    add    %rsi,%rdx
    ...
```

| Variant | ns/op | tsc/op | Relative |
|---|---:|---:|---:|
| No software prefetch | 4.446 | 8.876 | 1.00x |
| Prefetch `idx + 8` | 4.880 | 9.742 | 0.91x (worse) |
| Prefetch `idx + 16` | 4.644 | 9.272 | 0.96x |
| Prefetch `idx + 32` | 4.440 | 8.865 | 1.00x |
| Prefetch `idx + 64` | **3.912** | **7.810** | **1.14x faster** |

**Interpretation.** For irregular indirect gathers, the hardware prefetcher
cannot see the future address stream, so a software prefetch can help — but
only once the distance covers the memory latency. Short distances (8–16)
mostly add instruction/uop overhead and can be worse than no prefetch; distance
32 breaks even; distance 64 gives ~14% here. The optimum depends on the
working-set size, memory latency, and loop issue rate, so it must be tuned per
pattern rather than hard-coded as a universal rule.

---

## 12. Hugepages: removing TLB/page-walk latency

**Source:** `run_hugepages()`. A 32 MB mapping is touched as 8192 4 KiB pages
(or 16 2 MiB pages) arranged as a random permutation. One cache line per page
holds the offset of the next line; the line offset within each page is rotated
(`((page >> 5) & 63) * 64`) so the 512 KiB of active lines spread across all
L2 sets. Each timed loop is a dependent pointer chase of 500,000 hops, so the
only large difference should be page translation, not cache set conflicts.

| Mapping | ns/hop | tsc/hop | Relative |
|---|---:|---:|---:|
| `MADV_NOHUGEPAGE` (4 KiB pages) | 11.316 | 22.592 | 1.00x |
| `MADV_HUGEPAGE` (2 MiB pages) | **3.921** | **7.827** | **2.89x faster** |

A separate `perf stat` check of the same dependent pattern confirmed the
mechanism: with 4 KiB pages it recorded roughly 496,000 `dTLB-load-misses` for
500,000 hops, while the 2 MiB mapping recorded only a few hundred. The 2 MiB
result matches the contiguous-cache pointer-chase control (~4–5 ns/hop).

**Interpretation.** With 4 KiB pages, 8192 active pages overflow the TLB and
each dependent hop waits on page-table walks; with 2 MiB pages, the 16-page
working set stays resident and the chase runs at L2-hit speed. This is the
correct way to demonstrate the hugepage claim: use a dependent access so page
walks cannot be hidden by memory-level parallelism, and avoid making the
stride itself a cache-set conflict. In `mu_lib`, this supports using
`mu_vm_arena_enable_hugepages` (or `madvise(MADV_HUGEPAGE)`) for large
random-access arenas and pointer-rich structures.

---

## What is *not* proven by these benchmarks

Being explicit about the limits is part of the experiment:

- **Prefetcher taxonomy and QoS / MSHRs.** These tests observe the aggregate
  effect of hardware prefetching on linear copies and irregular gathers. They
  do not distinguish adjacent-line, stream, stride, region, or pointer
  prefetchers, measure MSHR occupancy, or test prefetch QoS/arbitration.
- **BTB exact capacity.** The branch test only measures throughput of
  predictable taken conditional branches. It does not measure BTB size or
  associativity; misprediction recovery is in the existing branch benchmark.
- **Exact ROB capacity.** The cold-load sandwich shows a cliff between 240
  and 256 adds, but cannot separate ROB, scheduler, and load-queue limits
  without PMU counters.
- **Disabling hardware prefetchers** requires firmware/BIOS options and is
  not testable from an unprivileged process.
- **Full bypass network topology and all port restrictions.** One FP pair and
  one line-split load pattern are measured; this is not a complete execution
  port map or instruction-scheduling proof.
- **Physical alias / 4K-aliasing run-to-run variance.** These tests do not
  isolate virtual-to-physical alias effects or emulate different memory
  layouts.
- **Microarchitecture portability.** The exact capacities and penalties are
  for this Tiger Lake core; the *qualitative* cliffs are more general, but do
  not hard-code Intel-specific numbers into cross-platform guidance without
  re-measuring.

---

## How this maps back to `mu_lib` rules and skills

1. **Store/load width consistency** — measured 18x penalty for narrow/partial
   forwarding; keep `mu_lib` packed-field code and docs aligned with this.
2. **Dependent-chain scheduling** — `addsd`→`sqrtsd` shows a 29% penalty above
   the latency sum; keep the guidance that latency-critical chains need
   measured scheduling, not just instruction-latency addition.
3. **Alignment and split loads** — line-crossing loads cost 2x load-port
   bandwidth; keep hot structures 16/32/64-byte aligned as the skills advise.
4. **Finite out-of-order capacity** — one extra instruction can cost ~30% in a
   cold-miss window; avoid gratuitous work between dependent uses and keep hot
   loops small.
5. **Deep call stacks** — recursion depth >16 shows a 4x cost cliff; prefer
   iterative implementations for hot paths and keep call depth shallow.
6. **Power-of-two pitches** — 4096 B row stride is 2–3x slower than +64 B
   padded; this validates the padding guidance for 2D arrays and GPU-style
   framebuffers.
7. **Non-temporal stores** — 2.5x faster for large write-only buffers, with
   the write-only/alignment/fence caveats.
8. **Software prefetch is not free** — 0% gain on linear streams, 14% gain on
   irregular gather at the right distance, and regressions at short
   distances. The linear `MU_PREFETCH_READ` calls in `mu/mu_sort.h`'s radix
   sort loops were A/B-tested directly: across 5 alternating pinned rounds on
   7 u32/u64 key paths (with/without payload, 64K–262K keys), prefetch/no-
   prefetch median ratios were **0.996–1.007×** (e.g. 262K u64+payload 24-bit:
   17.728 vs 17.799 ns/key; full-range 64-bit: 38.191 vs 38.177 ns/key). No
   gain, so the linear prefetch calls were removed from `mu/mu_sort.h` to keep
   the scatter loops branchless and align with the hardware-prefetcher rule.
9. **Pointer chasing vs arrays** — 8–13x gap; supports the SoA/contiguous
   layout guidance and explains why prefetchers cannot fix linked lists.
10. **Hugepages** — 2.9x on a dependent page walk; supports the hugepage
    arena guidance for random-access workloads.

---

## Reproduce

```bash
cd /home/lk/newrenderer/external/mu_lib/perf_test
make bench_microarch
taskset -c 0 ./bench_microarch
```

The process writes `results_microarch.csv` in the current directory. The
console output includes the `objdump`-verifiable assembly names and the exact
checksums printed by each case. All numbers above are from a single pinned
run on the testbed described at the top; rerun on your own core before
treating any capacity threshold as universal.
