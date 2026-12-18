# Bitfields in hot arrays — benchmark and rationale

The upstream `mu_lib/AGENTS.md` rule is:

> **Hot-row hygiene:** no C bitfield structs in hot arrays (packing/signedness/RMW)

This directory contains the reproduction for that rule. Short version:

- **The rule is not supported as a blanket “bitfields are always slower” claim.**
  Scalar reads and compound updates measured equal. GCC 16 made bit-field
  toggle loops 1.6–2.25× slower than explicit masks; Clang 23 was equal or
  slightly faster for bit-fields. Auto-vectorisation is compiler-dependent and
  sometimes makes explicit masks *slower*.
- **The rule is supported by layout, signedness and concurrency**:
  bit-field layout/size changes across targets, plain `int` bit-field
  signedness is implementation-defined, and adjacent bit-fields are one memory
  location in C11, so two threads updating different bit-fields race (TSan
  confirms). Updates are read-modify-write and you cannot take the address of a
  bit-field or make one `_Atomic`.

The practical rule should therefore be: **avoid C bit-field structs in hot
rows, ABI/serialized data and concurrently updated data; use explicit masks
with named constants or SoA arrays instead.** Keep bit-fields out of hot rows
by default, but justify it on predictability and data-race safety, not on a
promised scalar speed win.

## Files

| File | Purpose |
|---|---|
| `bench.c` | Throughput benchmark: bit-field row vs explicit `uint16_t`/`uint32_t` mask vs SoA |
| `layout.c` | Host `sizeof`/`_Alignof` and plain-`int` bit-field signedness probe |
| `target_layout.c` | Freestanding probe compiled for several ABIs with `clang -target` |
| `race.c` | TSan demo: adjacent bit-fields vs separate fields vs one shared mask word |

## Environment and method

- Host: x86_64, Intel Core i3-1125G4 (8 logical CPUs), Linux.
- Compilers: GCC 16.2.1, Clang 23.1.1.
- Build: `-std=c11 -O3 -march=native -DNDEBUG -Wall -Wextra`; scalar numbers use
  `-fno-tree-vectorize` (GCC) or `-fno-vectorize -fno-slp-vectorize` (Clang).
- Run: pinned to CPU 0 with `taskset -c 0`, `N = 262144` rows, 4 warmup calls,
  101 measured repetitions; table shows **median ns per row**. Differences below
  ~5–10 % are within run-to-run/frequency noise.
- Two row layouts, all variants logically identical and verified by checksum:
  - **Wide**: 20 bytes, `{ uint32_t id; float x,y,z; flags }`
  - **Compact hot**: 8 bytes, `{ uint32_t id; flags }`
  - `flags` = 4 one-bit bools + 4-bit layer + 8-bit material (16 bits total).
  - Bit-field version uses `unsigned int` bit-fields; explicit versions use
    `uint16_t flags` or `uint32_t flags` with named `F_*` shift/mask constants.
    SoA versions use separate `float`/`id` and `uint16_t flags` arrays.

Build/run:

```sh
cc -std=c11 -O3 -march=native -DNDEBUG -o bench bench.c
cc -std=c11 -O3 -march=native -DNDEBUG -fno-tree-vectorize -o bench_gcc_novec bench.c
cc -std=c11 -O3 -march=native -DNDEBUG -fno-vectorize -fno-slp-vectorize -o bench_clang_novec bench.c
taskset -c 0 ./bench_gcc_novec 262144 101
taskset -c 0 ./bench_clang_novec 262144 101
```

## Scalar throughput (no auto-vectorisation)

Median ns/row; `mask16` is the same logical layout as the bit-field version.

| Workload | GCC bitfield | GCC mask16 | GCC SoA16 | Clang bitfield | Clang mask16 | Clang SoA16 |
|---|---:|---:|---:|---:|---:|---:|
| Wide read (branchy) | 3.036 | 2.972 | 2.866 | 3.343 | 3.357 | 3.323 |
| Wide mutate (toggle + bump layer) | 1.130 | 1.246 | — | 1.581 | 1.557 | — |
| Wide set selected | 0.562 | 0.520 | — | 0.546 | 0.554 | — |
| Wide toggle selected | **0.856** | **0.543** | — | 0.534 | 0.567 | — |
| Compact scan (sum material) | 1.125 | 1.084 | 1.089 | 1.215 | 1.121 | 1.122 |
| Compact set selected | **0.409** | **0.320** | — | 0.304 | 0.336 | — |
| Compact toggle selected | **0.789** | **0.351** | — | 0.372 | 0.383 | — |
| Compact read (visible + fields) | 2.082 | 2.130 | — | 2.263 | 2.266 | — |
| 8-bit set selected | **0.435** | **0.341** (`mask8`) | — | 0.330 | 0.353 (`mask8`) | — |
| 8-bit read | 2.062 | 2.038 (`mask8`) | — | 2.188 | 2.149 (`mask8`) | — |

`mask32` compact results were within ~2–7 % of `mask16` (GCC 0.341/0.352
ns/row for set/toggle; Clang 0.355/0.380).

Observations:

- **Reads and compound mutations are equal.** Bit-field reads and the
  branchy/compound update loops are within noise of explicit masks on both
  compilers. There is no general “bit-field load is slower” effect.
- **GCC 16 scalar bit-field toggles/sets are slower** — up to 2.25× for compact
  toggle (`0.789` vs `0.351` ns/row), 1.58× for wide toggle, 1.28× for compact
  set. See codegen below.
- **Clang 23 shows no bit-field penalty**; bit-fields are equal or slightly
  faster in these kernels.
- SoA is not automatically faster for these scalar branchy kernels; it mainly
  matters when a loop can be vectorised or fields are touched sparsely.

### Default `-O3 -march=native` (auto-vectorisation on)

Default builds were also measured (101 reps). The result is compiler-specific
and reinforces that this is not a clean vectorisation rule:

- **Clang** auto-vectorised compact 8-byte `set`/`toggle` for 8- and 16-bit flag
  variants: bit-field/mask16 ≈ 0.19–0.24 ns/row, while `mask32` was unexpectedly
  *slower* at ≈ 0.53–0.59 ns/row in the same loop shape. Clang still had
  bit-field vs mask16 essentially equal.
- **GCC** did not turn the compact mask loops into a win for toggle: compact
  toggle was bit-field `0.755` vs mask16 `0.401` vs mask32 `0.371` ns/row
  (again ~2× slower for the bit-field). Wide/compact reads remained equal.

So “explicit masks unlock SIMD, bit-fields block SIMD” is not a reliable
takeaway from this experiment; vectorisation is too compiler- and layout-
sensitive. Measure the specific loop.

## Why GCC scalar bit-field RMW loses

GCC 16 `-fno-tree-vectorize`, compact 8-byte row, toggling one bit:

```asm
; explicit uint16_t mask: one memory RMW instruction (loop unrolled by 2)
xor   WORD PTR [rax], 0x4
xor   WORD PTR [rax+0x8], 0x4

; bit-field: load byte, mask/not/or in registers, store byte
movzx eax, BYTE PTR [rdi+0x4]
mov   edx, eax
and   eax, 0xfffffffb
not   edx
and   edx, 0x4
or    eax, edx
mov   BYTE PTR [rdi-0x4], al
```

Clang emits a single memory XOR for bit-fields too, which explains why its
bit-field toggle is equal to the mask version. Both compilers still emit
read-modify-write on the shared storage unit — the explicit mask just lets GCC
use the cheaper RMW instruction and unroll consistently.

## Layout and signedness

C11 6.7.2.1p11 leaves layout and signedness implementation-defined: whether a
bit-field may straddle an allocation unit, allocation order/alignment, and
whether a plain `int` bit-field is signed or unsigned. Fixed-width typedef
bit-fields (`uint8_t`, `uint16_t`, …) are also only portable as an
implementation-defined bit-field type; `_Bool`, `signed int` and `unsigned int`
are the standard types.

Host probe (`layout.c`, GCC 16 and Clang 23 agree here):

```
A  sizeof= 8 alignof= 4   { unsigned a:3; unsigned b:30; }
B  sizeof= 4 alignof= 4   { unsigned char a:4; unsigned int b:20; }
C  sizeof= 8 alignof= 8   { unsigned int a:3; unsigned long long b:3; }
D  sizeof= 4 alignof= 4   { unsigned char a:4; unsigned short b:4; unsigned int c:4; }
E  sizeof= 8 alignof= 4   { unsigned a:1; unsigned :0; unsigned b:1; }
G  sizeof= 4 alignof= 4   { int a:3; }
H  sizeof= 1 alignof= 1   { unsigned char a:1; unsigned char b:1; }
I  sizeof= 4 alignof= 4   { unsigned a:1; unsigned b:1; }
plain int:3 assigned 7 -> -1 (signed)
```

Cross-target sizes (`target_layout.c` compiled with `clang -target`, LLVM IR
array lengths; 4 architectures/ABIs):

| Struct declaration | x86_64 Linux | i686 Linux | x86_64 Windows (MSVC ABI) | aarch64 Linux |
|---|---:|---:|---:|---:|
| `A`: `u32 a:3; u32 b:30;` | 8 | 8 | 8 | 8 |
| `B`: `u8 a:4; u32 b:20;` | 4 | 4 | **8** | 4 |
| `C`: `u32 a:3; u64 b:3;` | **8** (align 8) | **4** (align 4) | **16** (align 8) | 8 |
| `D`: `u8 a:4; u16 b:4; u32 c:4;` | 4 | 4 | **8** | 4 |
| `H`: `u8 a:1; u8 b:1;` | 1 | 1 | 1 | 1 |
| `I`: `u32 a:1; u32 b:1;` | 4 | 4 | 4 | 4 |

The Windows column is from Clang’s MSVC ABI target, not a native MSVC run; it
still demonstrates that the same declaration can change size/layout when the
ABI changes. Conclusion: never serialize bit-field struct memory or expose it
in a public/ABI boundary.

## Concurrency: adjacent bit-fields are one memory location

C11 3.14 defines a memory location as an object of scalar type **or a maximal
sequence of adjacent bit-fields all having nonzero width**. Therefore two
threads writing two different adjacent bit-fields in the same struct are
updating the same memory location without synchronisation — a data race — even
though the source fields have different names. Two ordinary scalar fields are
two distinct memory locations.

`race.c` runs two threads updating two different fields of one shared struct,
compiled with `-fsanitize=thread -O1 -g` (both GCC and Clang agree):

| Case | Shared struct | TSan result |
|---|---|---|
| `bits` | `unsigned visible:1; unsigned selected:1;` | **data race**, exit 66; 1-byte write on the same byte |
| `fields` | `uint8_t visible; uint8_t selected;` | clean, exit 0 |
| `maskword` | `uint8_t flags;` (`|= 1` vs `|= 2`) | **data race**, exit 66 |

The `maskword` case is the fairness check: an explicit mask word shared by two
threads also races. Replacing bit-fields with one shared mask does not by
itself make concurrent updates safe. The difference is that explicit scalar
fields / SoA / `_Atomic` words let you separate the memory locations; a
bit-field cannot be `_Atomic`, and its address cannot be taken.

## Verdict and rule wording

“No C bitfield structs in hot arrays” is worth keeping as a default, but for
the right reason:

1. **Portability/ABI:** layout and signedness are implementation-defined; the
   same declaration changed size from 4 to 16 bytes across targets above.
2. **Concurrency:** adjacent bit-fields share a memory location (TSan race);
   RMW on a shared storage unit is implicit, and you cannot make a bit-field
   atomic or take its address.
3. **Codegen:** GCC 16 was up to ~2.25× slower on hot toggle loops and ~1.3×
   slower on set loops; this is compiler-specific (Clang was equal), so it is
   supporting evidence, not the primary justification.

Root `AGENTS.md` has been updated to state this rationale and link here.
If profiling ever justifies packing in a hot row, prefer explicit
`uint8_t`/`uint16_t`/`uint32_t` masks with named constants or SoA arrays; if a
C bit-field is used, keep it private (not serialized, not ABI, not public) and
single-writer.
