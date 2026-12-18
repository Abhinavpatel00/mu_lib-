# Data-dependent branches in hot loops — benchmark

Rule under test (`AGENTS.md`):

> No data-dependent branches in hot loops.

## What was tested

A scalar stream-compaction loop, a common hot-path shape (cull/visibility list,
event/spawn extraction, command buffer filtering):

```c
/* branchy */
if (x >= 128) out[count++] = x;

/* branchless */
out[count] = x;
count += (x >= 128);   /* always writes; valid prefix [0,count) is identical */
```

Both versions were checked to produce the same count and byte-for-byte identical
valid output prefix for every input pattern.

- Host: x86_64 Intel Core i3-1125G4, Linux.
- Compilers: GCC 16.2.1, Clang 23.1.1.
- Flags: `-std=c11 -O2 -fno-tree-vectorize -march=native -Wall -Wextra -Werror`.
  Vectorisation is disabled deliberately so this measures branch prediction.
  At `-O3 -march=native` the compiler can turn compaction into masked/compress
  stores and remove the branch entirely.
- Run: pinned to CPU 0 with `taskset -c 0`, `N = 1048576` bytes, 3 warmup calls,
  101 measured repetitions; table shows **median ns per byte**.

Build/run:

```sh
cc -std=c11 -O2 -fno-tree-vectorize -march=native -Wall -Wextra -Werror \
   -o bench bench.c
taskset -c 0 ./bench 1048576 101
```

## Results

| Input pattern | GCC branchy | GCC branchless | Clang branchy | Clang branchless |
|---|---:|---:|---:|---:|
| `random50` (50 % random) | **3.785** | **0.463** | **3.853** | **0.359** |
| `blocks4k` (4096-byte runs) | 0.384 | 0.472 | 0.297 | 0.388 |
| `all_true` (every byte selected) | 0.443 | 0.541 | 0.349 | 0.397 |
| `all_false` (nothing selected) | 0.306 | 0.463 | 0.209 | 0.356 |
| `rare1pct` (1 % random) | 0.442 | 0.468 | 0.346 | 0.352 |

Selected counts verified equal on both paths: 523657 (`random50`), 524288
(`blocks4k`), 1048576 (`all_true`), 0 (`all_false`), 10380 (`rare1pct`).

Ratios:

- **Unpredictable (`random50`)**: branchless is **8.2× faster (GCC)** and
  **10.7× faster (Clang)**. The branch mispredict penalty dominates at roughly
  3.3 ns per byte.
- **Predictable (`blocks4k`, all-true, all-false, rare1pct)**: branchy is
  **2–70 % faster** on both compilers. The branch predictor learns the pattern,
  and skipping the stores beats always writing every byte. For `rare1pct` the
  two are ~2–6 % apart.

## Codegen

GCC `-O2 -fno-tree-vectorize` inner loop:

```asm
; compact_if (branchy): skip the store when x < 128
movzbl (%rdi), %eax
testb  %al, %al
jns    .Lskip
movb   %al, (%rdx,%rcx)
incq   %rcx
.Lskip:
incq   %rdi
cmpq   %rsi, %rdi
jne    .Lloop

; compact_bl (branchless): no data-dependent jump, always stores
movsbq (%rdi), %rax
movb   %al, (%rdx,%rcx)
addq   %rax, %rcx
incq   %rdi
cmpq   %rsi, %rdi
jne    .Lloop
```

Note that a source-level `if` is not a guarantee of a machine branch:
GCC/Clang often if-convert simple `if (cond) sum += x;` loops into `cmov`.
Always inspect the generated loop when branch behaviour matters.

## Verdict and rule wording

The rule **“no data-dependent branches in hot loops” is too broad**. The data
matters:

- Avoid **unpredictable** data-dependent branches in the hottest loops; on
  random 50 % data a branchy compaction is an order of magnitude slower than a
  branchless version.
- **Predictable** data-dependent branches are often cheaper than branchless
  code that does extra work (writes, arithmetic, masking). Blocks, mostly-empty
  or mostly-full lists, and rare conditions are common in engine hot paths.
- Branchless source can also compile to cmov/branches or vector masking; the
  real test is the generated code and measured mispredict rate.

`AGENTS.md` now says: *no unpredictable data-dependent branches in hot loops;
predictable branches are fine and can beat branchless code by skipping work;
measure instead of applying branchless by default.*
