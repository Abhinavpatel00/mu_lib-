#ifndef PERF_BYVALUE_KERNELS_H
#define PERF_BYVALUE_KERNELS_H

#include <stdint.h>

typedef struct { uint64_t v[1]; } S8;
typedef struct { uint64_t v[2]; } S16;
typedef struct { uint64_t v[3]; } S24;
typedef struct { uint64_t v[4]; } S32;
typedef struct { uint64_t v[8]; } S64;

uint64_t use8_val(S8 s);
uint64_t use8_ptr(const S8 *s);
uint64_t use16_val(S16 s);
uint64_t use16_ptr(const S16 *s);
uint64_t use24_val(S24 s);
uint64_t use24_ptr(const S24 *s);
uint64_t use32_val(S32 s);
uint64_t use32_ptr(const S32 *s);
uint64_t use64_val(S64 s);
uint64_t use64_ptr(const S64 *s);

#endif
