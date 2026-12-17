#pragma once

/* POSIX feature test, before the first system header of the whole family.
 *
 * glibc locks its feature set as soon as <features.h> is reached, which the
 * very next include (<stddef.h>) does, so a later #define is silently ignored
 * and clock_gettime / mkstemp / mmap disappear under -std=c99. Defining it here
 * means every entry point into the library gets the same libc surface --
 * including the umbrella mu.h, where mu_common.h arrives too late. A caller
 * that includes <stdio.h> before any mu header still has to define
 * _POSIX_C_SOURCE itself; nothing can fix that from inside a header.
 */
#if !defined(_POSIX_C_SOURCE) && !defined(_DEFAULT_SOURCE) && !defined(__cplusplus) && !defined(_WIN32)
#  define _POSIX_C_SOURCE 200809L
#  define _DEFAULT_SOURCE 1
#endif

/*
 * mu_macros.h — the single macro layer for all of mu_lib.
 *
 * Every mu_lib header (the core mu/ family and the standalone modules)
 * includes this file instead of defining its own INLINE / ASSERT / MALLOC
 * family.
 *
 * Conventions:
 *   - Every macro is wrapped in `#ifndef MU_X`, so a user can override it by
 *     defining it before including any mu_lib header.
 *   - All public macros are prefixed `MU_`. There are no per-module variants
 *     (no MU_TS_INLINE, MUC_MALLOC, MU_ECS_FREE, ...).
 *   - `MU_INLINE` already means `static inline`; do not write `static MU_INLINE`.
 *   - `MU_FORCE_INLINE` is the always-inline variant for genuinely hot helpers.
 *
 * Requires C99 (inline, stdint, stdbool) or C++11.
 */

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>

#if defined(_MSC_VER)
#  include <intrin.h>
#endif

/* --------------------------------------------------------------------------
 * Linkage
 * -------------------------------------------------------------------------- */

#ifndef MU_API
#  if defined(MU_STATIC)
#    define MU_API static
#  elif defined(_WIN32) && defined(MU_DLL_EXPORT)
#    define MU_API __declspec(dllexport)
#  elif defined(_WIN32) && defined(MU_DLL_IMPORT)
#    define MU_API __declspec(dllimport)
#  else
#    define MU_API extern
#  endif
#endif

#ifdef __cplusplus
#  define MU_EXTERN_C       extern "C"
#  define MU_BEGIN_EXTERN_C extern "C" {
#  define MU_END_EXTERN_C   }
#else
#  define MU_EXTERN_C       extern
#  define MU_BEGIN_EXTERN_C
#  define MU_END_EXTERN_C
#endif

/* --------------------------------------------------------------------------
 * Compiler attributes
 * -------------------------------------------------------------------------- */

#ifndef MU_INLINE
#  define MU_INLINE static inline
#endif

#ifndef MU_FORCE_INLINE
#  if defined(_MSC_VER)
#    define MU_FORCE_INLINE static __forceinline
#  elif defined(__GNUC__) || defined(__clang__)
#    define MU_FORCE_INLINE static inline __attribute__((always_inline))
#  else
#    define MU_FORCE_INLINE static inline
#  endif
#endif

#ifndef MU_NOINLINE
#  if defined(_MSC_VER)
#    define MU_NOINLINE __declspec(noinline)
#  elif defined(__GNUC__) || defined(__clang__)
#    define MU_NOINLINE __attribute__((noinline))
#  else
#    define MU_NOINLINE
#  endif
#endif

#ifndef MU_RESTRICT
#  if defined(_MSC_VER)
#    define MU_RESTRICT __restrict
#  elif defined(__cplusplus)
#    define MU_RESTRICT __restrict__
#  elif defined(__GNUC__) || defined(__clang__)
#    define MU_RESTRICT restrict
#  else
#    define MU_RESTRICT
#  endif
#endif

#ifndef MU_ALIGN
#  if defined(_MSC_VER)
#    define MU_ALIGN(N) __declspec(align(N))
#  elif defined(__GNUC__) || defined(__clang__)
#    define MU_ALIGN(N) __attribute__((aligned(N)))
#  else
#    define MU_ALIGN(N)
#  endif
#endif

#ifndef MU_THREAD_LOCAL
#  if defined(__cplusplus) && (__cplusplus >= 201103L)
#    define MU_THREAD_LOCAL thread_local
#    define MU_HAS_THREAD_LOCAL 1
#  elif defined(__STDC_VERSION__) && (__STDC_VERSION__ >= 201112L) && !defined(__STDC_NO_THREADS__)
#    define MU_THREAD_LOCAL _Thread_local
#    define MU_HAS_THREAD_LOCAL 1
#  elif defined(__GNUC__) || defined(__clang__)
#    define MU_THREAD_LOCAL __thread
#    define MU_HAS_THREAD_LOCAL 1
#  elif defined(_MSC_VER)
#    define MU_THREAD_LOCAL __declspec(thread)
#    define MU_HAS_THREAD_LOCAL 1
#  else
#    define MU_THREAD_LOCAL
#    define MU_HAS_THREAD_LOCAL 0
#  endif
#endif

/*
 * MU_DEBUG_BREAK() emits a native breakpoint instruction instead of a
 * generic trap, so debuggers stop at the call site with SIGTRAP. It also acts
 * as a compiler barrier, so code after it is not optimized away.
 *
 * The instruction sequences are adapted from Scott Tsai's debugbreak.h
 * (BSD-2-Clause). See mu/mu_debug_break.h for the full notice.
 */
#ifndef MU_DEBUG_BREAK
#  if defined(_MSC_VER)
#    define MU_DEBUG_BREAK() do { __debugbreak(); } while (0)
#  elif defined(__clang__) && defined(__aarch64__) && defined(__APPLE__)
#    define MU_DEBUG_BREAK() do { __builtin_debugtrap(); } while (0)
#  elif defined(__i386__) || defined(__x86_64__)
#    define MU_DEBUG_BREAK() do { __asm__ __volatile__("int3"); } while (0)
#  elif defined(__thumb__)
#    define MU_DEBUG_BREAK() do { __asm__ __volatile__(".inst 0xde01"); } while (0)
#  elif defined(__arm__)
#    define MU_DEBUG_BREAK() do { __asm__ __volatile__(".inst 0xe7f001f0"); } while (0)
#  elif defined(__aarch64__)
#    define MU_DEBUG_BREAK() do { __asm__ __volatile__(".inst 0xd4200000"); } while (0)
#  elif defined(__powerpc__) || defined(__powerpc64__)
#    define MU_DEBUG_BREAK() do { __asm__ __volatile__(".4byte 0x7d821008"); } while (0)
#  elif defined(__riscv)
#    define MU_DEBUG_BREAK() do { __asm__ __volatile__(".4byte 0x00100073"); } while (0)
#  elif defined(__GNUC__) || defined(__clang__)
#    define MU_DEBUG_BREAK() do { __builtin_trap(); } while (0)
#  else
#    define MU_DEBUG_BREAK() do { (*(volatile int*)0 = 0); } while (0)
#  endif
#endif

#ifndef MU_DEPRECATED
#  if defined(_MSC_VER)
#    define MU_DEPRECATED(msg) __declspec(deprecated(msg))
#  elif defined(__GNUC__) || defined(__clang__)
#    define MU_DEPRECATED(msg) __attribute__((deprecated(msg)))
#  else
#    define MU_DEPRECATED(msg)
#  endif
#endif

#ifndef MU_LIKELY
#  if defined(__GNUC__) || defined(__clang__)
#    define MU_LIKELY(x)   __builtin_expect(!!(x), 1)
#    define MU_UNLIKELY(x) __builtin_expect(!!(x), 0)
#  else
#    define MU_LIKELY(x)   (x)
#    define MU_UNLIKELY(x) (x)
#  endif
#endif

#ifndef MU_PREFETCH
#  if defined(__GNUC__) || defined(__clang__)
#    define MU_PREFETCH(addr) __builtin_prefetch(addr)
#  else
#    define MU_PREFETCH(addr) ((void)(addr))
#  endif
#endif

#if defined(__GNUC__) || defined(__clang__)

#define MU_PREFETCH_READ(addr, locality) \
    __builtin_prefetch((addr), 0, (locality))

#define MU_PREFETCH_WRITE(addr, locality) \
    __builtin_prefetch((addr), 1, (locality))

#else

#define MU_PREFETCH_READ(addr, locality) ((void)(addr))
#define MU_PREFETCH_WRITE(addr, locality) ((void)(addr))

#endif

/* --------------------------------------------------------------------------
 * Optimization barriers
 *
 * These exist because a plain store to a static that nothing reads is dead,
 * so gcc deletes the computation that produced it. `volatile` on the value is
 * not the answer: it changes register allocation and the code being measured.
 *
 *   MU_OPAQUE(x)  consumes x as an asm input operand. The compiler must
 *                 materialize x, but x itself is unchanged. Use it inside a
 *                 loop to keep a result alive without storing it.
 *
 *   MU_SINK(x)    copies the bytes of x into a block-scope static volatile.
 *                 Use it when the value must reach the end of the program
 *                 (a checksum, a cross-call accumulator). Works for
 *                 const-qualified scalars and structs; not for bit-fields or
 *                 array rvalues.
 *
 * Neither is a timing fence and neither orders non-volatile memory. They are
 * the general form of mu_bench.h's benchmark-specific barrier, which stays
 * separate because a benchmarking header should not drag in this file.
 * -------------------------------------------------------------------------- */

#ifndef MU_OPAQUE
#  if defined(__GNUC__) || defined(__clang__)
#    define MU_OPAQUE(x) \
        do { __asm__ __volatile__("" : : "g"(x) : "memory"); } while (0)
#  elif defined(_MSC_VER)
#    define MU_OPAQUE(x) \
        do { (void)(x); _ReadWriteBarrier(); } while (0)
#  else
#    define MU_OPAQUE(x) do { (void)(x); } while (0)
#  endif
#endif

#ifndef MU_SINK
#  if defined(__GNUC__) || defined(__clang__)
#    define MU_SINK(x)                                                         \
        do {                                                                   \
            __typeof__(x) mu__sink_value_ = (x);                               \
            static volatile unsigned char                                      \
                MU_CONCAT(mu__sink_bytes_, __LINE__)[sizeof(x)] MU_UNUSED_ATTR; \
            const unsigned char *mu__sink_src_ =                               \
                (const unsigned char *)&mu__sink_value_;                       \
            size_t mu__sink_i_;                                                \
            for (mu__sink_i_ = 0u; mu__sink_i_ < sizeof(x); ++mu__sink_i_)     \
                MU_CONCAT(mu__sink_bytes_, __LINE__)[mu__sink_i_] =            \
                    mu__sink_src_[mu__sink_i_];                                \
        } while (0)
#  else
#    define MU_SINK(x) MU_OPAQUE(x)
#  endif
#endif

/* --------------------------------------------------------------------------
 * Assertions
 *   MU_ASSERT follows the standard assert() convention: compiled out under
 *   NDEBUG. MU_PANIC always aborts.
 * -------------------------------------------------------------------------- */

#ifndef MU_ASSERT
#  define MU_ASSERT(x) assert(x)
#endif

#ifndef MU_PANIC
#  define MU_PANIC() do { MU_DEBUG_BREAK(); abort(); } while (0)
#endif

/* --------------------------------------------------------------------------
 * Allocation and memory.
 *   Route ALL mu_lib allocation through these so a single override redirects
 *   the whole library.
 * -------------------------------------------------------------------------- */

#ifndef MU_CACHE_LINE_SIZE
#  define MU_CACHE_LINE_SIZE 64u
#endif

#ifndef MU_MALLOC
#  define MU_MALLOC(sz)          malloc(sz)
#endif

#ifndef MU_CALLOC
#  define MU_CALLOC(count, sz)   calloc((count), (sz))
#endif

#ifndef MU_REALLOC
#  define MU_REALLOC(ptr, sz)    realloc((ptr), (sz))
#endif

#ifndef MU_FREE
#  define MU_FREE(ptr)           free(ptr)
#endif

/* Cache-line / arbitrary power-of-two aligned heap allocation routed through
 * MU_MALLOC / MU_FREE so single-point allocator overrides cover everything. */
MU_INLINE void* mu_aligned_alloc(size_t size, size_t alignment)
{
    if (alignment == 0u || (alignment & (alignment - 1u)) != 0u)
        return NULL;

    size_t eff_align = (alignment < sizeof(void*)) ? sizeof(void*) : alignment;
    size_t body_size = (size == 0u) ? 1u : size;
    size_t overhead  = sizeof(void*) + (eff_align - 1u);
    if (body_size > SIZE_MAX - overhead)
        return NULL;

    void* raw = MU_MALLOC(body_size + overhead);
    if (!raw)
        return NULL;

    uintptr_t start   = (uintptr_t)raw + (uintptr_t)sizeof(void*);
    uintptr_t mask    = (uintptr_t)eff_align - 1u;
    uintptr_t aligned = (start + mask) & ~mask;
    uintptr_t slot    = aligned - (uintptr_t)sizeof(void*);
    memcpy((void*)slot, &raw, sizeof(raw));
    return (void*)aligned;
}

MU_INLINE void mu_aligned_free(void* ptr)
{
    if (!ptr)
        return;
    uintptr_t slot = (uintptr_t)ptr - (uintptr_t)sizeof(void*);
    void*     raw  = NULL;
    memcpy(&raw, (const void*)slot, sizeof(raw));
    MU_FREE(raw);
}

#ifndef MU_ALIGNED_MALLOC
#  define MU_ALIGNED_MALLOC(sz, align) mu_aligned_alloc((sz), (align))
#endif

#ifndef MU_ALIGNED_FREE
#  define MU_ALIGNED_FREE(ptr)         mu_aligned_free(ptr)
#endif

#ifndef MU_CACHE_ALIGNED_MALLOC
#  define MU_CACHE_ALIGNED_MALLOC(sz)  MU_ALIGNED_MALLOC((sz), MU_CACHE_LINE_SIZE)
#endif

#ifndef MU_CACHE_ALIGNED_FREE
#  define MU_CACHE_ALIGNED_FREE(ptr)   MU_ALIGNED_FREE(ptr)
#endif

#ifndef MU_MEMSET
#  define MU_MEMSET(dst, val, sz)      memset((dst), (val), (sz))
#endif

#ifndef MU_MEMCPY
#  define MU_MEMCPY(dst, src, sz)      memcpy((dst), (src), (sz))
#endif

#ifndef MU_MEMMOVE
#  define MU_MEMMOVE(dst, src, sz)     memmove((dst), (src), (sz))
#endif

#ifndef MU_MEMCMP
#  define MU_MEMCMP(a, b, sz)          memcmp((a), (b), (sz))
#endif

/* --------------------------------------------------------------------------
 * Common constants
 * -------------------------------------------------------------------------- */

#ifndef MU_PI
#  define MU_PI 3.14159265358979323846
#endif

#ifndef MU_TAU
#  define MU_TAU 6.28318530717958647692
#endif

#ifndef MU_DEG2RAD
#  define MU_DEG2RAD (MU_PI / 180.0)
#endif

#ifndef MU_RAD2DEG
#  define MU_RAD2DEG (180.0 / MU_PI)
#endif

#ifndef MU_INVALID_INDEX
#  define MU_INVALID_INDEX UINT32_MAX
#endif

/* --------------------------------------------------------------------------
 * Generic helpers
 * -------------------------------------------------------------------------- */

#ifndef MU_UNUSED
#  define MU_UNUSED(x) (void)(x)
#endif

#ifndef MU_NOOP
#  define MU_NOOP() do { } while (0)
#endif

#ifndef MU_ARRAY_COUNT
#  define MU_ARRAY_COUNT(a) (sizeof(a) / sizeof((a)[0]))
#endif

#ifndef MU_STRINGIFY
#  define MU_STRINGIFY_(x) #x
#  define MU_STRINGIFY(x)  MU_STRINGIFY_(x)
#  define MU_TOSTRING(x)   MU_STRINGIFY(x)
#endif

#ifndef MU_CONCAT
#  define MU_CONCAT_(a, b) a##b
#  define MU_CONCAT(a, b)  MU_CONCAT_(a, b)
#endif

#ifndef MU_IS_POW2
#  define MU_IS_POW2(x) (((x) != 0) && (((x) & ((x) - 1)) == 0))
#endif

#ifndef MU_KB
#  define MU_KB(x) ((unsigned long long)(x) * 1024ull)
#  define MU_MB(x) ((unsigned long long)(x) * 1024ull * 1024ull)
#  define MU_GB(x) ((unsigned long long)(x) * 1024ull * 1024ull * 1024ull)
#endif

#ifndef MU_CEIL
#  define MU_CEIL(x, y)  (((x) + (y) - 1) / (y))
#endif

#ifndef MU_FLOOR
#  define MU_FLOOR(x, y) ((x) / (y))
#endif

#ifndef MU_ALIGN_UP
#  define MU_ALIGN_UP(x, a)   (((x) + ((a) - 1)) & ~((a) - 1))
#endif

#ifndef MU_ALIGN_DOWN
#  define MU_ALIGN_DOWN(x, a) ((x) & ~((a) - 1))
#endif

#ifndef MU_MIN
#  if defined(__GNUC__) || defined(__clang__)
#    define MU_MIN(a, b) ({ __typeof__(a) _mu_a = (a); __typeof__(b) _mu_b = (b); _mu_a < _mu_b ? _mu_a : _mu_b; })
#    define MU_MAX(a, b) ({ __typeof__(a) _mu_a = (a); __typeof__(b) _mu_b = (b); _mu_a > _mu_b ? _mu_a : _mu_b; })
#  else
#    define MU_MIN(a, b) ((a) < (b) ? (a) : (b))
#    define MU_MAX(a, b) ((a) > (b) ? (a) : (b))
#  endif
#endif

#ifndef MU_CLAMP
#  define MU_CLAMP(x, lo, hi) (MU_MIN(MU_MAX((x), (lo)), (hi)))
#endif

#ifndef MU_SWAP
#  define MU_SWAP(type, a, b) do { type _mu_t = (a); (a) = (b); (b) = _mu_t; } while (0)
#endif

#ifndef MU_OFFSET_OF
#  define MU_OFFSET_OF(type, member) ((size_t)&(((type*)0)->member))
#endif

#if (defined(__GNUC__) || defined(__clang__)) && !defined(__cplusplus)

#define MU_CONTAINER_OF(ptr, type, member) ({                     \
    const __typeof__(((type *)0)->member) *_mu_ptr = (ptr);       \
    _Static_assert(                                                   \
        __builtin_types_compatible_p(                                 \
            __typeof__(*_mu_ptr),                                    \
            __typeof__(((type *)0)->member)),                        \
        "MU_CONTAINER_OF: member type mismatch");                    \
    (type *)((char *)_mu_ptr - offsetof(type, member));             \
})

#elif defined(__cplusplus)

#define MU_CONTAINER_OF(ptr, type, member) \
    ((type *)((char *)(const_cast<decltype(((type *)0)->member) *>( \
        static_cast<const decltype(((type *)0)->member) *>(ptr))) - offsetof(type, member)))

#else

#define MU_CONTAINER_OF(ptr, type, member) \
    ((type *)((char *)(ptr) - offsetof(type, member)))

#endif




#if defined(__GNUC__) || defined(__clang__)

#define MU_UNREACHABLE(msg) do {       \
    (void)("" msg);                    \
    assert(!msg);                      \
    __builtin_unreachable();           \
} while (0)

#elif defined(_MSC_VER)

#define MU_UNREACHABLE(msg) do {       \
    (void)("" msg);                    \
    assert(!msg);                      \
    __assume(0);                       \
} while (0)

#else

#define MU_UNREACHABLE(msg) do {       \
    (void)("" msg);                    \
    assert(!msg);                      \
} while (0)

#endif

#if defined(__has_builtin)
#  if __has_builtin(__builtin_assume)
#    define MU_ASSUME(x) __builtin_assume(x)
#  endif
#endif

#ifndef MU_ASSUME
#  if defined(_MSC_VER)
#    define MU_ASSUME(x) __assume(x)
#  elif defined(__GNUC__) || defined(__clang__)
#    define MU_ASSUME(x) do { \
        if (!(x)) __builtin_unreachable(); \
    } while (0)
#  else
#    define MU_ASSUME(x) ((void)0)
#  endif
#endif

#ifndef MU_BIT
#  define MU_BIT(n) (1ull << (n))
#endif

#ifndef MU_HAS_FLAG
#  define MU_HAS_FLAG(x, flag)   (((x) & (flag)) != 0)
#  define MU_SET_FLAG(x, flag)   ((x) |= (flag))
#  define MU_CLEAR_FLAG(x, flag) ((x) &= ~(flag))
#endif

#ifndef MU_STATIC_ASSERT
#  if defined(__STDC_VERSION__) && (__STDC_VERSION__ >= 201112L)
#    define MU_STATIC_ASSERT(cond, msg) _Static_assert(cond, msg)
#  elif defined(__cplusplus)
#    define MU_STATIC_ASSERT(cond, msg) static_assert(cond, msg)
#  else
#    define MU_STATIC_ASSERT_GLUE_(a, b) a##b
#    define MU_STATIC_ASSERT_GLUE(a, b)  MU_STATIC_ASSERT_GLUE_(a, b)
#    if defined(__GNUC__) || defined(__clang__)
#      define MU_STATIC_ASSERT(cond, msg) \
           typedef char MU_STATIC_ASSERT_GLUE(mu_static_assertion_, __LINE__)[(cond) ? 1 : -1] \
               __attribute__((unused))
#    else
#      define MU_STATIC_ASSERT(cond, msg) \
           typedef char MU_STATIC_ASSERT_GLUE(mu_static_assertion_, __LINE__)[(cond) ? 1 : -1]
#    endif
#  endif
#endif




/* --------------------------------------------------------------------------
 * Compiler attributes
 * -------------------------------------------------------------------------- */

#if defined(__GNUC__) || defined(__clang__)

#define MU_PURE __attribute__((pure))

#define MU_CONST __attribute__((const))

#define MU_COLD __attribute__((cold))

#define MU_HOT __attribute__((hot))

#define MU_MUST_CHECK __attribute__((warn_unused_result))

#define MU_PACKED __attribute__((packed))

#define MU_UNUSED_ATTR __attribute__((unused))

#define MU_PUBLIC __attribute__((visibility("default")))

#define MU_PRINTF(fmt, args) __attribute__((format(printf, fmt, args)))

#define MU_RETURNS_NONNULL __attribute__((returns_nonnull))

#else

#define MU_PURE
#define MU_CONST
#define MU_COLD
#define MU_HOT
#define MU_MUST_CHECK
#define MU_PACKED
#define MU_UNUSED_ATTR
#define MU_PUBLIC
#define MU_PRINTF(fmt, args)
#define MU_RETURNS_NONNULL

#endif
/* --------------------------------------------------------------------------
 * Bitfield operations
 * -------------------------------------------------------------------------- */

/* Single-bit masks */
#define MU_BIT32(b) (UINT32_C(1) << (b))
#define MU_BIT64(b) (UINT64_C(1) << (b))

/* All bits below b, exclusive */
#define MU_BITFIELD32_MASK(b) \
    ((b) == 32 ? UINT32_MAX : (MU_BIT32((b)) - 1u))

#define MU_BITFIELD64_MASK(b) \
    ((b) == 64 ? UINT64_MAX : (MU_BIT64((b)) - 1ull))

/* count bits beginning at position b */
#define MU_BITFIELD32_RANGE(b, count) \
    (MU_BITFIELD32_MASK((b) + (count)) & ~MU_BITFIELD32_MASK(b))

#define MU_BITFIELD64_RANGE(b, count) \
    (MU_BITFIELD64_MASK((b) + (count)) & ~MU_BITFIELD64_MASK(b))

/*
enum MaterialFlags {
    MATERIAL_OPAQUE      = MU_BIT32(0),
    MATERIAL_TRANSPARENT = MU_BIT32(1),
    MATERIAL_CAST_SHADOW = MU_BIT32(2),
    MATERIAL_RECEIVE_SUN = MU_BIT32(3),
};

uint32_t flags = MATERIAL_OPAQUE | MATERIAL_CAST_SHADOW;
*/

#define MU_TYPED_MEMCPY(dst, src, count) do {             \
    _Static_assert(sizeof(*(dst)) == sizeof(*(src)),      \
                   "MU_TYPED_MEMCPY: element size mismatch"); \
    memcpy((dst), (src), (count) * sizeof(*(src)));       \
} while (0)

#if defined(__clang__) && __has_attribute(capability)

typedef int MU_LOCK_CAP
    __attribute__((capability("mutex")));

#define MU_GUARDED_BY(lock) \
    __attribute__((guarded_by(lock)))

#define MU_REQUIRES(lock) \
    __attribute__((requires_capability(lock)))

#define MU_ACQUIRE(lock) \
    __attribute__((acquire_capability(lock)))

#define MU_RELEASE(lock) \
    __attribute__((release_capability(lock)))

#else

typedef int MU_LOCK_CAP;

#define MU_GUARDED_BY(lock)
#define MU_REQUIRES(lock)
#define MU_ACQUIRE(lock)
#define MU_RELEASE(lock)

#endif








