#pragma once
#ifndef MU_SPAN_H
#define MU_SPAN_H

/* ===========================================================================
 * mu_span.h — non-owning contiguous views (fat pointers: { data, count }).
 *
 *   mu_span       : raw byte view   (void* data, uint32_t count = BYTES)
 *   mu_span_<t>   : typed view      (T* data,    uint32_t count = ELEMENTS)
 *
 * Out-of-range subspan/slice requests clamp to empty instead of asserting.
 * Declare custom typed spans with `MU_SPAN_DEFINE(type, name)` (or separate
 * `MU_SPAN_OF` + `MU_SPAN_IMPL`). See docs/containers.md for examples.
 * =========================================================================== */

#include "mu_common.h"

MU_BEGIN_EXTERN_C

/* ---------------- Portable Aggregate & Iteration Helpers ---------------- */

#ifdef __cplusplus
#  define MU_AGG(T) T
#else
#  define MU_AGG(T) (T)
#endif

#define mu_span_begin(s)         ((s).data)
#define mu_span_end(s)           ((s).data + (s).count)
#define mu_span_addr(s, i)       (&(s).data[(i)])
#define mu_span_load(s, i)       ((s).data[(i)])
#define mu_span_store(s, i, val) ((s).data[(i)] = (val))

#define mu_span_enumerate(i, s) \
    (uint32_t mu__n_##i = (s).count, i = 0u; i < mu__n_##i; ++i)

#define mu_span_each(T, it, s) \
    (T* it = (s).data, * it##_end = (s).data + (s).count; it != it##_end; ++it)

/* ---------------- Byte View (mu_span) ----------------------------------- */

typedef struct mu_span
{
    void*    data;
    uint32_t count; /* bytes */
} mu_span;

MU_INLINE mu_span mu_span_make(void* ptr, uint32_t byte_count)
{
    mu_span s;
    s.data  = ptr;
    s.count = byte_count;
    return s;
}

#define mu_span_from_array(arr)    mu_span_make((arr), (uint32_t)(sizeof(arr)))
#define mu_span_from_mu_array(arr) mu_span_make((arr), (uint32_t)(array_size(arr) * sizeof(*(arr))))

MU_INLINE mu_span mu_span_slice(mu_span s, uint32_t offset, uint32_t byte_count)
{
    mu_span out = { NULL, 0u };
    if (!s.data || offset >= s.count)
        return out;
    uint64_t remaining = (uint64_t)s.count - (uint64_t)offset;
    out.data           = (char*)s.data + offset;
    out.count          = (uint32_t)MU_MIN((uint64_t)byte_count, remaining);
    return out;
}

MU_INLINE mu_span mu_span_first(mu_span s, uint32_t byte_count)
{
    return mu_span_slice(s, 0u, byte_count);
}

MU_INLINE mu_span mu_span_last(mu_span s, uint32_t byte_count)
{
    if (byte_count >= s.count)
        return s;
    return mu_span_slice(s, s.count - byte_count, byte_count);
}

MU_INLINE bool mu_span_equal(mu_span a, mu_span b)
{
    if (a.count != b.count)
        return false;
    if (a.count == 0u)
        return true;
    return MU_MEMCMP(a.data, b.data, a.count) == 0;
}

MU_INLINE uint32_t mu_span_copy_to(mu_span s, void* dst, uint32_t dst_bytes)
{
    if (!s.data || !dst || dst_bytes == 0u)
        return 0u;
    uint32_t n = MU_MIN(s.count, dst_bytes);
    memmove(dst, s.data, n);
    return n;
}

/* ---------------- Typed Spans (MU_SPAN_OF / MU_SPAN_IMPL) --------------- */

#define MU_SPAN_OF(type, name) \
    typedef struct name        \
    {                          \
        type*    data;         \
        uint32_t count;        \
    } name

#define MU_SPAN_IMPL(type, name)                                                \
    MU_INLINE name name##_make(type* ptr, uint32_t count)                       \
    {                                                                           \
        name s;                                                                 \
        s.data  = ptr;                                                          \
        s.count = count;                                                        \
        return s;                                                               \
    }                                                                           \
    MU_INLINE uint32_t name##_count(name s) { return s.count; }                 \
    MU_INLINE bool     name##_empty(name s) { return s.count == 0u; }           \
    MU_INLINE name name##_sub(name s, uint32_t offset, uint32_t count)          \
    {                                                                           \
        name out = { NULL, 0u };                                                \
        if (!s.data || offset >= s.count)                                       \
            return out;                                                         \
        uint64_t remaining = (uint64_t)s.count - (uint64_t)offset;              \
        out.data           = s.data + offset;                                   \
        out.count          = (uint32_t)MU_MIN((uint64_t)count, remaining);      \
        return out;                                                             \
    }                                                                           \
    MU_INLINE name name##_first(name s, uint32_t count)                         \
    {                                                                           \
        return name##_sub(s, 0u, count);                                        \
    }                                                                           \
    MU_INLINE name name##_last(name s, uint32_t count)                          \
    {                                                                           \
        if (count >= s.count)                                                   \
            return s;                                                           \
        return name##_sub(s, s.count - count, count);                           \
    }                                                                           \
    MU_INLINE int32_t name##_find(name s, type value)                           \
    {                                                                           \
        for (uint32_t i = 0u; i < s.count; ++i)                                 \
            if (s.data[i] == value)                                             \
                return (int32_t)i;                                              \
        return -1;                                                              \
    }                                                                           \
    MU_INLINE bool name##_contains(name s, type value)                          \
    {                                                                           \
        return name##_find(s, value) >= 0;                                      \
    }                                                                           \
    MU_INLINE uint32_t name##_copy_to(name s, type* dst, uint32_t dst_count)    \
    {                                                                           \
        if (!s.data || !dst || dst_count == 0u)                                 \
            return 0u;                                                          \
        uint32_t n = MU_MIN(s.count, dst_count);                                \
        memmove(dst, s.data, (size_t)n * sizeof(type));                         \
        return n;                                                               \
    }                                                                           \
    MU_INLINE name name##_from_bytes(mu_span bytes)                             \
    {                                                                           \
        return name##_make((type*)bytes.data,                                   \
                           (uint32_t)(bytes.count / (uint32_t)sizeof(type)));   \
    }

#define MU_SPAN_DEFINE(type, name) \
    MU_SPAN_OF(type, name);        \
    MU_SPAN_IMPL(type, name)

#define MU_SPAN__BUILTIN_LIST(X) \
    X(uint8_t,  mu_span_u8)      \
    X(uint16_t, mu_span_u16)     \
    X(uint32_t, mu_span_u32)     \
    X(uint64_t, mu_span_u64)     \
    X(int8_t,   mu_span_i8)      \
    X(int16_t,  mu_span_i16)     \
    X(int32_t,  mu_span_i32)     \
    X(int64_t,  mu_span_i64)     \
    X(float,    mu_span_f32)     \
    X(double,   mu_span_f64)     \
    X(size_t,   mu_span_size)    \
    X(void*,    mu_span_ptr)

MU_SPAN__BUILTIN_LIST(MU_SPAN_DEFINE)

#undef MU_SPAN__BUILTIN_LIST

/* Array-to-span helpers (macro: MU_ARRAY_COUNT requires the real array type). */
#define mu_span_u8_from_array(arr)   mu_span_u8_make((arr), (uint32_t)MU_ARRAY_COUNT(arr))
#define mu_span_u16_from_array(arr)  mu_span_u16_make((arr), (uint32_t)MU_ARRAY_COUNT(arr))
#define mu_span_u32_from_array(arr)  mu_span_u32_make((arr), (uint32_t)MU_ARRAY_COUNT(arr))
#define mu_span_u64_from_array(arr)  mu_span_u64_make((arr), (uint32_t)MU_ARRAY_COUNT(arr))
#define mu_span_i8_from_array(arr)   mu_span_i8_make((arr), (uint32_t)MU_ARRAY_COUNT(arr))
#define mu_span_i16_from_array(arr)  mu_span_i16_make((arr), (uint32_t)MU_ARRAY_COUNT(arr))
#define mu_span_i32_from_array(arr)  mu_span_i32_make((arr), (uint32_t)MU_ARRAY_COUNT(arr))
#define mu_span_i64_from_array(arr)  mu_span_i64_make((arr), (uint32_t)MU_ARRAY_COUNT(arr))
#define mu_span_f32_from_array(arr)  mu_span_f32_make((arr), (uint32_t)MU_ARRAY_COUNT(arr))
#define mu_span_f64_from_array(arr)  mu_span_f64_make((arr), (uint32_t)MU_ARRAY_COUNT(arr))
#define mu_span_size_from_array(arr) mu_span_size_make((arr), (uint32_t)MU_ARRAY_COUNT(arr))
#define mu_span_ptr_from_array(arr)  mu_span_ptr_make((arr), (uint32_t)MU_ARRAY_COUNT(arr))

#define mu_span_as_u32(s) mu_span_u32_from_bytes(s)
#define mu_span_as_f32(s) mu_span_f32_from_bytes(s)

/* ---------------- Read-Only ByteSpan (document/push-constant APIs) ------- */

typedef struct ByteSpan
{
    const void* data;
    uint32_t    size;
} ByteSpan;

#define BYTE_SPAN(value) \
    MU_AGG(ByteSpan) { &(value), (uint32_t)sizeof(value) }

MU_END_EXTERN_C

#endif /* MU_SPAN_H */
