#pragma once
#ifndef MU_HASH_TABLE_H
#define MU_HASH_TABLE_H

/*
 * mu_hash_table.h — High-Performance SwissTable Hash Table & Set for mu_lib
 *
 * Features:
 *   - SwissTable open-addressing with 7-bit H2 metadata fingerprints & triangular probing
 *   - SIMD group probing (x86 SSE2, ARM NEON) with portable 64-bit SWAR fallback
 *   - Up to 87.5% (7/8) load factor with tombstone-free fast deletion via was_never_full
 *   - Single contiguous heap allocation (ctrl + keys + vals) with zero allocation on init
 *   - Built-in wyhash/rapidhash-inspired 64-bit hashing + per-table seed (HashDoS resistant)
 *   - Type-safe generic macro instantiation for Maps and Sets (MU_HT_DEFINE_MAP / MU_HT_DEFINE_SET)
 *   - Optional key/value destructor hooks (MU_HT_DEFINE_MAP_EX / MU_HT_DEFINE_SET_EX)
 *   - Single-lookup Entry API (insert-if-absent), safe deletion during iteration, cloning
 *   - Custom allocator interface with context pointer & sized-free (arena/slab friendly)
 *   - Ready-to-use built-in types (mu_ht_u64, mu_ht_i64, mu_ht_u32, mu_ht_u64_u32,
 *     mu_ht_ptr, mu_ht_str, mu_ht_u64_set, mu_ht_str_set)
 *
 * Configuration macros (define before including mu_hash_table.h / mu.h):
 *   MU_HT_NO_SIMD      - Disable SSE2/NEON and force portable 64-bit SWAR probing
 *   MU_HT_NO_BUILTINS  - Do not instantiate built-in mu_ht_* map/set types
 *   MU_HT_SEED         - Fixed default seed expression (overrides ASLR stack seeding)
 */

#include "mu_common.h"

#if !defined(MU_HT_NO_SIMD) && (defined(__SSE2__) || (defined(_MSC_VER) && (defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 2))))
#  include <emmintrin.h>
#  define MU_HT_USE_SSE2    1
#  define MU_HT_GROUP_WIDTH 16u
#elif !defined(MU_HT_NO_SIMD) && (defined(__ARM_NEON) || defined(__aarch64__))
#  include <arm_neon.h>
#  define MU_HT_USE_NEON    1
#  define MU_HT_GROUP_WIDTH 16u
#else
#  define MU_HT_USE_SWAR    1
#  define MU_HT_GROUP_WIDTH 8u
#endif

MU_BEGIN_EXTERN_C

/* -------------------------------------------------------------------------- */
/* Control Bytes & Bitwise Helpers                                            */
/* -------------------------------------------------------------------------- */

#define MU_HT_CTRL_EMPTY   ((uint8_t)0x80u)
#define MU_HT_CTRL_DELETED ((uint8_t)0xFEu)

typedef uint32_t mu_ht_mask_t;

MU_INLINE uint32_t mu_ht__ctz32(uint32_t x)
{
    MU_ASSERT(x != 0u);
#if defined(__GNUC__) || defined(__clang__)
    return (uint32_t)__builtin_ctz(x);
#else
    return mu_trailing_zeroes_u32(x);
#endif
}

MU_INLINE uint32_t mu_ht__clz32(uint32_t x)
{
    MU_ASSERT(x != 0u);
#if defined(__GNUC__) || defined(__clang__)
    return (uint32_t)__builtin_clz(x);
#else
    return mu_leading_zeroes_u32(x);
#endif
}

/* -------------------------------------------------------------------------- */
/* High-Quality 64-bit Hashing (wyhash / rapidhash-inspired)                  */
/* -------------------------------------------------------------------------- */

MU_INLINE uint64_t mu_hash__mum(uint64_t a, uint64_t b)
{
#if defined(__SIZEOF_INT128__)
    __uint128_t r = (__uint128_t)a * (__uint128_t)b;
    return (uint64_t)r ^ (uint64_t)(r >> 64);
#else
    uint64_t ha  = a >> 32, hb = b >> 32;
    uint64_t la  = (uint32_t)a, lb = (uint32_t)b;
    uint64_t rh  = ha * hb;
    uint64_t rm0 = ha * lb;
    uint64_t rm1 = hb * la;
    uint64_t rl  = la * lb;
    uint64_t t   = rl + (rm0 << 32);
    uint64_t c   = t < rl ? 1ULL : 0ULL;
    uint64_t lo  = t + (rm1 << 32);
    c           += lo < t ? 1ULL : 0ULL;
    uint64_t hi  = rh + (rm0 >> 32) + (rm1 >> 32) + c;
    return lo ^ hi;
#endif
}

MU_INLINE uint64_t mu_hash__read64(const uint8_t *p)
{
    uint64_t v;
    MU_MEMCPY(&v, p, sizeof(v));
    return v;
}

MU_INLINE uint64_t mu_hash__read32(const uint8_t *p)
{
    uint32_t v;
    MU_MEMCPY(&v, p, sizeof(v));
    return (uint64_t)v;
}

MU_INLINE uint64_t mu_hash_u64(uint64_t x, uint64_t seed)
{
    return mu_hash__mum(x ^ (seed ^ UINT64_C(0xa0761d6478bd642f)), UINT64_C(0xe7037ed1a0b428db));
}

MU_INLINE uint64_t mu_hash_u32(uint32_t x, uint64_t seed)
{
    return mu_hash_u64((uint64_t)x, seed);
}

MU_INLINE uint64_t mu_hash_i64(int64_t x, uint64_t seed)
{
    return mu_hash_u64((uint64_t)x, seed);
}

MU_INLINE uint64_t mu_hash_ptr(const void *p, uint64_t seed)
{
    return mu_hash_u64((uint64_t)(uintptr_t)p, seed);
}

MU_INLINE uint64_t mu_hash_bytes(const void *key, size_t len, uint64_t seed)
{
    const uint8_t *p  = (const uint8_t *)key;
    const uint64_t s0 = UINT64_C(0xa0761d6478bd642f);
    const uint64_t s1 = UINT64_C(0xe7037ed1a0b428db);
    const uint64_t s2 = UINT64_C(0x8ebc6af09c88c6e3);
    const uint64_t s3 = UINT64_C(0x589965cc75374cc3);
    seed ^= mu_hash__mum(seed ^ s0, s1);

    uint64_t a = 0, b = 0;
    if (MU_LIKELY(len <= 16u)) {
        if (MU_LIKELY(len >= 4u)) {
            a = (mu_hash__read32(p) << 32) | mu_hash__read32(p + ((len >> 3) << 2));
            b = (mu_hash__read32(p + len - 4u) << 32) | mu_hash__read32(p + len - 4u - ((len >> 3) << 2));
        } else if (MU_LIKELY(len > 0u)) {
            a = ((uint64_t)p[0] << 16) | ((uint64_t)p[len >> 1] << 8) | (uint64_t)p[len - 1u];
            b = 0;
        }
    } else {
        size_t i = len;
        if (MU_UNLIKELY(i > 48u)) {
            uint64_t see1 = seed, see2 = seed;
            do {
                seed = mu_hash__mum(mu_hash__read64(p)      ^ s1, mu_hash__read64(p + 8u)  ^ seed);
                see1 = mu_hash__mum(mu_hash__read64(p + 16u) ^ s2, mu_hash__read64(p + 24u) ^ see1);
                see2 = mu_hash__mum(mu_hash__read64(p + 32u) ^ s3, mu_hash__read64(p + 40u) ^ see2);
                p += 48u;
                i -= 48u;
            } while (MU_LIKELY(i > 48u));
            seed ^= see1 ^ see2;
        }
        while (MU_UNLIKELY(i > 16u)) {
            seed = mu_hash__mum(mu_hash__read64(p) ^ s1, mu_hash__read64(p + 8u) ^ seed);
            i -= 16u;
            p += 16u;
        }
        a = mu_hash__read64(p + i - 16u);
        b = mu_hash__read64(p + i - 8u);
    }
    return mu_hash__mum(s1 ^ (uint64_t)len, mu_hash__mum(a ^ s1, b ^ seed));
}

MU_INLINE uint64_t mu_hash_str(const char *s, uint64_t seed)
{
    return s ? mu_hash_bytes(s, strlen(s), seed) : seed;
}

MU_INLINE uint64_t mu_hash_default_seed(void)
{
#ifdef MU_HT_SEED
    return (uint64_t)(MU_HT_SEED);
#else
    uint64_t local_anchor = 0u;
    return mu_hash_u64((uint64_t)(uintptr_t)&local_anchor, UINT64_C(0x9e3779b97f4a7c15));
#endif
}

/* -------------------------------------------------------------------------- */
/* Custom Allocator Interface                                                 */
/* -------------------------------------------------------------------------- */

typedef struct mu_ht_alloc
{
    void *(*alloc)(size_t size, void *ctx);
    void  (*free)(void *ptr, size_t size, void *ctx);
    void  *ctx;
} mu_ht_alloc;

MU_INLINE void *mu_ht__default_alloc(size_t size, void *ctx)
{
    MU_UNUSED(ctx);
    return MU_CACHE_ALIGNED_MALLOC(size);
}

MU_INLINE void mu_ht__default_free(void *ptr, size_t size, void *ctx)
{
    MU_UNUSED(size);
    MU_UNUSED(ctx);
    MU_CACHE_ALIGNED_FREE(ptr);
}

MU_INLINE mu_ht_alloc mu_ht_default_allocator(void)
{
    mu_ht_alloc a;
    a.alloc = mu_ht__default_alloc;
    a.free  = mu_ht__default_free;
    a.ctx   = NULL;
    return a;
}

/* -------------------------------------------------------------------------- */
/* SwissTable Group Operations (SSE2 / NEON / 64-bit SWAR)                    */
/* -------------------------------------------------------------------------- */

MU_INLINE uint8_t mu_ht__h2(uint64_t hash)
{
    return (uint8_t)((hash >> 57) & 0x7Fu);
}

MU_INLINE size_t mu_ht__h1(uint64_t hash)
{
    return (size_t)hash;
}

MU_INLINE size_t mu_ht__cap_to_growth(size_t cap)
{
    return cap - (cap >> 3); /* 7/8 = 87.5% max load factor */
}

MU_INLINE bool mu_ht__ctrl_is_full(uint8_t c)
{
    return (c & 0x80u) == 0u;
}

#if defined(MU_HT_USE_SSE2)

typedef __m128i mu_ht__group_t;

MU_INLINE mu_ht__group_t mu_ht__group_load(const uint8_t *ctrl)
{
    return _mm_loadu_si128((const __m128i *)ctrl);
}

MU_INLINE mu_ht_mask_t mu_ht__group_match(mu_ht__group_t g, uint8_t h2)
{
    __m128i needle = _mm_set1_epi8((char)h2);
    return (mu_ht_mask_t)_mm_movemask_epi8(_mm_cmpeq_epi8(g, needle));
}

MU_INLINE mu_ht_mask_t mu_ht__group_match_empty(mu_ht__group_t g)
{
    __m128i empty = _mm_set1_epi8((char)MU_HT_CTRL_EMPTY);
    return (mu_ht_mask_t)_mm_movemask_epi8(_mm_cmpeq_epi8(g, empty));
}

MU_INLINE mu_ht_mask_t mu_ht__group_match_empty_or_deleted(mu_ht__group_t g)
{
    return (mu_ht_mask_t)_mm_movemask_epi8(g);
}

#elif defined(MU_HT_USE_NEON)

typedef uint8x16_t mu_ht__group_t;

MU_INLINE mu_ht__group_t mu_ht__group_load(const uint8_t *ctrl)
{
    return vld1q_u8(ctrl);
}

MU_INLINE mu_ht_mask_t mu_ht__neon_movemask(uint8x16_t cmp)
{
    const uint8x16_t bit_mask = {
        0x01, 0x02, 0x04, 0x08, 0x10, 0x20, 0x40, 0x80,
        0x01, 0x02, 0x04, 0x08, 0x10, 0x20, 0x40, 0x80
    };
    uint8x16_t minput = vandq_u8(cmp, bit_mask);
    uint8x8_t lo = vget_low_u8(minput);
    uint8x8_t hi = vget_high_u8(minput);
    uint8x8_t paired = vpadd_u8(lo, hi);
    paired = vpadd_u8(paired, paired);
    paired = vpadd_u8(paired, paired);
    return (mu_ht_mask_t)vget_lane_u16(vreinterpret_u16_u8(paired), 0);
}

MU_INLINE mu_ht_mask_t mu_ht__group_match(mu_ht__group_t g, uint8_t h2)
{
    return mu_ht__neon_movemask(vceqq_u8(g, vdupq_n_u8(h2)));
}

MU_INLINE mu_ht_mask_t mu_ht__group_match_empty(mu_ht__group_t g)
{
    return mu_ht__neon_movemask(vceqq_u8(g, vdupq_n_u8(MU_HT_CTRL_EMPTY)));
}

MU_INLINE mu_ht_mask_t mu_ht__group_match_empty_or_deleted(mu_ht__group_t g)
{
    return mu_ht__neon_movemask(vcgeq_u8(g, vdupq_n_u8(0x80u)));
}

#else /* MU_HT_USE_SWAR (portable 64-bit) */

typedef uint64_t mu_ht__group_t;

MU_INLINE mu_ht__group_t mu_ht__group_load(const uint8_t *ctrl)
{
    uint64_t g;
    MU_MEMCPY(&g, ctrl, sizeof(g));
    return g;
}

MU_INLINE uint64_t mu_ht__swar_match_byte(uint64_t g, uint8_t b)
{
    uint64_t x = g ^ (UINT64_C(0x0101010101010101) * (uint64_t)b);
    return (x - UINT64_C(0x0101010101010101)) & ~x & UINT64_C(0x8080808080808080);
}

MU_INLINE mu_ht_mask_t mu_ht__swar_compress(uint64_t m)
{
#if defined(__BYTE_ORDER__) && (__BYTE_ORDER__ == __ORDER_BIG_ENDIAN__)
    uint64_t bits = 0;
    for (uint32_t i = 0; i < 8u; ++i) {
        if ((m >> (56u - i * 8u)) & 0x80u)
            bits |= (UINT64_C(1) << i);
    }
    return (mu_ht_mask_t)bits;
#else
    /* Packs the MSB of bytes 0..7 into bits 56..63 without carries across lanes */
    return (mu_ht_mask_t)((m * UINT64_C(0x0002040810204081)) >> 56);
#endif
}

MU_INLINE mu_ht_mask_t mu_ht__group_match(mu_ht__group_t g, uint8_t h2)
{
    return mu_ht__swar_compress(mu_ht__swar_match_byte(g, h2));
}

MU_INLINE mu_ht_mask_t mu_ht__group_match_empty(mu_ht__group_t g)
{
    /* 0x80 has bit7=1 and bit1=0; 0xFE/0xFF have bit7=1 and bit1=1 */
    return mu_ht__swar_compress(g & (~g << 6) & UINT64_C(0x8080808080808080));
}

MU_INLINE mu_ht_mask_t mu_ht__group_match_empty_or_deleted(mu_ht__group_t g)
{
    return mu_ht__swar_compress(g & UINT64_C(0x8080808080808080));
}

#endif

MU_INLINE uint32_t mu_ht__mask_next(mu_ht_mask_t *m)
{
    uint32_t idx = mu_ht__ctz32(*m);
    *m &= (*m - 1u);
    return idx;
}

/* Set ctrl[idx] and mirror into ctrl[idx + cap] when idx < MU_HT_GROUP_WIDTH for wrap-free loads. */
MU_INLINE void mu_ht__set_ctrl(uint8_t *ctrl, size_t cap, size_t idx, uint8_t val)
{
    ctrl[idx] = val;
    if (idx < MU_HT_GROUP_WIDTH)
        ctrl[idx + cap] = val;
}

/* Returns true iff no MU_HT_GROUP_WIDTH window containing `idx` was ever completely non-EMPTY. */
MU_INLINE bool mu_ht__was_never_full(const uint8_t *ctrl, size_t cap, size_t idx)
{
    size_t mask     = cap - 1u;
    size_t before   = (idx - MU_HT_GROUP_WIDTH) & mask;
    mu_ht_mask_t ea = mu_ht__group_match_empty(mu_ht__group_load(ctrl + idx));
    mu_ht_mask_t eb = mu_ht__group_match_empty(mu_ht__group_load(ctrl + before));
    if (ea == 0u || eb == 0u)
        return false;
    uint32_t after_dist = mu_ht__ctz32(ea);
    uint32_t msb        = 31u - mu_ht__clz32(eb);
    return after_dist <= msb;
}

MU_INLINE size_t mu_ht__align_up(size_t n, size_t align)
{
    return (n + align - 1u) & ~(align - 1u);
}

#define MU_HT__NOOP_DROP(x) ((void)(x))

/* Safe against dangling-else when used as the body of an outer `if`. */
#define MU_HT_FOREACH(table_ptr, idx_var)                                           \
    for (size_t idx_var = 0; idx_var < (table_ptr)->cap; ++idx_var)                 \
        if (!mu_ht__ctrl_is_full((table_ptr)->ctrl[idx_var])) continue; else

/* -------------------------------------------------------------------------- */
/* Generic Map Instantiation Macro                                            */
/* -------------------------------------------------------------------------- */

#define MU_HT_DEFINE_MAP(PREFIX, KEY_T, VAL_T, HASH_FN, EQ_FN)                      \
    MU_HT_DEFINE_MAP_EX(PREFIX, KEY_T, VAL_T, HASH_FN, EQ_FN, MU_HT__NOOP_DROP, MU_HT__NOOP_DROP)

#define MU_HT_DEFINE_MAP_EX(PREFIX, KEY_T, VAL_T, HASH_FN, EQ_FN, KEY_DROP_FN, VAL_DROP_FN) \
                                                                                    \
typedef struct PREFIX##_t {                                                         \
    uint8_t    *ctrl;                                                               \
    KEY_T      *keys;                                                               \
    VAL_T      *vals;                                                               \
    size_t      len;                                                                \
    size_t      cap;                                                                \
    size_t      growth_left;                                                        \
    uint64_t    seed;                                                               \
    mu_ht_alloc alloc;                                                              \
} PREFIX##_t;                                                                       \
                                                                                    \
typedef struct PREFIX##_entry_t {                                                   \
    KEY_T *key;                                                                     \
    VAL_T *val;                                                                     \
    size_t index;                                                                   \
    bool   inserted;                                                                \
} PREFIX##_entry_t;                                                                 \
                                                                                    \
MU_INLINE void PREFIX##_init_with(PREFIX##_t *t, uint64_t seed, mu_ht_alloc alloc)  \
{                                                                                   \
    t->ctrl        = NULL;                                                          \
    t->keys        = NULL;                                                          \
    t->vals        = NULL;                                                          \
    t->len         = 0;                                                             \
    t->cap         = 0;                                                             \
    t->growth_left = 0;                                                             \
    t->seed        = seed;                                                          \
    t->alloc       = alloc.alloc ? alloc : mu_ht_default_allocator();               \
}                                                                                   \
                                                                                    \
MU_INLINE void PREFIX##_init(PREFIX##_t *t)                                         \
{                                                                                   \
    PREFIX##_init_with(t, mu_hash_default_seed(), mu_ht_default_allocator());       \
}                                                                                   \
                                                                                    \
MU_INLINE size_t PREFIX##__layout(size_t cap, size_t *out_keys_off, size_t *out_vals_off) \
{                                                                                   \
    size_t ctrl_bytes = mu_ht__align_up(cap + MU_HT_GROUP_WIDTH, 16u);              \
    size_t keys_off   = ctrl_bytes;                                                 \
    if (cap > (SIZE_MAX - keys_off) / sizeof(KEY_T)) return 0u;                     \
    size_t keys_end   = keys_off + cap * sizeof(KEY_T);                             \
    size_t vals_off   = mu_ht__align_up(keys_end, 16u);                             \
    if (vals_off < keys_end || cap > (SIZE_MAX - vals_off) / sizeof(VAL_T)) return 0u; \
    if (out_keys_off) *out_keys_off = keys_off;                                     \
    if (out_vals_off) *out_vals_off = vals_off;                                     \
    return vals_off + cap * sizeof(VAL_T);                                          \
}                                                                                   \
                                                                                    \
MU_INLINE void PREFIX##_destroy(PREFIX##_t *t)                                      \
{                                                                                   \
    if (!t) return;                                                                 \
    if (t->ctrl) {                                                                  \
        for (size_t i = 0; i < t->cap; ++i) {                                       \
            if (mu_ht__ctrl_is_full(t->ctrl[i])) {                                  \
                KEY_DROP_FN(t->keys[i]);                                            \
                VAL_DROP_FN(t->vals[i]);                                            \
            }                                                                       \
        }                                                                           \
        if (t->alloc.alloc) {                                                       \
            if (t->alloc.free)                                                      \
                t->alloc.free(t->ctrl, PREFIX##__layout(t->cap, NULL, NULL), t->alloc.ctx); \
        } else {                                                                    \
            MU_CACHE_ALIGNED_FREE(t->ctrl);                                         \
        }                                                                           \
    }                                                                               \
    t->ctrl        = NULL;                                                          \
    t->keys        = NULL;                                                          \
    t->vals        = NULL;                                                          \
    t->len         = 0;                                                             \
    t->cap         = 0;                                                             \
    t->growth_left = 0;                                                             \
}                                                                                   \
                                                                                    \
MU_INLINE void PREFIX##_clear(PREFIX##_t *t)                                        \
{                                                                                   \
    if (!t || !t->ctrl) return;                                                     \
    for (size_t i = 0; i < t->cap; ++i) {                                           \
        if (mu_ht__ctrl_is_full(t->ctrl[i])) {                                      \
            KEY_DROP_FN(t->keys[i]);                                                \
            VAL_DROP_FN(t->vals[i]);                                                \
        }                                                                           \
    }                                                                               \
    MU_MEMSET(t->ctrl, MU_HT_CTRL_EMPTY, t->cap + MU_HT_GROUP_WIDTH);               \
    t->len         = 0;                                                             \
    t->growth_left = mu_ht__cap_to_growth(t->cap);                                  \
}                                                                                   \
                                                                                    \
MU_INLINE bool PREFIX##__rehash(PREFIX##_t *t, size_t new_cap)                      \
{                                                                                   \
    MU_ASSERT((new_cap & (new_cap - 1u)) == 0u);                                    \
    MU_ASSERT(new_cap >= MU_HT_GROUP_WIDTH);                                        \
    size_t keys_off = 0, vals_off = 0;                                              \
    size_t total    = PREFIX##__layout(new_cap, &keys_off, &vals_off);              \
    if (MU_UNLIKELY(total == 0u)) return false;                                     \
    mu_ht_alloc alloc = t->alloc.alloc ? t->alloc : mu_ht_default_allocator();      \
    uint8_t *mem = (uint8_t *)alloc.alloc(total, alloc.ctx);                        \
    if (MU_UNLIKELY(!mem)) return false;                                            \
    uint8_t *new_ctrl = mem;                                                        \
    KEY_T   *new_keys = (KEY_T *)(mem + keys_off);                                  \
    VAL_T   *new_vals = (VAL_T *)(mem + vals_off);                                  \
    MU_MEMSET(new_ctrl, MU_HT_CTRL_EMPTY, new_cap + MU_HT_GROUP_WIDTH);             \
    size_t mask = new_cap - 1u;                                                     \
    if (t->ctrl) {                                                                  \
        if (t->len > 0u) {                                                          \
            for (size_t i = 0; i < t->cap; ++i) {                                   \
                if (!mu_ht__ctrl_is_full(t->ctrl[i])) continue;                     \
                uint64_t h  = (uint64_t)(HASH_FN(t->keys[i], t->seed));             \
                uint8_t  h2 = mu_ht__h2(h);                                         \
                size_t   pos = mu_ht__h1(h) & mask;                                 \
                size_t   step = 0;                                                  \
                for (;;) {                                                          \
                    mu_ht__group_t g = mu_ht__group_load(new_ctrl + pos);           \
                    mu_ht_mask_t   m = mu_ht__group_match_empty(g);                 \
                    if (m) {                                                        \
                        size_t dst = (pos + mu_ht__mask_next(&m)) & mask;           \
                        mu_ht__set_ctrl(new_ctrl, new_cap, dst, h2);                \
                        new_keys[dst] = t->keys[i];                                 \
                        new_vals[dst] = t->vals[i];                                 \
                        break;                                                      \
                    }                                                               \
                    step += MU_HT_GROUP_WIDTH;                                      \
                    pos   = (pos + step) & mask;                                    \
                }                                                                   \
            }                                                                       \
        }                                                                           \
        if (t->alloc.alloc) {                                                       \
            if (t->alloc.free)                                                      \
                t->alloc.free(t->ctrl, PREFIX##__layout(t->cap, NULL, NULL), t->alloc.ctx); \
        } else {                                                                    \
            MU_CACHE_ALIGNED_FREE(t->ctrl);                                         \
        }                                                                           \
    }                                                                               \
    t->ctrl        = new_ctrl;                                                      \
    t->keys        = new_keys;                                                      \
    t->vals        = new_vals;                                                      \
    t->cap         = new_cap;                                                       \
    t->growth_left = mu_ht__cap_to_growth(new_cap) - t->len;                        \
    return true;                                                                    \
}                                                                                   \
                                                                                    \
MU_INLINE bool PREFIX##_reserve(PREFIX##_t *t, size_t min_entries)                  \
{                                                                                   \
    if (min_entries == 0u) return true;                                             \
    if (min_entries > (SIZE_MAX / 8u)) return false;                                \
    size_t needed = (min_entries * 8u + 6u) / 7u;                                   \
    size_t cap    = MU_HT_GROUP_WIDTH;                                              \
    while (cap < needed) {                                                          \
        if (cap > (SIZE_MAX >> 1u)) return false;                                   \
        cap <<= 1u;                                                                 \
    }                                                                               \
    if (cap <= t->cap) {                                                            \
        size_t rem = (min_entries > t->len) ? (min_entries - t->len) : 0u;          \
        if (t->growth_left >= rem) return true;                                     \
        return PREFIX##__rehash(t, t->cap);                                         \
    }                                                                               \
    return PREFIX##__rehash(t, cap);                                                \
}                                                                                   \
                                                                                    \
MU_INLINE bool PREFIX##_shrink(PREFIX##_t *t)                                       \
{                                                                                   \
    if (t->len == 0u) {                                                             \
        PREFIX##_destroy(t);                                                        \
        return true;                                                                \
    }                                                                               \
    size_t needed = (t->len * 8u + 6u) / 7u;                                        \
    size_t cap    = MU_HT_GROUP_WIDTH;                                              \
    while (cap < needed) cap <<= 1u;                                                \
    if (cap >= t->cap) return true;                                                 \
    return PREFIX##__rehash(t, cap);                                                \
}                                                                                   \
                                                                                    \
MU_INLINE size_t PREFIX##__find_index(const PREFIX##_t *t, KEY_T key, uint64_t h)   \
{                                                                                   \
    if (MU_UNLIKELY(t->len == 0u)) return (size_t)-1;                               \
    uint8_t h2   = mu_ht__h2(h);                                                    \
    size_t  mask = t->cap - 1u;                                                     \
    size_t  pos  = mu_ht__h1(h) & mask;                                             \
    size_t  step = 0;                                                               \
    for (;;) {                                                                      \
        mu_ht__group_t g = mu_ht__group_load(t->ctrl + pos);                        \
        MU_PREFETCH_READ(&t->keys[pos], 3);                                         \
        mu_ht_mask_t   m = mu_ht__group_match(g, h2);                               \
        while (m) {                                                                 \
            size_t idx = (pos + mu_ht__mask_next(&m)) & mask;                       \
            if (MU_LIKELY(EQ_FN(t->keys[idx], key))) return idx;                    \
        }                                                                           \
        if (MU_LIKELY(mu_ht__group_match_empty(g) != 0u)) return (size_t)-1;        \
        step += MU_HT_GROUP_WIDTH;                                                  \
        pos   = (pos + step) & mask;                                                \
    }                                                                               \
}                                                                                   \
                                                                                    \
MU_INLINE VAL_T *PREFIX##_get(const PREFIX##_t *t, KEY_T key)                       \
{                                                                                   \
    if (MU_UNLIKELY(!t || t->len == 0u)) return NULL;                               \
    uint64_t h   = (uint64_t)(HASH_FN(key, t->seed));                               \
    size_t   idx = PREFIX##__find_index(t, key, h);                                 \
    return idx != (size_t)-1 ? &t->vals[idx] : NULL;                                \
}                                                                                   \
                                                                                    \
MU_INLINE VAL_T PREFIX##_get_or(const PREFIX##_t *t, KEY_T key, VAL_T fallback)     \
{                                                                                   \
    VAL_T *p = PREFIX##_get(t, key);                                                \
    return p ? *p : fallback;                                                       \
}                                                                                   \
                                                                                    \
MU_INLINE bool PREFIX##_contains(const PREFIX##_t *t, KEY_T key)                    \
{                                                                                   \
    return PREFIX##_get(t, key) != NULL;                                            \
}                                                                                   \
                                                                                    \
MU_INLINE PREFIX##_entry_t PREFIX##_entry(PREFIX##_t *t, KEY_T key)                 \
{                                                                                   \
    PREFIX##_entry_t e = { NULL, NULL, (size_t)-1, false };                         \
    if (MU_UNLIKELY(t->cap == 0u)) {                                                \
        if (!PREFIX##__rehash(t, MU_HT_GROUP_WIDTH)) return e;                      \
    }                                                                               \
    uint64_t h             = (uint64_t)(HASH_FN(key, t->seed));                     \
    uint8_t  h2            = mu_ht__h2(h);                                          \
    size_t   mask          = t->cap - 1u;                                           \
    size_t   pos           = mu_ht__h1(h) & mask;                                   \
    size_t   step          = 0;                                                     \
    size_t   first_deleted = (size_t)-1;                                            \
    for (;;) {                                                                      \
        mu_ht__group_t g = mu_ht__group_load(t->ctrl + pos);                        \
        MU_PREFETCH_READ(&t->keys[pos], 3);                                         \
        mu_ht_mask_t   m = mu_ht__group_match(g, h2);                               \
        while (m) {                                                                 \
            size_t idx = (pos + mu_ht__mask_next(&m)) & mask;                       \
            if (MU_LIKELY(EQ_FN(t->keys[idx], key))) {                              \
                e.key      = &t->keys[idx];                                         \
                e.val      = &t->vals[idx];                                         \
                e.index    = idx;                                                   \
                e.inserted = false;                                                 \
                return e;                                                           \
            }                                                                       \
        }                                                                           \
        if (first_deleted == (size_t)-1) {                                          \
            mu_ht_mask_t md = mu_ht__group_match_empty_or_deleted(g);               \
            if (md) first_deleted = (pos + mu_ht__mask_next(&md)) & mask;           \
        }                                                                           \
        mu_ht_mask_t me = mu_ht__group_match_empty(g);                              \
        if (MU_LIKELY(me != 0u)) {                                                  \
            size_t target    = (first_deleted != (size_t)-1)                        \
                             ? first_deleted                                        \
                             : ((pos + mu_ht__mask_next(&me)) & mask);              \
            bool   was_empty = (t->ctrl[target] == MU_HT_CTRL_EMPTY);               \
            if (MU_UNLIKELY(t->growth_left == 0u && was_empty)) {                   \
                bool same_cap = (t->len < (t->cap >> 1u));                          \
                if (!same_cap && t->cap > (SIZE_MAX >> 1u)) return e;               \
                size_t next_cap = same_cap ? t->cap : (t->cap << 1u);               \
                if (!PREFIX##__rehash(t, next_cap)) return e;                       \
                return PREFIX##_entry(t, key);                                      \
            }                                                                       \
            mu_ht__set_ctrl(t->ctrl, t->cap, target, h2);                           \
            t->keys[target] = key;                                                  \
            MU_MEMSET(&t->vals[target], 0, sizeof(VAL_T));                          \
            t->len++;                                                               \
            if (was_empty) t->growth_left--;                                        \
            e.key      = &t->keys[target];                                          \
            e.val      = &t->vals[target];                                          \
            e.index    = target;                                                    \
            e.inserted = true;                                                      \
            return e;                                                               \
        }                                                                           \
        step += MU_HT_GROUP_WIDTH;                                                  \
        pos   = (pos + step) & mask;                                                \
    }                                                                               \
}                                                                                   \
                                                                                    \
MU_INLINE bool PREFIX##_put(PREFIX##_t *t, KEY_T key, VAL_T val)                    \
{                                                                                   \
    PREFIX##_entry_t e = PREFIX##_entry(t, key);                                    \
    if (MU_UNLIKELY(!e.val)) return false;                                          \
    if (!e.inserted) {                                                              \
        KEY_DROP_FN(*e.key);                                                        \
        VAL_DROP_FN(*e.val);                                                        \
        *e.key = key;                                                               \
    }                                                                               \
    *e.val = val;                                                                   \
    return e.inserted;                                                              \
}                                                                                   \
                                                                                    \
MU_INLINE void PREFIX##_del_at(PREFIX##_t *t, size_t idx)                           \
{                                                                                   \
    MU_ASSERT(t && idx < t->cap && mu_ht__ctrl_is_full(t->ctrl[idx]));              \
    KEY_DROP_FN(t->keys[idx]);                                                      \
    VAL_DROP_FN(t->vals[idx]);                                                      \
    if (mu_ht__was_never_full(t->ctrl, t->cap, idx)) {                              \
        mu_ht__set_ctrl(t->ctrl, t->cap, idx, MU_HT_CTRL_EMPTY);                    \
        t->growth_left++;                                                           \
    } else {                                                                        \
        mu_ht__set_ctrl(t->ctrl, t->cap, idx, MU_HT_CTRL_DELETED);                  \
    }                                                                               \
    t->len--;                                                                       \
}                                                                                   \
                                                                                    \
MU_INLINE bool PREFIX##_del(PREFIX##_t *t, KEY_T key)                               \
{                                                                                   \
    if (MU_UNLIKELY(!t || t->len == 0u)) return false;                              \
    uint64_t h   = (uint64_t)(HASH_FN(key, t->seed));                               \
    size_t   idx = PREFIX##__find_index(t, key, h);                                 \
    if (idx == (size_t)-1) return false;                                            \
    PREFIX##_del_at(t, idx);                                                        \
    return true;                                                                    \
}                                                                                   \
                                                                                    \
MU_INLINE bool PREFIX##_clone(PREFIX##_t *dst, const PREFIX##_t *src)               \
{                                                                                   \
    mu_ht_alloc alloc = src->alloc.alloc ? src->alloc : mu_ht_default_allocator();  \
    PREFIX##_init_with(dst, src->seed, alloc);                                      \
    if (src->len == 0u) return true;                                                \
    if (!PREFIX##_reserve(dst, src->len)) return false;                             \
    for (size_t i = 0; i < src->cap; ++i) {                                         \
        if (mu_ht__ctrl_is_full(src->ctrl[i])) {                                    \
            PREFIX##_put(dst, src->keys[i], src->vals[i]);                          \
        }                                                                           \
    }                                                                               \
    return true;                                                                    \
}                                                                                   \
                                                                                    \
MU_INLINE size_t PREFIX##_len(const PREFIX##_t *t) { return t->len; }               \
MU_INLINE size_t PREFIX##_cap(const PREFIX##_t *t) { return t->cap; }               \
MU_INLINE double PREFIX##_load_factor(const PREFIX##_t *t)                          \
{                                                                                   \
    return t->cap ? (double)t->len / (double)t->cap : 0.0;                          \
}                                                                                   \
MU_INLINE size_t PREFIX##_memory_bytes(const PREFIX##_t *t)                         \
{                                                                                   \
    return t->cap ? PREFIX##__layout(t->cap, NULL, NULL) : 0u;                      \
}

/* -------------------------------------------------------------------------- */
/* Generic Set Instantiation Macro (Zero-Byte Value Overhead)                 */
/* -------------------------------------------------------------------------- */

#define MU_HT_DEFINE_SET(PREFIX, KEY_T, HASH_FN, EQ_FN)                             \
    MU_HT_DEFINE_SET_EX(PREFIX, KEY_T, HASH_FN, EQ_FN, MU_HT__NOOP_DROP)

#define MU_HT_DEFINE_SET_EX(PREFIX, KEY_T, HASH_FN, EQ_FN, KEY_DROP_FN)             \
                                                                                    \
typedef struct PREFIX##_t {                                                         \
    uint8_t    *ctrl;                                                               \
    KEY_T      *keys;                                                               \
    size_t      len;                                                                \
    size_t      cap;                                                                \
    size_t      growth_left;                                                        \
    uint64_t    seed;                                                               \
    mu_ht_alloc alloc;                                                              \
} PREFIX##_t;                                                                       \
                                                                                    \
MU_INLINE void PREFIX##_init_with(PREFIX##_t *t, uint64_t seed, mu_ht_alloc alloc)  \
{                                                                                   \
    t->ctrl        = NULL;                                                          \
    t->keys        = NULL;                                                          \
    t->len         = 0;                                                             \
    t->cap         = 0;                                                             \
    t->growth_left = 0;                                                             \
    t->seed        = seed;                                                          \
    t->alloc       = alloc.alloc ? alloc : mu_ht_default_allocator();               \
}                                                                                   \
                                                                                    \
MU_INLINE void PREFIX##_init(PREFIX##_t *t)                                         \
{                                                                                   \
    PREFIX##_init_with(t, mu_hash_default_seed(), mu_ht_default_allocator());       \
}                                                                                   \
                                                                                    \
MU_INLINE size_t PREFIX##__layout(size_t cap, size_t *out_keys_off)                 \
{                                                                                   \
    size_t ctrl_bytes = mu_ht__align_up(cap + MU_HT_GROUP_WIDTH, 16u);              \
    size_t keys_off   = ctrl_bytes;                                                 \
    if (cap > (SIZE_MAX - keys_off) / sizeof(KEY_T)) return 0u;                     \
    if (out_keys_off) *out_keys_off = keys_off;                                     \
    return keys_off + cap * sizeof(KEY_T);                                          \
}                                                                                   \
                                                                                    \
MU_INLINE void PREFIX##_destroy(PREFIX##_t *t)                                      \
{                                                                                   \
    if (!t) return;                                                                 \
    if (t->ctrl) {                                                                  \
        for (size_t i = 0; i < t->cap; ++i) {                                       \
            if (mu_ht__ctrl_is_full(t->ctrl[i])) KEY_DROP_FN(t->keys[i]);           \
        }                                                                           \
        if (t->alloc.alloc) {                                                       \
            if (t->alloc.free)                                                      \
                t->alloc.free(t->ctrl, PREFIX##__layout(t->cap, NULL), t->alloc.ctx); \
        } else {                                                                    \
            MU_CACHE_ALIGNED_FREE(t->ctrl);                                         \
        }                                                                           \
    }                                                                               \
    t->ctrl        = NULL;                                                          \
    t->keys        = NULL;                                                          \
    t->len         = 0;                                                             \
    t->cap         = 0;                                                             \
    t->growth_left = 0;                                                             \
}                                                                                   \
                                                                                    \
MU_INLINE void PREFIX##_clear(PREFIX##_t *t)                                        \
{                                                                                   \
    if (!t || !t->ctrl) return;                                                     \
    for (size_t i = 0; i < t->cap; ++i) {                                           \
        if (mu_ht__ctrl_is_full(t->ctrl[i])) KEY_DROP_FN(t->keys[i]);               \
    }                                                                               \
    MU_MEMSET(t->ctrl, MU_HT_CTRL_EMPTY, t->cap + MU_HT_GROUP_WIDTH);               \
    t->len         = 0;                                                             \
    t->growth_left = mu_ht__cap_to_growth(t->cap);                                  \
}                                                                                   \
                                                                                    \
MU_INLINE bool PREFIX##__rehash(PREFIX##_t *t, size_t new_cap)                      \
{                                                                                   \
    MU_ASSERT((new_cap & (new_cap - 1u)) == 0u);                                    \
    MU_ASSERT(new_cap >= MU_HT_GROUP_WIDTH);                                        \
    size_t keys_off = 0;                                                            \
    size_t total    = PREFIX##__layout(new_cap, &keys_off);                         \
    if (MU_UNLIKELY(total == 0u)) return false;                                     \
    mu_ht_alloc alloc = t->alloc.alloc ? t->alloc : mu_ht_default_allocator();      \
    uint8_t *mem = (uint8_t *)alloc.alloc(total, alloc.ctx);                        \
    if (MU_UNLIKELY(!mem)) return false;                                            \
    uint8_t *new_ctrl = mem;                                                        \
    KEY_T   *new_keys = (KEY_T *)(mem + keys_off);                                  \
    MU_MEMSET(new_ctrl, MU_HT_CTRL_EMPTY, new_cap + MU_HT_GROUP_WIDTH);             \
    size_t mask = new_cap - 1u;                                                     \
    if (t->ctrl) {                                                                  \
        if (t->len > 0u) {                                                          \
            for (size_t i = 0; i < t->cap; ++i) {                                   \
                if (!mu_ht__ctrl_is_full(t->ctrl[i])) continue;                     \
                uint64_t h   = (uint64_t)(HASH_FN(t->keys[i], t->seed));            \
                uint8_t  h2  = mu_ht__h2(h);                                        \
                size_t   pos = mu_ht__h1(h) & mask;                                 \
                size_t   step = 0;                                                  \
                for (;;) {                                                          \
                    mu_ht__group_t g = mu_ht__group_load(new_ctrl + pos);           \
                    mu_ht_mask_t   m = mu_ht__group_match_empty(g);                 \
                    if (m) {                                                        \
                        size_t dst = (pos + mu_ht__mask_next(&m)) & mask;           \
                        mu_ht__set_ctrl(new_ctrl, new_cap, dst, h2);                \
                        new_keys[dst] = t->keys[i];                                 \
                        break;                                                      \
                    }                                                               \
                    step += MU_HT_GROUP_WIDTH;                                      \
                    pos   = (pos + step) & mask;                                    \
                }                                                                   \
            }                                                                       \
        }                                                                           \
        if (t->alloc.alloc) {                                                       \
            if (t->alloc.free)                                                      \
                t->alloc.free(t->ctrl, PREFIX##__layout(t->cap, NULL), t->alloc.ctx); \
        } else {                                                                    \
            MU_CACHE_ALIGNED_FREE(t->ctrl);                                         \
        }                                                                           \
    }                                                                               \
    t->ctrl        = new_ctrl;                                                      \
    t->keys        = new_keys;                                                      \
    t->cap         = new_cap;                                                       \
    t->growth_left = mu_ht__cap_to_growth(new_cap) - t->len;                        \
    return true;                                                                    \
}                                                                                   \
                                                                                    \
MU_INLINE bool PREFIX##_reserve(PREFIX##_t *t, size_t min_entries)                  \
{                                                                                   \
    if (min_entries == 0u) return true;                                             \
    if (min_entries > (SIZE_MAX / 8u)) return false;                                \
    size_t needed = (min_entries * 8u + 6u) / 7u;                                   \
    size_t cap    = MU_HT_GROUP_WIDTH;                                              \
    while (cap < needed) {                                                          \
        if (cap > (SIZE_MAX >> 1u)) return false;                                   \
        cap <<= 1u;                                                                 \
    }                                                                               \
    if (cap <= t->cap) {                                                            \
        size_t rem = (min_entries > t->len) ? (min_entries - t->len) : 0u;          \
        if (t->growth_left >= rem) return true;                                     \
        return PREFIX##__rehash(t, t->cap);                                         \
    }                                                                               \
    return PREFIX##__rehash(t, cap);                                                \
}                                                                                   \
                                                                                    \
MU_INLINE bool PREFIX##_shrink(PREFIX##_t *t)                                       \
{                                                                                   \
    if (t->len == 0u) {                                                             \
        PREFIX##_destroy(t);                                                        \
        return true;                                                                \
    }                                                                               \
    size_t needed = (t->len * 8u + 6u) / 7u;                                        \
    size_t cap    = MU_HT_GROUP_WIDTH;                                              \
    while (cap < needed) cap <<= 1u;                                                \
    if (cap >= t->cap) return true;                                                 \
    return PREFIX##__rehash(t, cap);                                                \
}                                                                                   \
                                                                                    \
MU_INLINE size_t PREFIX##__find_index(const PREFIX##_t *t, KEY_T key, uint64_t h)   \
{                                                                                   \
    if (MU_UNLIKELY(t->len == 0u)) return (size_t)-1;                               \
    uint8_t h2   = mu_ht__h2(h);                                                    \
    size_t  mask = t->cap - 1u;                                                     \
    size_t  pos  = mu_ht__h1(h) & mask;                                             \
    size_t  step = 0;                                                               \
    for (;;) {                                                                      \
        mu_ht__group_t g = mu_ht__group_load(t->ctrl + pos);                        \
        MU_PREFETCH_READ(&t->keys[pos], 3);                                         \
        mu_ht_mask_t   m = mu_ht__group_match(g, h2);                               \
        while (m) {                                                                 \
            size_t idx = (pos + mu_ht__mask_next(&m)) & mask;                       \
            if (MU_LIKELY(EQ_FN(t->keys[idx], key))) return idx;                    \
        }                                                                           \
        if (MU_LIKELY(mu_ht__group_match_empty(g) != 0u)) return (size_t)-1;        \
        step += MU_HT_GROUP_WIDTH;                                                  \
        pos   = (pos + step) & mask;                                                \
    }                                                                               \
}                                                                                   \
                                                                                    \
MU_INLINE bool PREFIX##_contains(const PREFIX##_t *t, KEY_T key)                    \
{                                                                                   \
    if (MU_UNLIKELY(!t || t->len == 0u)) return false;                              \
    uint64_t h = (uint64_t)(HASH_FN(key, t->seed));                                 \
    return PREFIX##__find_index(t, key, h) != (size_t)-1;                           \
}                                                                                   \
                                                                                    \
MU_INLINE bool PREFIX##_put(PREFIX##_t *t, KEY_T key)                               \
{                                                                                   \
    if (MU_UNLIKELY(t->cap == 0u)) {                                                \
        if (!PREFIX##__rehash(t, MU_HT_GROUP_WIDTH)) return false;                  \
    }                                                                               \
    uint64_t h             = (uint64_t)(HASH_FN(key, t->seed));                     \
    uint8_t  h2            = mu_ht__h2(h);                                          \
    size_t   mask          = t->cap - 1u;                                           \
    size_t   pos           = mu_ht__h1(h) & mask;                                   \
    size_t   step          = 0;                                                     \
    size_t   first_deleted = (size_t)-1;                                            \
    for (;;) {                                                                      \
        mu_ht__group_t g = mu_ht__group_load(t->ctrl + pos);                        \
        MU_PREFETCH_READ(&t->keys[pos], 3);                                         \
        mu_ht_mask_t   m = mu_ht__group_match(g, h2);                               \
        while (m) {                                                                 \
            size_t idx = (pos + mu_ht__mask_next(&m)) & mask;                       \
            if (MU_LIKELY(EQ_FN(t->keys[idx], key))) return false;                  \
        }                                                                           \
        if (first_deleted == (size_t)-1) {                                          \
            mu_ht_mask_t md = mu_ht__group_match_empty_or_deleted(g);               \
            if (md) first_deleted = (pos + mu_ht__mask_next(&md)) & mask;           \
        }                                                                           \
        mu_ht_mask_t me = mu_ht__group_match_empty(g);                              \
        if (MU_LIKELY(me != 0u)) {                                                  \
            size_t target    = (first_deleted != (size_t)-1)                        \
                             ? first_deleted                                        \
                             : ((pos + mu_ht__mask_next(&me)) & mask);              \
            bool   was_empty = (t->ctrl[target] == MU_HT_CTRL_EMPTY);               \
            if (MU_UNLIKELY(t->growth_left == 0u && was_empty)) {                   \
                bool same_cap = (t->len < (t->cap >> 1u));                          \
                if (!same_cap && t->cap > (SIZE_MAX >> 1u)) return false;           \
                size_t next_cap = same_cap ? t->cap : (t->cap << 1u);               \
                if (!PREFIX##__rehash(t, next_cap)) return false;                   \
                return PREFIX##_put(t, key);                                        \
            }                                                                       \
            mu_ht__set_ctrl(t->ctrl, t->cap, target, h2);                           \
            t->keys[target] = key;                                                  \
            t->len++;                                                               \
            if (was_empty) t->growth_left--;                                        \
            return true;                                                            \
        }                                                                           \
        step += MU_HT_GROUP_WIDTH;                                                  \
        pos   = (pos + step) & mask;                                                \
    }                                                                               \
}                                                                                   \
                                                                                    \
MU_INLINE void PREFIX##_del_at(PREFIX##_t *t, size_t idx)                           \
{                                                                                   \
    MU_ASSERT(t && idx < t->cap && mu_ht__ctrl_is_full(t->ctrl[idx]));              \
    KEY_DROP_FN(t->keys[idx]);                                                      \
    if (mu_ht__was_never_full(t->ctrl, t->cap, idx)) {                              \
        mu_ht__set_ctrl(t->ctrl, t->cap, idx, MU_HT_CTRL_EMPTY);                    \
        t->growth_left++;                                                           \
    } else {                                                                        \
        mu_ht__set_ctrl(t->ctrl, t->cap, idx, MU_HT_CTRL_DELETED);                  \
    }                                                                               \
    t->len--;                                                                       \
}                                                                                   \
                                                                                    \
MU_INLINE bool PREFIX##_del(PREFIX##_t *t, KEY_T key)                               \
{                                                                                   \
    if (MU_UNLIKELY(!t || t->len == 0u)) return false;                              \
    uint64_t h   = (uint64_t)(HASH_FN(key, t->seed));                               \
    size_t   idx = PREFIX##__find_index(t, key, h);                                 \
    if (idx == (size_t)-1) return false;                                            \
    PREFIX##_del_at(t, idx);                                                        \
    return true;                                                                    \
}                                                                                   \
                                                                                    \
MU_INLINE bool PREFIX##_clone(PREFIX##_t *dst, const PREFIX##_t *src)               \
{                                                                                   \
    mu_ht_alloc alloc = src->alloc.alloc ? src->alloc : mu_ht_default_allocator();  \
    PREFIX##_init_with(dst, src->seed, alloc);                                      \
    if (src->len == 0u) return true;                                                \
    if (!PREFIX##_reserve(dst, src->len)) return false;                             \
    for (size_t i = 0; i < src->cap; ++i) {                                         \
        if (mu_ht__ctrl_is_full(src->ctrl[i])) {                                    \
            PREFIX##_put(dst, src->keys[i]);                                        \
        }                                                                           \
    }                                                                               \
    return true;                                                                    \
}                                                                                   \
                                                                                    \
MU_INLINE size_t PREFIX##_len(const PREFIX##_t *t) { return t->len; }               \
MU_INLINE size_t PREFIX##_cap(const PREFIX##_t *t) { return t->cap; }               \
MU_INLINE double PREFIX##_load_factor(const PREFIX##_t *t)                          \
{                                                                                   \
    return t->cap ? (double)t->len / (double)t->cap : 0.0;                          \
}                                                                                   \
MU_INLINE size_t PREFIX##_memory_bytes(const PREFIX##_t *t)                         \
{                                                                                   \
    return t->cap ? PREFIX##__layout(t->cap, NULL) : 0u;                            \
}

/* -------------------------------------------------------------------------- */
/* Built-in Common Instantiations                                             */
/* -------------------------------------------------------------------------- */

#ifndef MU_HT_NO_BUILTINS

MU_INLINE bool mu_ht__eq_u64(uint64_t a, uint64_t b)       { return a == b; }
MU_INLINE bool mu_ht__eq_i64(int64_t a, int64_t b)         { return a == b; }
MU_INLINE bool mu_ht__eq_u32(uint32_t a, uint32_t b)       { return a == b; }
MU_INLINE bool mu_ht__eq_ptr(const void *a, const void *b) { return a == b; }
MU_INLINE bool mu_ht__eq_str(const char *a, const char *b) { return a == b || (a && b && strcmp(a, b) == 0); }

MU_HT_DEFINE_MAP(mu_ht_u64,     uint64_t,     uint64_t, mu_hash_u64, mu_ht__eq_u64)
MU_HT_DEFINE_MAP(mu_ht_i64,     int64_t,      int64_t,  mu_hash_i64, mu_ht__eq_i64)
MU_HT_DEFINE_MAP(mu_ht_u32,     uint32_t,     uint32_t, mu_hash_u32, mu_ht__eq_u32)
MU_HT_DEFINE_MAP(mu_ht_u64_u32, uint64_t,     uint32_t, mu_hash_u64, mu_ht__eq_u64)
MU_HT_DEFINE_MAP(mu_ht_ptr,     const void *, void *,   mu_hash_ptr, mu_ht__eq_ptr)
MU_HT_DEFINE_MAP(mu_ht_str,     const char *, void *,   mu_hash_str, mu_ht__eq_str)

MU_HT_DEFINE_SET(mu_ht_u64_set, uint64_t,     mu_hash_u64, mu_ht__eq_u64)
MU_HT_DEFINE_SET(mu_ht_str_set, const char *, mu_hash_str, mu_ht__eq_str)

#endif /* MU_HT_NO_BUILTINS */

MU_END_EXTERN_C

#endif /* MU_HASH_TABLE_H */
