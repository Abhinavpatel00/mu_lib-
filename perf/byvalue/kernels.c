/* kernels.c — non-inlined callees in a separate translation unit.
 *
 * Keeping these out of the benchmark TU prevents inlining/IPA from erasing
 * the ABI difference between passing a struct by value and passing a pointer.
 */
#include "kernels.h"

uint64_t use8_val(S8 s) { return s.v[0]; }
uint64_t use16_val(S16 s) { return s.v[0] + s.v[1]; }
uint64_t use24_val(S24 s) { return s.v[0] + s.v[1] + s.v[2]; }
uint64_t use32_val(S32 s) { return s.v[0] + s.v[1] + s.v[2] + s.v[3]; }
uint64_t use64_val(S64 s) {
    uint64_t acc = 0;
    for (int i = 0; i < 8; i++) acc += s.v[i];
    return acc;
}

#define DEF_PTR(SZ)                                      \
    uint64_t use##SZ##_ptr(const S##SZ *s) {             \
        uint64_t acc = 0;                                \
        for (int i = 0; i < (int)(sizeof(s->v) / sizeof(s->v[0])); i++) \
            acc += s->v[i];                              \
        return acc;                                      \
    }

DEF_PTR(8)
DEF_PTR(16)
DEF_PTR(24)
DEF_PTR(32)
DEF_PTR(64)
