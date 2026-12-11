# `mu/mu_bignum.h` — big integers for lifetime totals

```c
#define MU_BIGNUM_LIMBS 32u          /* optional: 32 limbs = 288 digits */
#include "mu/mu_bignum.h"

mu_bignum total_score;
mu_bignum_zero(&total_score);
mu_bignum_add_u64(&total_score, run_score);

char text[32];
mu_bignum_to_short(&total_score, text, sizeof text);
/* 0 -> "0", 1234 -> "1.23K", 1e15 -> "1e15" */
```

## Why it exists

`uint64_t` is the right type for a run score and the wrong type for a number that
keeps growing across every run. A lifetime score, total birds freed, or an
incremental/Balatro-shaped game can pass 2^64. Wrapping is silent corruption;
this header makes overflow **saturate** and report `false`, so the number stays
printable and savable.

## Representation

- Unsigned only.
- Little-endian limbs in base **1,000,000,000** (`1e9`), nine decimal digits
  per limb.
- `used == 0` is zero; the top live limb is never zero.
- `MU_BIGNUM_LIMBS` defaults to **32** = **288 decimal digits**. Override it
  before including the header if a game needs more:

  ```c
  #define MU_BIGNUM_LIMBS 64u   /* 576 digits */
  #include "mu/mu_bignum.h"
  ```

The limb count is part of the type. If a `mu_bignum` is stored in a save record,
pin `MU_BIGNUM_LIMBS` in the translation unit that owns the record so a later
default change cannot silently change the file layout.

## API

| group | calls |
| --- | --- |
| value | `mu_bignum_zero`, `mu_bignum_max`, `mu_bignum_copy`, `mu_bignum_sanitize`, `mu_bignum_is_zero`, `mu_bignum_cmp` |
| conversion | `mu_bignum_from_u64`, `mu_bignum_to_u64`, `mu_bignum_from_dec`, `mu_bignum_to_dec` |
| arithmetic | `mu_bignum_add`, `mu_bignum_add_u64`, `mu_bignum_sub`, `mu_bignum_sub_u64`, `mu_bignum_mul`, `mu_bignum_mul_u32`, `mu_bignum_mul_u64`, `mu_bignum_div_u32`, `mu_bignum_mod_u32`, `mu_bignum_pow_u32` |
| display | `mu_bignum_to_short` (`K/M/B/T`, then scientific) |

`mu_bignum_to_dec` follows `snprintf` length semantics: it returns the number of
characters the value needs, writes at most `cap - 1` digits, and always
NUL-terminates when `cap > 0`.

## Overflow policy

| operation | failure | result |
| --- | --- | --- |
| add / mul / pow | capacity would be exceeded | `false`; result is `mu_bignum_max` (`999...999`) |
| subtract | `a < b` | `false`; result is zero |
| divide by zero | `d == 0` | `false`; result is zero |
| `to_u64` | value does not fit | `false`; `*out` untouched |

No operation wraps, allocates, or writes outside its operands.

## Loading from disk

A raw `mu_bignum` is a plain struct and can be written with the rest of a save
record, but bytes from disk are untrusted. Call `mu_bignum_sanitize` after a
load. It rejects `used > MU_BIGNUM_LIMBS`, limbs `>= 1e9`, and trims a zero top
limb.

## Display

`mu_bignum_to_short` prints values below 1,000 verbatim, then:

```text
1.23K   4.56M   7.89B   1.23T   1.23e15
```

Trailing fractional zeros are removed (`1000 -> 1K`, `100000 -> 100K`).

## Limits

- No signed values, no big-by-big division, no floating point, no allocation.
- Multiplication is schoolbook O(n²); at 32 limbs that is 1,024 limb products
  per multiply, which is irrelevant for a score or a save commit and too slow
  only if a game multiplies big numbers every frame.
- `mu_bignum_to_short` uses a stack buffer sized by
  `MU_BIGNUM_DEC_CAP`; at the default 32 limbs that is 289 bytes.

## Gate

```sh
make -C perf_test bignum-test
```

8,079 checks: u64 round trips, limb carries/borrows, known 2^100 and 10^30
literals, `UINT64_MAX + 1`, random 32-bit add/multiply against `uint64_t`,
decimal parse/print, every short-display boundary, saturation, and sanitizing
corrupt records.
