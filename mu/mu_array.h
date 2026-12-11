
#pragma once

#include "mu_common.h"

/*
USER POINTER (a)
        |
        v
+---------------------+-----------------------+
| header              | actual data           |
| size | capacity     | a[0] a[1] a[2] ...    |
+---------------------+-----------------------+
        ^
        |
   (a - header_size)

*/

/*
 * C++ needs an explicit cast when a void* result is stored back into a typed
 * pointer; C99 does not. MU_ARRAY_CAST resolves the target type from the
 * destination expression so the macros below stay valid in both languages.
 */
#if defined(_MSC_VER)
#  define MU_ARRAY_CAST(a, p) (decltype(a))(p)
#elif defined(__GNUC__) || defined(__clang__)
#  define MU_ARRAY_CAST(a, p) ((__typeof__(a))(p))
#else
#  define MU_ARRAY_CAST(a, p) (p)
#endif

typedef struct
{
    uint32_t size;
    uint32_t capacity;
    uint32_t _pad0;
    uint32_t _pad1;
} array_header_t;

#define array_header(a) ((array_header_t*)((char*)(a) - sizeof(array_header_t)))

#define array_size(a) ((a) ? array_header(a)->size : 0)
#define array_capacity(a) ((a) ? array_header(a)->capacity : 0)
#define array_clear(a) ((a) ? (array_header(a)->size = 0) : 0)
#define array_free(a) ((a) ? MU_FREE(array_header(a)), (a) = NULL : 0)

#define array_full(a) ((a) && array_size(a) >= array_capacity(a))

MU_INLINE void* array_grow(void* arr, size_t elem_size, uint32_t min_capacity)
{
    uint32_t new_capacity = 16u;

    if(arr)
    {
        uint32_t cur = array_capacity(arr);
        new_capacity = (cur > UINT32_MAX / 2u) ? min_capacity : (cur * 2u);
    }

    if(new_capacity < min_capacity)
        new_capacity = min_capacity;

    if(elem_size > (SIZE_MAX - sizeof(array_header_t)) / (size_t)(new_capacity ? new_capacity : 1u))
        return arr;

    size_t new_size = sizeof(array_header_t) + (size_t)new_capacity * elem_size;

    array_header_t* new_header;

    if(arr)
    {
        new_header = (array_header_t*)MU_REALLOC(array_header(arr), new_size);
        if(!new_header)
            return arr;
    }
    else
    {
        new_header = (array_header_t*)MU_MALLOC(new_size);
        if(!new_header)
            return NULL;
        new_header->size = 0;
    }

    new_header->capacity = new_capacity;

    return (char*)new_header + sizeof(array_header_t);
}
#define array_push(a, val)                                                                                             \
    do                                                                                                                 \
    {                                                                                                                  \
        if(!(a) || array_full(a))                                                                                      \
        {                                                                                                              \
            uint32_t mu__prev_cap = array_capacity(a);                                                                 \
            uint32_t mu__need     = array_size(a) + 1u;                                                                \
            if(mu__need == 0u) break;                                                                                  \
            (a) = MU_ARRAY_CAST(a, array_grow((a), sizeof(*(a)), mu__need));                                           \
            if(!(a) || array_capacity(a) == mu__prev_cap) break;                                                       \
        }                                                                                                              \
        (a)[array_header(a)->size++] = (val);                                                                          \
    } while(0)

#define array_reserve(a, n)                                                                                            \
    do                                                                                                                 \
    {                                                                                                                  \
        uint32_t mu__n = (n);                                                                                          \
        if(!(a) || array_capacity(a) < mu__n)                                                                          \
        {                                                                                                              \
            (a) = MU_ARRAY_CAST(a, array_grow((a), sizeof(*(a)), mu__n));                                              \
        }                                                                                                              \
    } while(0)

#define array_pop(a) ((a) ? --array_header(a)->size : 0)

#define array_back(a) ((a)[array_header(a)->size - 1])

#define array_begin(a) (a)
#define array_end(a)   ((a) ? ((a) + array_header(a)->size) : NULL)

#define array_enumerate(i, a) \
    (uint32_t mu__n_##i = array_size(a), i = 0u; i < mu__n_##i; ++i)

#define array_each(T, it, a) \
    (T* it = array_begin(a), * it##_end = array_end(a); it != it##_end; ++it)

/* ---------------- Fixed-Capacity Inline Array (Stack / Embedded) --------
 * Zero heap allocation; complements the heap stretchy buffer above. */

#define MU_FIXED_ARRAY(T, N) \
    struct                   \
    {                        \
        T        buffer[N];  \
        uint32_t length;     \
    }

#define mu_fixed_array_init(dst)             ((dst).length = 0u)
#define mu_fixed_array_length(a)             ((a).length)
#define mu_fixed_array_capacity(a)           ((uint32_t)MU_ARRAY_COUNT((a).buffer))
#define mu_fixed_array_begin(a)              ((a).buffer)
#define mu_fixed_array_end(a)                ((a).buffer + (a).length)
#define mu_fixed_array_addr(a, i)            (&(a).buffer[(i)])
#define mu_fixed_array_load(a, i)            ((a).buffer[(i)])
#define mu_fixed_array_store(a, i, val)      ((a).buffer[(i)] = (val))
#define mu_fixed_array_push(a, val)          ((a).buffer[(a).length++] = (val))
#define mu_fixed_array_pop(a)                ((a).buffer[--(a).length])
#define mu_fixed_array_resize(dst, sz)       ((dst).length = (sz))

#define mu_fixed_array_enumerate(i, a) \
    (uint32_t mu__n_##i = (a).length, i = 0u; i < mu__n_##i; ++i)

#define mu_fixed_array_each(T, it, a) \
    (T* it = mu_fixed_array_begin(a), * it##_end = mu_fixed_array_end(a); it != it##_end; ++it)
