# Hot structs by value vs by pointer — benchmark

Rule under test (`AGENTS.md`):

> Hot structs ≤ 16 B by value; larger by `const T*`; spans as `(ptr, count)`.

## What was tested

Non-inlined functions taking a struct by value versus by `const T*`, for sizes
8, 16, 24, 32 and 64 bytes. Callees live in a separate translation unit
(`kernels.c`) and are called in a loop from `bench.c`; this prevents inlining
and interprocedural argument promotion from erasing the ABI difference. The
callee sums every 64-bit field, so all bytes are used.

- Host: x86_64 Intel Core i3-1125G4 (System V AMD64 ABI), Linux.
- Compilers: GCC 16.2.1, Clang 23.1.1.
- Flags: `-std=c11 -O2 -march=native -Wall -Wextra -Werror`.
- Run: pinned to CPU 0 with `taskset -c 0`, `N = 65536` calls per measurement,
  101 repetitions. All ten variants are measured round-robin in each repetition
  so CPU frequency drift affects them equally. Table shows **median ns/call**.
- Checksums for value and pointer variants matched for every size.

Build/run:

```sh
cc -std=c11 -O2 -march=native -Wall -Wextra -Werror -c kernels.c
cc -std=c11 -O2 -march=native -Wall -Wextra -Werror -c bench.c
cc -o bench bench.o kernels.o
taskset -c 0 ./bench
```

## Results

| Struct size | GCC by value | GCC `const T*` | GCC val/ptr | Clang by value | Clang `const T*` | Clang val/ptr |
|---|---:|---:|---:|---:|---:|---:|
| 8 B  | 0.836 | 0.837 | 1.00 | 1.003 | 1.337 | 0.75 |
| 16 B | 0.836 | 1.115 | 0.75 | 1.003 | 1.003 | 1.00 |
| 24 B | **1.507** | **0.861** | **1.75** | **1.507** | **1.007** | **1.50** |
| 32 B | **1.766** | 1.396 | 1.26 | 1.444 | 1.306 | 1.11 |
| 64 B | **2.336** | 1.415 | 1.65 | **2.106** | 1.739 | 1.21 |

(Values in ns/call; ratios are by-value divided by pointer, so >1 means pointer
is faster. This is one representative run; run-to-run noise is ~10–15 %.)

Observations:

- **8 B and 16 B by value are equal to or faster than a pointer.** They fit in
  registers; there is no stack copy.
- **24 B and larger are clearly faster by pointer on both compilers**
  (1.1–1.75× faster). The 32 B Clang result is the mildest case; stack copies
  can partly overlap with call latency, but the pointer is never slower.
- The **16 B cutoff is confirmed for x86-64 System V (Linux)**.

## Why: ABI codegen

On x86-64 System V, up to 16 bytes of aggregate are passed in two registers;
larger structs are passed in memory via a hidden copy on the caller's stack.

Clang 23, 24-byte struct:

```asm
; by value: callee reads the caller's stack copy
use24_val:
    mov  rax, QWORD PTR [rsp+0x10]
    add  rax, QWORD PTR [rsp+0x8]
    add  rax, QWORD PTR [rsp+0x18]
    ret

; by const pointer: callee reads through the pointer directly
use24_ptr:
    mov  rax, QWORD PTR [rdi+0x8]
    add  rax, QWORD PTR [rdi]
    add  rax, QWORD PTR [rdi+0x10]
    ret
```

For 16 bytes, Clang turns `s.v[0] + s.v[1]` into `lea rax, [rdi+rsi]; ret`
because both fields arrive in registers. For 24+ bytes the caller must store
the struct to the stack before every call and the callee reloads it.

## ABI caveat for Windows x64

The 16 B threshold is **not portable to the Windows x64 ABI**. Clang's MSVC ABI
target already passes a 16-byte struct through memory:

```llvm
; clang -target x86_64-pc-linux-gnu
define i64 @f16(i64 %0, i64 %1)

; clang -target x86_64-pc-windows-msvc
define i64 @f16(ptr nofree noundef readonly align 8 captures(none) %0)

; clang -target aarch64-linux-gnu
define i64 @f16([2 x i64] %0)
```

So once Windows is supported, the rule should be platform-specific: **≤ 16 B on
SysV x86-64 and AArch64, ≤ 8 B on Windows x64**, and use `const T*` above that.
The current rule is correct for the Linux-first phase.

## Verdict

The rule is **not suspicious in its performance claim** on Linux x86-64:
8/16 B by value are equal or faster, 24 B+ by value is slower than `const T*`,
and the 16 B boundary matches the ABI. The only correction is that the cutoff
is ABI-dependent; note the Windows x64 8 B limit for the future port.
