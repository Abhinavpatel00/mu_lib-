/*
 * mu_math.h — single-header 3D math for engines, raw float arrays.
 *
 * All types are raw float arrays. All operations use pointer-based API.
 * Zero struct overhead. Zero conversion at the shader boundary.
 * Data is already in the layout the GPU expects — direct memcpy to Vulkan
 * uniform buffers, push constants, and vertex buffers.
 *
 * TYPE LAYOUT (column-major, matches GLSL/Slang exactly):
 *   mu_vec2  = float[2]     8 B   packed
 *   mu_vec3  = float[3]    12 B   packed
 *   mu_vec4  = float[4]    16 B   16-aligned
 *   mu_quat  = float[4]    16 B   (x,y,z,w), identity = (0,0,0,1)
 *   mu_mat3  = float[9]    36 B   column-major
 *   mu_mat4  = float[16]   64 B   16-aligned, column-major
 *
 * API CONVENTION:
 *   Output is the first parameter for most ops: mu_vec3_add(r, a, b)
 *   For mul/inverse/transpose: dst is the last param: mu_mat4_mul(a, b, dst)
 *   Inputs are const float*.
 *
 * BACKENDS: AVX-512F -> AVX2+FMA -> SSE2 -> scalar. Selected by -march=.
 *
 * BENCHMARKS: See BENCHMARK_RESULTS.md. Computation speed is identical to
 * the struct version at -O3. Shader upload is up to 25x faster (zero copy
 * when your GPU object layout matches the UBO).
 */

#pragma once
#ifndef MU_MATH_H
#define MU_MATH_H

#include <math.h>
#include <string.h>
#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ====================================================================== *
 * BACKEND DETECTION (same as mu_math.h)                                  *
 * ====================================================================== */

#if defined(MU_MATH_SCALAR)
#elif defined(__AVX512F__)
#  define MU_RAW_AVX512 1
#  define MU_RAW_AVX2   1
#  define MU_RAW_SSE    1
#  include <immintrin.h>
#elif defined(__AVX2__)
#  define MU_RAW_AVX2   1
#  define MU_RAW_SSE    1
#  include <immintrin.h>
#elif defined(__AVX__)
#  define MU_RAW_SSE    1
#  include <immintrin.h>
#elif defined(__SSE2__) || defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 2)
#  define MU_RAW_SSE    1
#  include <emmintrin.h>
#endif

#if defined(MU_RAW_SSE) && defined(__SSE4_1__)
#  define MU_RAW_SSE41  1
#endif
#if defined(MU_RAW_SSE) && defined(__SSE3__)
#  define MU_RAW_HADD   1
#endif
#if defined(MU_RAW_SSE) && defined(__FMA__)
#  define MU_RAW_FMA    1
#endif

/* ====================================================================== *
 * TYPES                                                                  *
 * ====================================================================== */

typedef float mu_vec2[2];
typedef float mu_vec3[3];
typedef float mu_vec4[4]  __attribute__((aligned(16)));
typedef float mu_quat[4]  __attribute__((aligned(16)));
typedef float mu_mat3[9];
typedef float mu_mat4[16] __attribute__((aligned(16)));
typedef float mu_plane[4];

typedef struct mu_frustum {
    mu_plane p[6];
} mu_frustum;

/* matrix-in-registers (hot path) */
typedef struct mu_mat4_hot {
#if defined(MU_RAW_SSE)
    __m128 c0, c1, c2, c3;
#else
    mu_vec4 c0, c1, c2, c3;
#endif
} mu_mat4_hot;

/* 4-wide palette */
#if defined(MU_RAW_AVX512)
typedef struct __attribute__((aligned(64))) mu_mat4x4 { __m512 col[4]; } mu_mat4x4;
#else
typedef struct __attribute__((aligned(64))) mu_mat4x4 { mu_mat4 m[4]; } mu_mat4x4;
#endif

/* ====================================================================== *
 * SCALAR HELPERS                                                         *
 * ====================================================================== */

#define MU_RAW_EPS 1e-6f

static inline float mu_radians(float deg) { return deg * 0.017453292519943295f; }
static inline float mu_degrees(float rad) { return rad * 57.29577951308232f; }
static inline float mu_lerp(float a, float b, float t) { return a + (b - a) * t; }
static inline float mu_clamp(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }

/* ==== Angles as turns ====================================================
 * 1.0 turn == one full rotation == 2*pi radians. Turns make periodicity
 * explicit: wrapping is `x - floorf(x)`, there is no pi in caller code, and
 * quadrant symmetry is readable. Convert to radians only at the libm call.
 *
 * These assume finite inputs. `mu_turn_wrap` is exact for |t| < 2^23 when
 * compiled for float; beyond that the subtraction loses the low bits, the
 * same way any float angle does.
 */
#ifndef MU_MATH_TURN_TAU
#  define MU_MATH_TURN_TAU      6.28318530717958647692f
#endif
#ifndef MU_MATH_TURN_INV_TAU
#  define MU_MATH_TURN_INV_TAU  0.15915494309189533577f
#endif

static inline float mu_turns_to_radians(float turns) { return turns * MU_MATH_TURN_TAU; }
static inline float mu_radians_to_turns(float radians) { return radians * MU_MATH_TURN_INV_TAU; }

/* Wrap into [0, 1). */
static inline float mu_turn_wrap(float turns) { return turns - floorf(turns); }

/* Wrap into [-0.5, 0.5); ties (x.5) go to -0.5. */
static inline float mu_turn_wrap_signed(float turns) { return turns - floorf(turns + 0.5f); }

/* Shortest signed rotation from `from` to `to`, in [-0.5, 0.5). */
static inline float mu_turn_delta(float from, float to)
{
    const float d = to - from;

    return d - floorf(d + 0.5f);
}

/* Interpolate the short way round; the result is wrapped to [0, 1). */
static inline float mu_turn_lerp(float a, float b, float t)
{
    return mu_turn_wrap(a + mu_turn_delta(a, b) * t);
}

static inline float mu_sin_turns(float turns) { return sinf(turns * MU_MATH_TURN_TAU); }
static inline float mu_cos_turns(float turns) { return cosf(turns * MU_MATH_TURN_TAU); }

/* atan2 in turns, in [-0.5, 0.5]. */
static inline float mu_atan2_turns(float y, float x)
{
    return atan2f(y, x) * MU_MATH_TURN_INV_TAU;
}

static inline float mu_rsqrt_f32(float x)
{
#if defined(MU_RAW_SSE)
    __m128 v = _mm_set_ss(x);
    __m128 r = _mm_rsqrt_ss(v);
    r = _mm_mul_ss(r, _mm_sub_ss(_mm_set_ss(1.5f),
                _mm_mul_ss(_mm_mul_ss(v, _mm_set_ss(0.5f)),
                    _mm_mul_ss(r, r))));
    return _mm_cvtss_f32(r);
#else
    float y = 1.0f / sqrtf(x);
    return y * (1.5f - 0.5f * x * y * y);
#endif
}

/* ====================================================================== *
 * VEC2                                                                   *
 * ====================================================================== */

static inline void mu_vec2_make(float* r, float x, float y) { r[0]=x; r[1]=y; }
static inline void mu_vec2_add(float* r, const float* a, const float* b) { r[0]=a[0]+b[0]; r[1]=a[1]+b[1]; }
static inline void mu_vec2_sub(float* r, const float* a, const float* b) { r[0]=a[0]-b[0]; r[1]=a[1]-b[1]; }
static inline void mu_vec2_scale(float* r, const float* a, float s) { r[0]=a[0]*s; r[1]=a[1]*s; }
static inline float mu_vec2_dot(const float* a, const float* b) { return a[0]*b[0]+a[1]*b[1]; }
static inline float mu_vec2_cross(const float* a, const float* b) { return a[0]*b[1]-a[1]*b[0]; }
static inline float mu_vec2_length2(const float* v) { return mu_vec2_dot(v,v); }
static inline float mu_vec2_length(const float* v) { return sqrtf(mu_vec2_length2(v)); }
static inline void mu_vec2_normalize(float* r, const float* v)
{
    float len = sqrtf(mu_vec2_length2(v));
    if (!(len > 0.0f)) { r[0]=0.0f; r[1]=0.0f; return; }
    mu_vec2_scale(r, v, 1.0f / len);
}

/* ====================================================================== *
 * VEC3                                                                   *
 * ====================================================================== */

static inline void mu_vec3_make(float* r, float x, float y, float z) { r[0]=x; r[1]=y; r[2]=z; }
static inline void mu_vec3_splat(float* r, float s) { r[0]=r[1]=r[2]=s; }
static inline void mu_vec3_zero(float* r) { r[0]=r[1]=r[2]=0.0f; }
static inline void mu_vec3_copy(float* r, const float* s) { r[0]=s[0]; r[1]=s[1]; r[2]=s[2]; }

static inline void mu_vec3_from_vec4(float* r, const float* v) { r[0]=v[0]; r[1]=v[1]; r[2]=v[2]; }
static inline void mu_vec3_to_vec4(float* r, const float* v, float w) { r[0]=v[0]; r[1]=v[1]; r[2]=v[2]; r[3]=w; }

static inline void mu_vec3_add(float* r, const float* a, const float* b) { r[0]=a[0]+b[0]; r[1]=a[1]+b[1]; r[2]=a[2]+b[2]; }
static inline void mu_vec3_sub(float* r, const float* a, const float* b) { r[0]=a[0]-b[0]; r[1]=a[1]-b[1]; r[2]=a[2]-b[2]; }
static inline void mu_vec3_mul(float* r, const float* a, const float* b) { r[0]=a[0]*b[0]; r[1]=a[1]*b[1]; r[2]=a[2]*b[2]; }
static inline void mu_vec3_scale(float* r, const float* a, float s) { r[0]=a[0]*s; r[1]=a[1]*s; r[2]=a[2]*s; }
static inline void mu_vec3_negate(float* r, const float* a) { r[0]=-a[0]; r[1]=-a[1]; r[2]=-a[2]; }

static inline void mu_vec3_min(float* r, const float* a, const float* b)
{
    r[0] = a[0]<b[0]?a[0]:b[0]; r[1] = a[1]<b[1]?a[1]:b[1]; r[2] = a[2]<b[2]?a[2]:b[2];
}
static inline void mu_vec3_max(float* r, const float* a, const float* b)
{
    r[0] = a[0]>b[0]?a[0]:b[0]; r[1] = a[1]>b[1]?a[1]:b[1]; r[2] = a[2]>b[2]?a[2]:b[2];
}
static inline void mu_vec3_abs(float* r, const float* a) { r[0]=fabsf(a[0]); r[1]=fabsf(a[1]); r[2]=fabsf(a[2]); }

static inline void mu_vec3_lerp(float* r, const float* a, const float* b, float t)
{
    r[0]=a[0]+(b[0]-a[0])*t; r[1]=a[1]+(b[1]-a[1])*t; r[2]=a[2]+(b[2]-a[2])*t;
}
static inline void mu_vec3_muladd(float* r, const float* a, float s, const float* b)
{
    r[0]=a[0]*s+b[0]; r[1]=a[1]*s+b[1]; r[2]=a[2]*s+b[2];
}

static inline float mu_vec3_dot(const float* a, const float* b)
{
    return a[0]*b[0] + a[1]*b[1] + a[2]*b[2];
}
static inline float mu_vec3_dot2(const float* a, const float* b)
{
    return a[0]*b[0] + a[1]*b[1];
}
static inline void mu_vec3_cross(float* r, const float* a, const float* b)
{
    float x = a[1]*b[2] - a[2]*b[1];
    float y = a[2]*b[0] - a[0]*b[2];
    float z = a[0]*b[1] - a[1]*b[0];
    r[0] = x; r[1] = y; r[2] = z;
}

static inline float mu_vec3_length2(const float* v) { return mu_vec3_dot(v,v); }
static inline float mu_vec3_length(const float* v)  { return sqrtf(mu_vec3_dot(v,v)); }
static inline float mu_vec3_distance2(const float* a, const float* b)
{
    float dx=a[0]-b[0], dy=a[1]-b[1], dz=a[2]-b[2];
    return dx*dx+dy*dy+dz*dz;
}
static inline float mu_vec3_distance(const float* a, const float* b) { return sqrtf(mu_vec3_distance2(a,b)); }

static inline void mu_vec3_normalize(float* r, const float* v)
{
    float len = mu_vec3_length(v);
    if (!(len > 0.0f)) { mu_vec3_zero(r); return; }
    float inv = 1.0f / len;
    r[0]=v[0]*inv; r[1]=v[1]*inv; r[2]=v[2]*inv;
}
static inline void mu_vec3_normalize_fast(float* r, const float* v)
{
    float inv = mu_rsqrt_f32(mu_vec3_length2(v));
    r[0]=v[0]*inv; r[1]=v[1]*inv; r[2]=v[2]*inv;
}

static inline void mu_vec3_reflect(float* r, const float* v, const float* n)
{
    float d = mu_vec3_dot(v, n);
    r[0] = v[0] - 2.0f*d*n[0];
    r[1] = v[1] - 2.0f*d*n[1];
    r[2] = v[2] - 2.0f*d*n[2];
}
static inline void mu_vec3_project(float* r, const float* v, const float* onto)
{
    float d = mu_vec3_dot(v, onto);
    r[0]=onto[0]*d; r[1]=onto[1]*d; r[2]=onto[2]*d;
}

/* ====================================================================== *
 * VEC4                                                                   *
 * ====================================================================== */

static inline void mu_vec4_make(float* r, float x, float y, float z, float w)
{ r[0]=x; r[1]=y; r[2]=z; r[3]=w; }
static inline void mu_vec4_splat(float* r, float s) { r[0]=r[1]=r[2]=r[3]=s; }
static inline void mu_vec4_zero(float* r) { r[0]=r[1]=r[2]=r[3]=0.0f; }
static inline void mu_vec4_copy(float* r, const float* s) { r[0]=s[0]; r[1]=s[1]; r[2]=s[2]; r[3]=s[3]; }

static inline void mu_vec4_add(float* r, const float* a, const float* b)
{
#if defined(MU_RAW_SSE)
    _mm_storeu_ps(r, _mm_add_ps(_mm_loadu_ps(a), _mm_loadu_ps(b)));
#else
    r[0]=a[0]+b[0]; r[1]=a[1]+b[1]; r[2]=a[2]+b[2]; r[3]=a[3]+b[3];
#endif
}
static inline void mu_vec4_sub(float* r, const float* a, const float* b)
{
#if defined(MU_RAW_SSE)
    _mm_storeu_ps(r, _mm_sub_ps(_mm_loadu_ps(a), _mm_loadu_ps(b)));
#else
    r[0]=a[0]-b[0]; r[1]=a[1]-b[1]; r[2]=a[2]-b[2]; r[3]=a[3]-b[3];
#endif
}
static inline void mu_vec4_mul(float* r, const float* a, const float* b)
{
#if defined(MU_RAW_SSE)
    _mm_storeu_ps(r, _mm_mul_ps(_mm_loadu_ps(a), _mm_loadu_ps(b)));
#else
    r[0]=a[0]*b[0]; r[1]=a[1]*b[1]; r[2]=a[2]*b[2]; r[3]=a[3]*b[3];
#endif
}
static inline void mu_vec4_scale(float* r, const float* a, float s)
{
#if defined(MU_RAW_SSE)
    _mm_storeu_ps(r, _mm_mul_ps(_mm_loadu_ps(a), _mm_set1_ps(s)));
#else
    r[0]=a[0]*s; r[1]=a[1]*s; r[2]=a[2]*s; r[3]=a[3]*s;
#endif
}
static inline float mu_vec4_dot(const float* a, const float* b)
{
#if defined(MU_RAW_SSE41)
    __m128 p = _mm_dp_ps(_mm_loadu_ps(a), _mm_loadu_ps(b), 0xF1);
    return _mm_cvtss_f32(p);
#elif defined(MU_RAW_HADD)
    __m128 p = _mm_mul_ps(_mm_loadu_ps(a), _mm_loadu_ps(b));
    __m128 s = _mm_hadd_ps(p, p);
    s = _mm_hadd_ps(s, s);
    return _mm_cvtss_f32(s);
#else
    return a[0]*b[0]+a[1]*b[1]+a[2]*b[2]+a[3]*b[3];
#endif
}
static inline float mu_vec4_length2(const float* a) { return mu_vec4_dot(a,a); }
static inline float mu_vec4_length(const float* a) { return sqrtf(mu_vec4_dot(a,a)); }

static inline void mu_vec4_normalize(float* r, const float* a)
{
    float len = mu_vec4_length(a);
    if (len <= 1e-20f) { mu_vec4_zero(r); return; }
    float inv = 1.0f/len;
    r[0]=a[0]*inv; r[1]=a[1]*inv; r[2]=a[2]*inv; r[3]=a[3]*inv;
}

static inline void mu_vec4_lerp(float* r, const float* a, const float* b, float t)
{
#if defined(MU_RAW_SSE)
    __m128 va = _mm_loadu_ps(a);
    __m128 vt = _mm_set1_ps(t);
    _mm_storeu_ps(r, _mm_add_ps(va, _mm_mul_ps(_mm_sub_ps(_mm_loadu_ps(b), va), vt)));
#else
    r[0]=a[0]+(b[0]-a[0])*t; r[1]=a[1]+(b[1]-a[1])*t;
    r[2]=a[2]+(b[2]-a[2])*t; r[3]=a[3]+(b[3]-a[3])*t;
#endif
}

/* ====================================================================== *
 * QUATERNION (xyzw)                                                      *
 * ====================================================================== */

static inline void mu_quat_identity(float* r) { r[0]=0; r[1]=0; r[2]=0; r[3]=1; }

static inline void mu_quat_axis_angle(float* r, const float* axis, float radians)
{
    float n[3];
    mu_vec3_normalize(n, axis);
    float h = 0.5f * radians;
    float s = sinf(h);
    r[0]=n[0]*s; r[1]=n[1]*s; r[2]=n[2]*s; r[3]=cosf(h);
}

static inline void mu_quat_mul(float* r, const float* a, const float* b)
{
    float x = a[3]*b[0] + a[0]*b[3] + a[1]*b[2] - a[2]*b[1];
    float y = a[3]*b[1] - a[0]*b[2] + a[1]*b[3] + a[2]*b[0];
    float z = a[3]*b[2] + a[0]*b[1] - a[1]*b[0] + a[2]*b[3];
    float w = a[3]*b[3] - a[0]*b[0] - a[1]*b[1] - a[2]*b[2];
    r[0]=x; r[1]=y; r[2]=z; r[3]=w;
}

static inline void mu_quat_conjugate(float* r, const float* q) { r[0]=-q[0]; r[1]=-q[1]; r[2]=-q[2]; r[3]=q[3]; }
static inline float mu_quat_dot(const float* a, const float* b) { return mu_vec4_dot(a,b); }

static inline void mu_quat_normalize(float* r, const float* q)
{
    float d = mu_vec4_dot(q,q);
    if (!(d > 1e-30f)) { r[0]=0.0f; r[1]=0.0f; r[2]=0.0f; r[3]=1.0f; return; }
    float inv = mu_rsqrt_f32(d);
    mu_vec4_scale(r, q, inv);
}

static inline void mu_quat_rotate_vec3(float* r, const float* q, const float* v)
{
    float qv[3], t[3], c[3];
    qv[0]=q[0]; qv[1]=q[1]; qv[2]=q[2];
    mu_vec3_cross(t, qv, v);
    mu_vec3_scale(t, t, 2.0f);
    mu_vec3_cross(c, qv, t);
    r[0] = v[0] + q[3]*t[0] + c[0];
    r[1] = v[1] + q[3]*t[1] + c[1];
    r[2] = v[2] + q[3]*t[2] + c[2];
}

static inline void mu_quat_slerp(float* r, const float* a, const float* b, float t)
{
    float d = mu_vec4_dot(a, b);
    float aa[4]; mu_vec4_copy(aa, a);

    if (d < 0.0f) { mu_vec4_scale(aa, aa, -1.0f); d = -d; }
    if (d >= 1.0f) { mu_vec4_copy(r, aa); return; }

    float sin_theta = sqrtf(1.0f - d*d);
    if (fabsf(sin_theta) < 0.001f) {
        float tmp[4];
        mu_vec4_lerp(tmp, aa, b, t);
        mu_quat_normalize(r, tmp);
        return;
    }

    float angle = acosf(d);
    float s0 = sinf((1.0f-t)*angle);
    float s1 = sinf(t*angle);
    float tmp[4];
    mu_vec4_scale(tmp, aa, s0);
    float tmp2[4];
    mu_vec4_scale(tmp2, b, s1);
    mu_vec4_add(r, tmp, tmp2);
    mu_vec4_scale(r, r, 1.0f/sin_theta);
}

static inline void mu_quat_nlerp(float* r, const float* a, const float* b, float t)
{
    float bb[4]; mu_vec4_copy(bb, b);
    if (mu_vec4_dot(a,b) < 0.0f) mu_vec4_scale(bb, bb, -1.0f);
    float tmp[4];
    mu_vec4_sub(tmp, bb, a);
    mu_vec4_scale(tmp, tmp, t);
    mu_vec4_add(r, a, tmp);
    mu_quat_normalize(r, r);
}

/* ====================================================================== *
 * MAT3 (column-major, 9 floats: col0[0..2] col1[0..2] col2[0..2])      *
 * ====================================================================== */

static inline void mu_mat3_identity(float* r)
{
    r[0]=1; r[1]=0; r[2]=0;
    r[3]=0; r[4]=1; r[5]=0;
    r[6]=0; r[7]=0; r[8]=1;
}

#define MU__M3(c,row) m[(c)*3+(row)]

static inline void mu_mat3_mulv(float* r, const float* m, const float* v)
{
    float x = m[0]*v[0] + m[3]*v[1] + m[6]*v[2];
    float y = m[1]*v[0] + m[4]*v[1] + m[7]*v[2];
    float z = m[2]*v[0] + m[5]*v[1] + m[8]*v[2];
    r[0] = x; r[1] = y; r[2] = z;
}

static inline void mu_mat3_mul(float* r, const float* a, const float* b)
{
    float tmp[9];
    mu_mat3_mulv(&tmp[0], a, &b[0]);
    mu_mat3_mulv(&tmp[3], a, &b[3]);
    mu_mat3_mulv(&tmp[6], a, &b[6]);
    memcpy(r, tmp, 36);
}

static inline void mu_mat3_from_mat4_linear(float* r, const float* m)
{
    /* m is a mu_mat4 (16 floats), extract upper-left 3x3 */
    r[0]=m[0]; r[1]=m[1]; r[2]=m[2];
    r[3]=m[4]; r[4]=m[5]; r[5]=m[6];
    r[6]=m[8]; r[7]=m[9]; r[8]=m[10];
}

static inline void mu_mat3_inverse(float* r, const float* m)
{
    float c0[3]={m[0],m[1],m[2]}, c1[3]={m[3],m[4],m[5]}, c2[3]={m[6],m[7],m[8]};
    float x12[3], x20[3], x01[3];
    mu_vec3_cross(x12, c1, c2);
    float det = mu_vec3_dot(c0, x12);
    float inv = (det != 0.0f) ? (1.0f/det) : 0.0f;
    mu_vec3_cross(x20, c2, c0);
    mu_vec3_cross(x01, c0, c1);
    /* rows of adjugate become columns (transposed) */
    r[0]=x12[0]*inv; r[1]=x20[0]*inv; r[2]=x01[0]*inv;
    r[3]=x12[1]*inv; r[4]=x20[1]*inv; r[5]=x01[1]*inv;
    r[6]=x12[2]*inv; r[7]=x20[2]*inv; r[8]=x01[2]*inv;
}

static inline void mu_mat3_transpose(float* r, const float* m)
{
    float m1 = m[1], m2 = m[2], m5 = m[5];
    r[0]=m[0]; r[1]=m[3]; r[2]=m[6];
    r[3]=m1;   r[4]=m[4]; r[5]=m[7];
    r[6]=m2;   r[7]=m5;   r[8]=m[8];
}

static inline void mu_mat3_inverse_transpose(float* r, const float* m)
{
    float inv[9];
    mu_mat3_inverse(inv, m);
    mu_mat3_transpose(r, inv);
}

static inline void mu_mat3_cofactor(float* r, const float* m)
{
    float c0[3]={m[0],m[1],m[2]}, c1[3]={m[3],m[4],m[5]}, c2[3]={m[6],m[7],m[8]};
    mu_vec3_cross(&r[0], c1, c2);
    mu_vec3_cross(&r[3], c2, c0);
    mu_vec3_cross(&r[6], c0, c1);
}

#undef MU__M3

/* ====================================================================== *
 * MAT4 CONSTRUCTION                                                      *
 * ====================================================================== */

static inline void mu_mat4_zero(float* r) { memset(r, 0, 64); }

static inline void mu_mat4_identity(float* r)
{
    memset(r, 0, 64);
    r[0]=r[5]=r[10]=r[15]=1.0f;
}

static inline void mu_mat4_from_quat(float* r, const float* q)
{
    float xx=q[0]*q[0], yy=q[1]*q[1], zz=q[2]*q[2];
    float xy=q[0]*q[1], xz=q[0]*q[2], yz=q[1]*q[2];
    float wx=q[3]*q[0], wy=q[3]*q[1], wz=q[3]*q[2];

    r[0]=1.0f-2.0f*(yy+zz); r[1]=2.0f*(xy+wz);       r[2]=2.0f*(xz-wy);       r[3]=0.0f;
    r[4]=2.0f*(xy-wz);       r[5]=1.0f-2.0f*(xx+zz); r[6]=2.0f*(yz+wx);       r[7]=0.0f;
    r[8]=2.0f*(xz+wy);       r[9]=2.0f*(yz-wx);       r[10]=1.0f-2.0f*(xx+yy); r[11]=0.0f;
    r[12]=0.0f;              r[13]=0.0f;              r[14]=0.0f;              r[15]=1.0f;
}

static inline void mu_mat4_trs(float* r, const float* translation, const float* rotation, const float* scale)
{
    mu_mat4_from_quat(r, rotation);
    r[0]*=scale[0]; r[1]*=scale[0]; r[2]*=scale[0];
    r[4]*=scale[1]; r[5]*=scale[1]; r[6]*=scale[1];
    r[8]*=scale[2]; r[9]*=scale[2]; r[10]*=scale[2];
    r[12]=translation[0]; r[13]=translation[1]; r[14]=translation[2]; r[15]=1.0f;
}

static inline void mu_mat4_translate(float* r, const float* t)
{
    mu_mat4_identity(r);
    r[12]=t[0]; r[13]=t[1]; r[14]=t[2];
}

static inline void mu_mat4_scale(float* r, const float* s)
{
    mu_mat4_identity(r);
    r[0]=s[0]; r[5]=s[1]; r[10]=s[2];
}

static inline void mu_mat4_rotate(float* r, const float* axis, float radians)
{
    float q[4];
    mu_quat_axis_angle(q, axis, radians);
    mu_mat4_from_quat(r, q);
}

static inline void mu_mat4_perspective(float* r, float fovy_rad, float aspect, float znear, float zfar)
{
    float f = 1.0f / tanf(0.5f * fovy_rad);
    mu_mat4_zero(r);
    r[0] = f / aspect;
    r[5] = f;
    float nf = 1.0f / (znear - zfar);
    r[10] = (zfar + znear) * nf;
    r[11] = -1.0f;
    r[14] = 2.0f * zfar * znear * nf;
}

/* Right-handed, zero-to-one depth (D3D / Vulkan / Metal / WebGPU): a point at
 * z = -znear maps to ndc z = 0, a point at z = -zfar maps to ndc z = 1. The
 * OpenGL [-1,1] variant above is `mu_mat4_perspective`. Vulkan additionally
 * wants the Y flip; apply it to the view matrix (or negate r[5]) at the call
 * site so this stays the same projection every other API sees. */
static inline void mu_mat4_perspective_zo(float* r, float fovy_rad, float aspect, float znear, float zfar)
{
    float f = 1.0f / tanf(0.5f * fovy_rad);
    float nf = 1.0f / (znear - zfar);
    mu_mat4_zero(r);
    r[0] = f / aspect;
    r[5] = f;
    r[10] = zfar * nf;
    r[11] = -1.0f;
    r[14] = zfar * znear * nf;
}

static inline void mu_mat4_ortho(float* r, float left, float right, float bottom, float top, float znear, float zfar)
{
    mu_mat4_identity(r);
    r[0] = 2.0f/(right-left);
    r[5] = 2.0f/(top-bottom);
    r[10] = -2.0f/(zfar-znear);
    r[12] = -(right+left)/(right-left);
    r[13] = -(top+bottom)/(top-bottom);
    r[14] = -(zfar+znear)/(zfar-znear);
}

static inline void mu_mat4_look_at(float* r, const float* eye, const float* target, const float* up)
{
    float f[3], s[3], u[3], tmp[3];
    mu_vec3_sub(tmp, target, eye);
    mu_vec3_normalize(f, tmp);
    mu_vec3_cross(s, f, up);
    mu_vec3_normalize(s, s);
    mu_vec3_cross(u, s, f);

    r[0]=s[0];  r[1]=u[0];  r[2]=-f[0]; r[3]=0.0f;
    r[4]=s[1];  r[5]=u[1];  r[6]=-f[1]; r[7]=0.0f;
    r[8]=s[2];  r[9]=u[2];  r[10]=-f[2]; r[11]=0.0f;
    r[12]=-mu_vec3_dot(s,eye);
    r[13]=-mu_vec3_dot(u,eye);
    r[14]= mu_vec3_dot(f,eye);
    r[15]=1.0f;
}

/* ====================================================================== *
 * MAT4 ARITHMETIC                                                        *
 * ====================================================================== */

static inline void mu_mat4_mul(const float* a, const float* b, float* dst)
{
#if defined(MU_RAW_SSE)
    __m128 l, v0, v1, v2, v3;
    __m128 r0 = _mm_loadu_ps(&b[0]);
    __m128 r1 = _mm_loadu_ps(&b[4]);
    __m128 r2 = _mm_loadu_ps(&b[8]);
    __m128 r3 = _mm_loadu_ps(&b[12]);

#define MU__SPLAT_X(v) _mm_shuffle_ps((v),(v),_MM_SHUFFLE(0,0,0,0))
#define MU__SPLAT_Y(v) _mm_shuffle_ps((v),(v),_MM_SHUFFLE(1,1,1,1))
#define MU__SPLAT_Z(v) _mm_shuffle_ps((v),(v),_MM_SHUFFLE(2,2,2,2))
#define MU__SPLAT_W(v) _mm_shuffle_ps((v),(v),_MM_SHUFFLE(3,3,3,3))
#if defined(MU_RAW_FMA)
#  define MU__FMA(a,b,c) _mm_fmadd_ps((a),(b),(c))
#else
#  define MU__FMA(a,b,c) _mm_add_ps(_mm_mul_ps((a),(b)),(c))
#endif

    l  = _mm_loadu_ps(&a[0]);
    v0 = _mm_mul_ps(MU__SPLAT_X(r0), l);
    v1 = _mm_mul_ps(MU__SPLAT_X(r1), l);
    v2 = _mm_mul_ps(MU__SPLAT_X(r2), l);
    v3 = _mm_mul_ps(MU__SPLAT_X(r3), l);
    l  = _mm_loadu_ps(&a[4]);
    v0 = MU__FMA(MU__SPLAT_Y(r0), l, v0);
    v1 = MU__FMA(MU__SPLAT_Y(r1), l, v1);
    v2 = MU__FMA(MU__SPLAT_Y(r2), l, v2);
    v3 = MU__FMA(MU__SPLAT_Y(r3), l, v3);
    l  = _mm_loadu_ps(&a[8]);
    v0 = MU__FMA(MU__SPLAT_Z(r0), l, v0);
    v1 = MU__FMA(MU__SPLAT_Z(r1), l, v1);
    v2 = MU__FMA(MU__SPLAT_Z(r2), l, v2);
    v3 = MU__FMA(MU__SPLAT_Z(r3), l, v3);
    l  = _mm_loadu_ps(&a[12]);
    v0 = MU__FMA(MU__SPLAT_W(r0), l, v0);
    v1 = MU__FMA(MU__SPLAT_W(r1), l, v1);
    v2 = MU__FMA(MU__SPLAT_W(r2), l, v2);
    v3 = MU__FMA(MU__SPLAT_W(r3), l, v3);

    _mm_storeu_ps(&dst[0], v0);
    _mm_storeu_ps(&dst[4], v1);
    _mm_storeu_ps(&dst[8], v2);
    _mm_storeu_ps(&dst[12], v3);
#undef MU__SPLAT_X
#undef MU__SPLAT_Y
#undef MU__SPLAT_Z
#undef MU__SPLAT_W
#undef MU__FMA
#else
    float tmp[16];
    int j, k;
    for (j = 0; j < 4; j++) {
        float r0=0,r1=0,r2=0,r3=0;
        for (k = 0; k < 4; k++) {
            float s = b[j*4+k];
            r0 += s * a[k*4+0];
            r1 += s * a[k*4+1];
            r2 += s * a[k*4+2];
            r3 += s * a[k*4+3];
        }
        tmp[j*4+0]=r0; tmp[j*4+1]=r1; tmp[j*4+2]=r2; tmp[j*4+3]=r3;
    }
    memcpy(dst, tmp, sizeof(tmp));
#endif
}

static inline void mu_mat4_mulv(float* r, const float* m, const float* v)
{
#if defined(MU_RAW_SSE)
#if defined(MU_RAW_FMA)
#  define MU__FMA(a,b,c) _mm_fmadd_ps((a),(b),(c))
#else
#  define MU__FMA(a,b,c) _mm_add_ps(_mm_mul_ps((a),(b)),(c))
#endif
    __m128 x = _mm_loadu_ps(v);
    __m128 r0 = _mm_mul_ps(_mm_shuffle_ps(x,x,_MM_SHUFFLE(0,0,0,0)), _mm_loadu_ps(&m[0]));
    r0 = MU__FMA(_mm_shuffle_ps(x,x,_MM_SHUFFLE(1,1,1,1)), _mm_loadu_ps(&m[4]), r0);
    r0 = MU__FMA(_mm_shuffle_ps(x,x,_MM_SHUFFLE(2,2,2,2)), _mm_loadu_ps(&m[8]), r0);
    r0 = MU__FMA(_mm_shuffle_ps(x,x,_MM_SHUFFLE(3,3,3,3)), _mm_loadu_ps(&m[12]), r0);
    _mm_storeu_ps(r, r0);
#undef MU__FMA
#else
    float r0 = m[0]*v[0]+m[4]*v[1]+m[8]*v[2]+m[12]*v[3];
    float r1 = m[1]*v[0]+m[5]*v[1]+m[9]*v[2]+m[13]*v[3];
    float r2 = m[2]*v[0]+m[6]*v[1]+m[10]*v[2]+m[14]*v[3];
    float r3 = m[3]*v[0]+m[7]*v[1]+m[11]*v[2]+m[15]*v[3];
    r[0]=r0; r[1]=r1; r[2]=r2; r[3]=r3;
#endif
}

static inline void mu_mat4_transform_point(float* r, const float* m, const float* p)
{
#if defined(MU_RAW_SSE)
#if defined(MU_RAW_FMA)
#  define MU__FMA(a,b,c) _mm_fmadd_ps((a),(b),(c))
#else
#  define MU__FMA(a,b,c) _mm_add_ps(_mm_mul_ps((a),(b)),(c))
#endif
    __m128 x = _mm_set_ps(1.0f, p[2], p[1], p[0]);
    __m128 r0 = _mm_mul_ps(_mm_shuffle_ps(x,x,_MM_SHUFFLE(0,0,0,0)), _mm_loadu_ps(&m[0]));
    r0 = MU__FMA(_mm_shuffle_ps(x,x,_MM_SHUFFLE(1,1,1,1)), _mm_loadu_ps(&m[4]), r0);
    r0 = MU__FMA(_mm_shuffle_ps(x,x,_MM_SHUFFLE(2,2,2,2)), _mm_loadu_ps(&m[8]), r0);
    r0 = MU__FMA(_mm_shuffle_ps(x,x,_MM_SHUFFLE(3,3,3,3)), _mm_loadu_ps(&m[12]), r0);
    r[0] = _mm_cvtss_f32(r0);
    r[1] = _mm_cvtss_f32(_mm_shuffle_ps(r0,r0,_MM_SHUFFLE(1,1,1,1)));
    r[2] = _mm_cvtss_f32(_mm_movehl_ps(r0,r0));
#undef MU__FMA
#else
    r[0] = m[0]*p[0]+m[4]*p[1]+m[8]*p[2]+m[12];
    r[1] = m[1]*p[0]+m[5]*p[1]+m[9]*p[2]+m[13];
    r[2] = m[2]*p[0]+m[6]*p[1]+m[10]*p[2]+m[14];
#endif
}

static inline void mu_mat4_transform_dir(float* r, const float* m, const float* d)
{
#if defined(MU_RAW_SSE)
#if defined(MU_RAW_FMA)
#  define MU__FMA(a,b,c) _mm_fmadd_ps((a),(b),(c))
#else
#  define MU__FMA(a,b,c) _mm_add_ps(_mm_mul_ps((a),(b)),(c))
#endif
    __m128 x = _mm_set_ps(0.0f, d[2], d[1], d[0]);
    __m128 r0 = _mm_mul_ps(_mm_shuffle_ps(x,x,_MM_SHUFFLE(0,0,0,0)), _mm_loadu_ps(&m[0]));
    r0 = MU__FMA(_mm_shuffle_ps(x,x,_MM_SHUFFLE(1,1,1,1)), _mm_loadu_ps(&m[4]), r0);
    r0 = MU__FMA(_mm_shuffle_ps(x,x,_MM_SHUFFLE(2,2,2,2)), _mm_loadu_ps(&m[8]), r0);
    r[0] = _mm_cvtss_f32(r0);
    r[1] = _mm_cvtss_f32(_mm_shuffle_ps(r0,r0,_MM_SHUFFLE(1,1,1,1)));
    r[2] = _mm_cvtss_f32(_mm_movehl_ps(r0,r0));
#undef MU__FMA
#else
    r[0] = m[0]*d[0]+m[4]*d[1]+m[8]*d[2];
    r[1] = m[1]*d[0]+m[5]*d[1]+m[9]*d[2];
    r[2] = m[2]*d[0]+m[6]*d[1]+m[10]*d[2];
#endif
}

/* ---- hot path: matrix pre-loaded into registers ---- */

/* ---- affine multiply ---------------------------------------------------
 * B's fourth row is (0,0,0,1): the terms that would carry A's translation
 * into columns 0..2 are B[3][j] * A_col3 with B[3][j] == 0, so those three
 * adds disappear (9 FMA instead of 12). Column 3 is the transformed
 * translation and keeps its add. Result is bit-identical to mu_mat4_mul for an
 * affine B (the dropped terms are exact zeros). */
static inline void mu_mat4_mul_affine(float* dst, const float* a, const float* b)
{
#if defined(MU_RAW_SSE)
#if defined(MU_RAW_FMA)
#  define MU__FMA(a,b,c) _mm_fmadd_ps((a),(b),(c))
#else
#  define MU__FMA(a,b,c) _mm_add_ps(_mm_mul_ps((a),(b)),(c))
#endif
#  define MU__SX(v) _mm_shuffle_ps((v),(v),_MM_SHUFFLE(0,0,0,0))
#  define MU__SY(v) _mm_shuffle_ps((v),(v),_MM_SHUFFLE(1,1,1,1))
#  define MU__SZ(v) _mm_shuffle_ps((v),(v),_MM_SHUFFLE(2,2,2,2))
    __m128 r0 = _mm_loadu_ps(&b[0]);
    __m128 r1 = _mm_loadu_ps(&b[4]);
    __m128 r2 = _mm_loadu_ps(&b[8]);
    __m128 r3 = _mm_loadu_ps(&b[12]);
    __m128 l0 = _mm_loadu_ps(&a[0]);
    __m128 l1 = _mm_loadu_ps(&a[4]);
    __m128 l2 = _mm_loadu_ps(&a[8]);
    __m128 t  = _mm_loadu_ps(&a[12]);
    __m128 v0, v1, v2, v3;

    v0 = MU__FMA(MU__SY(r0), l1, _mm_mul_ps(MU__SX(r0), l0));
    v1 = MU__FMA(MU__SY(r1), l1, _mm_mul_ps(MU__SX(r1), l0));
    v2 = MU__FMA(MU__SY(r2), l1, _mm_mul_ps(MU__SX(r2), l0));

    v0 = MU__FMA(MU__SZ(r0), l2, v0);
    v1 = MU__FMA(MU__SZ(r1), l2, v1);
    v2 = MU__FMA(MU__SZ(r2), l2, v2);

    v3 = MU__FMA(MU__SZ(r3), l2,
                 MU__FMA(MU__SY(r3), l1, _mm_mul_ps(MU__SX(r3), l0)));
    v3 = _mm_add_ps(v3, t);

    _mm_storeu_ps(&dst[0], v0);
    _mm_storeu_ps(&dst[4], v1);
    _mm_storeu_ps(&dst[8], v2);
    _mm_storeu_ps(&dst[12], v3);
#  undef MU__SX
#  undef MU__SY
#  undef MU__SZ
#  undef MU__FMA
#else
    mu_mat4_mul(a, b, dst);
#endif
}

/* ---- 4-wide palette (lane == matrix) ---------------------------------- */
static inline void mu_mat4x4_pack(mu_mat4x4* out, const float* m, size_t stride_bytes)
{
#if defined(MU_RAW_AVX512)
    /* Four AoS matrices -> lane=matrix form is a 4x4 transpose at 128-bit
     * granularity: 4 loads + 8 vshuff32x4. _mm512_insertf32x4 costs 12
     * inserts, and that difference is the whole margin of the palette bench. */
    __m512 a0 = _mm512_loadu_ps((const float*)(const void*)((const char*)m));
    __m512 a1 = _mm512_loadu_ps((const float*)(const void*)((const char*)m + stride_bytes));
    __m512 a2 = _mm512_loadu_ps((const float*)(const void*)((const char*)m + 2 * stride_bytes));
    __m512 a3 = _mm512_loadu_ps((const float*)(const void*)((const char*)m + 3 * stride_bytes));
    __m512 t0 = _mm512_shuffle_f32x4(a0, a1, _MM_SHUFFLE(1, 0, 1, 0));
    __m512 t1 = _mm512_shuffle_f32x4(a0, a1, _MM_SHUFFLE(3, 2, 3, 2));
    __m512 t2 = _mm512_shuffle_f32x4(a2, a3, _MM_SHUFFLE(1, 0, 1, 0));
    __m512 t3 = _mm512_shuffle_f32x4(a2, a3, _MM_SHUFFLE(3, 2, 3, 2));

    out->col[0] = _mm512_shuffle_f32x4(t0, t2, _MM_SHUFFLE(2, 0, 2, 0));
    out->col[1] = _mm512_shuffle_f32x4(t0, t2, _MM_SHUFFLE(3, 1, 3, 1));
    out->col[2] = _mm512_shuffle_f32x4(t1, t3, _MM_SHUFFLE(2, 0, 2, 0));
    out->col[3] = _mm512_shuffle_f32x4(t1, t3, _MM_SHUFFLE(3, 1, 3, 1));
#else
    size_t k;
    for (k = 0; k < 4; ++k)
        memcpy(out->m[k], (const void*)((const char*)m + k * stride_bytes), sizeof(mu_mat4));
#endif
}

static inline void mu_mat4x4_unpack(float* m, size_t stride_bytes, const mu_mat4x4* p)
{
#if defined(MU_RAW_AVX512)
    /* the same lane transpose in reverse: it is its own inverse */
    __m512 t0 = _mm512_shuffle_f32x4(p->col[0], p->col[1], _MM_SHUFFLE(1, 0, 1, 0));
    __m512 t1 = _mm512_shuffle_f32x4(p->col[0], p->col[1], _MM_SHUFFLE(3, 2, 3, 2));
    __m512 t2 = _mm512_shuffle_f32x4(p->col[2], p->col[3], _MM_SHUFFLE(1, 0, 1, 0));
    __m512 t3 = _mm512_shuffle_f32x4(p->col[2], p->col[3], _MM_SHUFFLE(3, 2, 3, 2));

    _mm512_storeu_ps((float*)(void*)((char*)m),
                     _mm512_shuffle_f32x4(t0, t2, _MM_SHUFFLE(2, 0, 2, 0)));
    _mm512_storeu_ps((float*)(void*)((char*)m + stride_bytes),
                     _mm512_shuffle_f32x4(t0, t2, _MM_SHUFFLE(3, 1, 3, 1)));
    _mm512_storeu_ps((float*)(void*)((char*)m + 2 * stride_bytes),
                     _mm512_shuffle_f32x4(t1, t3, _MM_SHUFFLE(2, 0, 2, 0)));
    _mm512_storeu_ps((float*)(void*)((char*)m + 3 * stride_bytes),
                     _mm512_shuffle_f32x4(t1, t3, _MM_SHUFFLE(3, 1, 3, 1)));
#else
    size_t k;
    for (k = 0; k < 4; ++k)
        memcpy((void*)((char*)m + k * stride_bytes), p->m[k], sizeof(mu_mat4));
#endif
}

static inline void mu_mat4x4_mul(mu_mat4x4* dst, const mu_mat4x4* a, const mu_mat4x4* b)
{
#if defined(MU_RAW_AVX512)
    const __m512i k0 = _mm512_set_epi32(12,12,12,12, 8, 8, 8, 8, 4, 4, 4, 4, 0, 0, 0, 0);
    const __m512i k1 = _mm512_set_epi32(13,13,13,13, 9, 9, 9, 9, 5, 5, 5, 5, 1, 1, 1, 1);
    const __m512i k2 = _mm512_set_epi32(14,14,14,14,10,10,10,10, 6, 6, 6, 6, 2, 2, 2, 2);
    const __m512i k3 = _mm512_set_epi32(15,15,15,15,11,11,11,11, 7, 7, 7, 7, 3, 3, 3, 3);
    __m512 d0, d1, d2, d3;

    d0 = _mm512_mul_ps(a->col[0], _mm512_permutexvar_ps(k0, b->col[0]));
    d1 = _mm512_mul_ps(a->col[0], _mm512_permutexvar_ps(k0, b->col[1]));
    d2 = _mm512_mul_ps(a->col[0], _mm512_permutexvar_ps(k0, b->col[2]));
    d3 = _mm512_mul_ps(a->col[0], _mm512_permutexvar_ps(k0, b->col[3]));

    d0 = _mm512_fmadd_ps(a->col[1], _mm512_permutexvar_ps(k1, b->col[0]), d0);
    d1 = _mm512_fmadd_ps(a->col[1], _mm512_permutexvar_ps(k1, b->col[1]), d1);
    d2 = _mm512_fmadd_ps(a->col[1], _mm512_permutexvar_ps(k1, b->col[2]), d2);
    d3 = _mm512_fmadd_ps(a->col[1], _mm512_permutexvar_ps(k1, b->col[3]), d3);

    d0 = _mm512_fmadd_ps(a->col[2], _mm512_permutexvar_ps(k2, b->col[0]), d0);
    d1 = _mm512_fmadd_ps(a->col[2], _mm512_permutexvar_ps(k2, b->col[1]), d1);
    d2 = _mm512_fmadd_ps(a->col[2], _mm512_permutexvar_ps(k2, b->col[2]), d2);
    d3 = _mm512_fmadd_ps(a->col[2], _mm512_permutexvar_ps(k2, b->col[3]), d3);

    d0 = _mm512_fmadd_ps(a->col[3], _mm512_permutexvar_ps(k3, b->col[0]), d0);
    d1 = _mm512_fmadd_ps(a->col[3], _mm512_permutexvar_ps(k3, b->col[1]), d1);
    d2 = _mm512_fmadd_ps(a->col[3], _mm512_permutexvar_ps(k3, b->col[2]), d2);
    d3 = _mm512_fmadd_ps(a->col[3], _mm512_permutexvar_ps(k3, b->col[3]), d3);

    dst->col[0] = d0;
    dst->col[1] = d1;
    dst->col[2] = d2;
    dst->col[3] = d3;
#else
    size_t k;
    for (k = 0; k < 4; ++k)
        mu_mat4_mul(a->m[k], b->m[k], dst->m[k]);
#endif
}

/* N independent multiplies, four at a time where the machine can: one multiply
 * is latency-bound, four saturate the FMA pipes. */
static inline void mu_mat4_mul_batch(float* dst, size_t stride_d,
                                     const float* a, size_t stride_a,
                                     const float* b, size_t stride_b, size_t count)
{
    size_t i = 0;

#if defined(MU_RAW_AVX512)
    for (; i + 4 <= count; i += 4)
    {
        mu_mat4x4 pa, pb, pd;

        mu_mat4x4_pack(&pa, (const float*)(const void*)((const char*)a + i * stride_a), stride_a);
        mu_mat4x4_pack(&pb, (const float*)(const void*)((const char*)b + i * stride_b), stride_b);
        mu_mat4x4_mul(&pd, &pa, &pb);
        mu_mat4x4_unpack((float*)(void*)((char*)dst + i * stride_d), stride_d, &pd);
    }
#endif
    for (; i < count; ++i)
        mu_mat4_mul((const float*)(const void*)((const char*)a + i * stride_a),
                    (const float*)(const void*)((const char*)b + i * stride_b),
                    (float*)(void*)((char*)dst + i * stride_d));
}

static inline mu_mat4_hot mu_mat4_make_hot(const float* m)
{
    mu_mat4_hot h;
#if defined(MU_RAW_SSE)
    h.c0 = _mm_loadu_ps(&m[0]);
    h.c1 = _mm_loadu_ps(&m[4]);
    h.c2 = _mm_loadu_ps(&m[8]);
    h.c3 = _mm_loadu_ps(&m[12]);
#else
    mu_vec4_copy(h.c0, &m[0]);
    mu_vec4_copy(h.c1, &m[4]);
    mu_vec4_copy(h.c2, &m[8]);
    mu_vec4_copy(h.c3, &m[12]);
#endif
    return h;
}

static inline void mu_mat4_hot_mulv(float* r, const mu_mat4_hot* h, const float* v)
{
#if defined(MU_RAW_SSE)
#if defined(MU_RAW_FMA)
#  define MU__FMA(a,b,c) _mm_fmadd_ps((a),(b),(c))
#else
#  define MU__FMA(a,b,c) _mm_add_ps(_mm_mul_ps((a),(b)),(c))
#endif
    __m128 x = _mm_loadu_ps(v);
    __m128 r0 = _mm_mul_ps(_mm_shuffle_ps(x,x,_MM_SHUFFLE(0,0,0,0)), h->c0);
    r0 = MU__FMA(_mm_shuffle_ps(x,x,_MM_SHUFFLE(1,1,1,1)), h->c1, r0);
    r0 = MU__FMA(_mm_shuffle_ps(x,x,_MM_SHUFFLE(2,2,2,2)), h->c2, r0);
    r0 = MU__FMA(_mm_shuffle_ps(x,x,_MM_SHUFFLE(3,3,3,3)), h->c3, r0);
    _mm_storeu_ps(r, r0);
#undef MU__FMA
#else
    r[0] = h->c0[0]*v[0]+h->c1[0]*v[1]+h->c2[0]*v[2]+h->c3[0]*v[3];
    r[1] = h->c0[1]*v[0]+h->c1[1]*v[1]+h->c2[1]*v[2]+h->c3[1]*v[3];
    r[2] = h->c0[2]*v[0]+h->c1[2]*v[1]+h->c2[2]*v[2]+h->c3[2]*v[3];
    r[3] = h->c0[3]*v[0]+h->c1[3]*v[1]+h->c2[3]*v[2]+h->c3[3]*v[3];
#endif
}

static inline void mu_mat4_hot_point(float* r, const mu_mat4_hot* h, const float* p)
{
#if defined(MU_RAW_SSE)
    __m128 x = _mm_set_ps(1.0f, p[2], p[1], p[0]);
    __m128 r0 = _mm_mul_ps(_mm_shuffle_ps(x,x,_MM_SHUFFLE(0,0,0,0)), h->c0);
    r0 = _mm_add_ps(r0, _mm_mul_ps(_mm_shuffle_ps(x,x,_MM_SHUFFLE(1,1,1,1)), h->c1));
    r0 = _mm_add_ps(r0, _mm_mul_ps(_mm_shuffle_ps(x,x,_MM_SHUFFLE(2,2,2,2)), h->c2));
    r0 = _mm_add_ps(r0, h->c3);
    r[0] = _mm_cvtss_f32(r0);
    r[1] = _mm_cvtss_f32(_mm_shuffle_ps(r0,r0,_MM_SHUFFLE(1,1,1,1)));
    r[2] = _mm_cvtss_f32(_mm_movehl_ps(r0,r0));
#else
    r[0] = h->c0[0]*p[0]+h->c1[0]*p[1]+h->c2[0]*p[2]+h->c3[0];
    r[1] = h->c0[1]*p[0]+h->c1[1]*p[1]+h->c2[1]*p[2]+h->c3[1];
    r[2] = h->c0[2]*p[0]+h->c1[2]*p[1]+h->c2[2]*p[2]+h->c3[2];
#endif
}

/* ---- transpose, determinant ---- */

static inline void mu_mat4_transpose(const float* m, float* dst)
{
#if defined(MU_RAW_SSE)
    __m128 r0=_mm_loadu_ps(&m[0]), r1=_mm_loadu_ps(&m[4]);
    __m128 r2=_mm_loadu_ps(&m[8]), r3=_mm_loadu_ps(&m[12]);
    __m128 t0=_mm_unpacklo_ps(r0,r1), t1=_mm_unpackhi_ps(r0,r1);
    __m128 t2=_mm_unpacklo_ps(r2,r3), t3=_mm_unpackhi_ps(r2,r3);
    _mm_storeu_ps(&dst[0],  _mm_movelh_ps(t0,t2));
    _mm_storeu_ps(&dst[4],  _mm_movehl_ps(t2,t0));
    _mm_storeu_ps(&dst[8],  _mm_movelh_ps(t1,t3));
    _mm_storeu_ps(&dst[12], _mm_movehl_ps(t3,t1));
#else
    float m01=m[1], m02=m[2], m03=m[3], m12=m[6], m13=m[7], m23=m[11];
    dst[0]=m[0];  dst[5]=m[5];  dst[10]=m[10]; dst[15]=m[15];
    dst[1]=m[4];  dst[4]=m01;   dst[2]=m[8];   dst[8]=m02;
    dst[3]=m[12]; dst[12]=m03;  dst[6]=m[9];   dst[9]=m12;
    dst[7]=m[13]; dst[13]=m13;  dst[11]=m[14]; dst[14]=m23;
#endif
}

static inline float mu_mat4_determinant(const float* m)
{
    float a=m[0],b=m[1],c=m[2],d=m[3];
    float e=m[4],f=m[5],g=m[6],h=m[7];
    float i=m[8],j=m[9],k=m[10],l=m[11];
    float mm=m[12],n=m[13],o=m[14],p=m[15];
    float c1=k*p-l*o,  c2=c*h-d*g,  c3=i*p-l*mm, c4=a*h-d*e;
    float c5=j*p-l*n,  c6=b*h-d*f,  c7=i*n-j*mm, c8=a*f-b*e;
    float c9=j*o-k*n,  c10=b*g-c*f, c11=i*o-k*mm,c12=a*g-c*e;
    return c8*c1 + c4*c9 + c10*c3 + c2*c7 - c12*c5 - c6*c11;
}

/* ---- mat4 inverse (full cofactor, SSE-optimized) ---- */

/* 4x4 inverse by cofactor expansion.
 * Works for any invertible matrix. Column-major storage. */
static inline void mu_mat4_inverse(const float* m, float* dst)
{
    float a00=m[0],a01=m[1],a02=m[2],a03=m[3];
    float a10=m[4],a11=m[5],a12=m[6],a13=m[7];
    float a20=m[8],a21=m[9],a22=m[10],a23=m[11];
    float a30=m[12],a31=m[13],a32=m[14],a33=m[15];

    float b00 = a00*a11 - a01*a10, b01 = a00*a12 - a02*a10;
    float b02 = a00*a13 - a03*a10, b03 = a01*a12 - a02*a11;
    float b04 = a01*a13 - a03*a11, b05 = a02*a13 - a03*a12;
    float b06 = a20*a31 - a21*a30, b07 = a20*a32 - a22*a30;
    float b08 = a20*a33 - a23*a30, b09 = a21*a32 - a22*a31;
    float b10 = a21*a33 - a23*a31, b11 = a22*a33 - a23*a32;

    float det = b00*b11 - b01*b10 + b02*b09 + b03*b08 - b04*b07 + b05*b06;
    if (det == 0.0f) { mu_mat4_identity(dst); return; }
    float inv = 1.0f / det;

    dst[0]  = ( a11*b11 - a12*b10 + a13*b09) * inv;
    dst[1]  = (-a01*b11 + a02*b10 - a03*b09) * inv;
    dst[2]  = ( a31*b05 - a32*b04 + a33*b03) * inv;
    dst[3]  = (-a21*b05 + a22*b04 - a23*b03) * inv;
    dst[4]  = (-a10*b11 + a12*b08 - a13*b07) * inv;
    dst[5]  = ( a00*b11 - a02*b08 + a03*b07) * inv;
    dst[6]  = (-a30*b05 + a32*b02 - a33*b01) * inv;
    dst[7]  = ( a20*b05 - a22*b02 + a23*b01) * inv;
    dst[8]  = ( a10*b10 - a11*b08 + a13*b06) * inv;
    dst[9]  = (-a00*b10 + a01*b08 - a03*b06) * inv;
    dst[10] = ( a30*b04 - a31*b02 + a33*b00) * inv;
    dst[11] = (-a20*b04 + a21*b02 - a23*b00) * inv;
    dst[12] = (-a10*b09 + a11*b07 - a12*b06) * inv;
    dst[13] = ( a00*b09 - a01*b07 + a02*b06) * inv;
    dst[14] = (-a30*b03 + a31*b01 - a32*b00) * inv;
    dst[15] = ( a20*b03 - a21*b01 + a22*b00) * inv;
}

/* ---- rigid inverse (transpose + negate translation) ---- */

static inline void mu_inverse_rigid(const float* m, float* dst)
{
    float tx=m[12], ty=m[13], tz=m[14];
    float aa=m[0],bb=m[1],cc=m[2];
    float dd=m[4],ee=m[5],ff=m[6];
    float gg=m[8],hh=m[9],ii=m[10];

    dst[0]=aa; dst[1]=dd; dst[2]=gg; dst[3]=0.0f;
    dst[4]=bb; dst[5]=ee; dst[6]=hh; dst[7]=0.0f;
    dst[8]=cc; dst[9]=ff; dst[10]=ii; dst[11]=0.0f;
    dst[12]=-(aa*tx+bb*ty+cc*tz);
    dst[13]=-(dd*tx+ee*ty+ff*tz);
    dst[14]=-(gg*tx+hh*ty+ii*tz);
    dst[15]=1.0f;
}

/* ---- affine inverse (transpose + scale fixup) ---- */

static inline void mu_inverse_affine(const float* m, float* dst)
{
    float a=m[0],b=m[1],c=m[2];
    float d=m[4],e=m[5],f=m[6];
    float g=m[8],h=m[9],i=m[10];
    float tx=-m[12], ty=-m[13], tz=-m[14];

    float ia = 1.0f/(a*a+b*b+c*c);
    float ib = 1.0f/(d*d+e*e+f*f);
    float ic = 1.0f/(g*g+h*h+i*i);

    dst[0]=a*ia; dst[1]=d*ib; dst[2]=g*ic; dst[3]=0.0f;
    dst[4]=b*ia; dst[5]=e*ib; dst[6]=h*ic; dst[7]=0.0f;
    dst[8]=c*ia; dst[9]=f*ib; dst[10]=i*ic; dst[11]=0.0f;
    dst[12]=a*ia*tx + b*ia*ty + c*ia*tz;
    dst[13]=d*ib*tx + e*ib*ty + f*ib*tz;
    dst[14]=g*ic*tx + h*ic*ty + i*ic*tz;
    dst[15]=1.0f;
}

/* ====================================================================== *
 * MAT4 NORMAL (cofactor, from mat4)                                      *
 * ====================================================================== */

static inline void mu_mat4_normal(float* r, const float* m, const float* n)
{
    float c0[3]={m[0],m[1],m[2]};
    float c1[3]={m[4],m[5],m[6]};
    float c2[3]={m[8],m[9],m[10]};
    float r0[3], r1[3], r2[3];
    mu_vec3_cross(r0, c1, c2);
    mu_vec3_cross(r1, c2, c0);
    mu_vec3_cross(r2, c0, c1);
    r[0] = r0[0]*n[0]+r1[0]*n[1]+r2[0]*n[2];
    r[1] = r0[1]*n[0]+r1[1]*n[1]+r2[1]*n[2];
    r[2] = r0[2]*n[0]+r1[2]*n[1]+r2[2]*n[2];
}

/* ====================================================================== *
 * FRUSTUM                                                                *
 * ====================================================================== */

static inline void mu_frustum_from_view_proj(mu_frustum* f, const float* m)
{
    /* Extract rows from column-major matrix */
    float r0[4] = {m[0],m[4],m[8],m[12]};
    float r1[4] = {m[1],m[5],m[9],m[13]};
    float r2[4] = {m[2],m[6],m[10],m[14]};
    float r3[4] = {m[3],m[7],m[11],m[15]};
    int i;

    mu_vec4_add(f->p[0], r3, r0);  /* left */
    mu_vec4_sub(f->p[1], r3, r0);  /* right */
    mu_vec4_add(f->p[2], r3, r1);  /* bottom */
    mu_vec4_sub(f->p[3], r3, r1);  /* top */
    mu_vec4_add(f->p[4], r3, r2);  /* near */
    mu_vec4_sub(f->p[5], r3, r2);  /* far */

    for (i = 0; i < 6; i++) {
        float len2 = f->p[i][0]*f->p[i][0]+f->p[i][1]*f->p[i][1]+f->p[i][2]*f->p[i][2];
        if (len2 > 1e-30f) {
            float inv = mu_rsqrt_f32(len2);
            mu_vec4_scale(f->p[i], f->p[i], inv);
        }
    }
}

static inline int mu_frustum_test_sphere(const mu_frustum* f, const float* center, float radius)
{
    int i;
    for (i = 0; i < 6; i++) {
        float d = f->p[i][0]*center[0]+f->p[i][1]*center[1]+f->p[i][2]*center[2]+f->p[i][3];
        if (d < -radius) return 0;
    }
    return 1;
}

/* ====================================================================== *
 * SoA BATCH KERNELS                                                      *
 * ====================================================================== */

static inline void mu_xform_points3_soa(const float* m,
    const float* xin, const float* yin, const float* zin,
    float* xout, float* yout, float* zout, size_t n)
{
    size_t i;
#if defined(MU_RAW_AVX512)
    {
        const __m512 m00=_mm512_set1_ps(m[0]),m01=_mm512_set1_ps(m[4]),m02=_mm512_set1_ps(m[8]),m03=_mm512_set1_ps(m[12]);
        const __m512 m10=_mm512_set1_ps(m[1]),m11=_mm512_set1_ps(m[5]),m12=_mm512_set1_ps(m[9]),m13=_mm512_set1_ps(m[13]);
        const __m512 m20=_mm512_set1_ps(m[2]),m21=_mm512_set1_ps(m[6]),m22=_mm512_set1_ps(m[10]),m23=_mm512_set1_ps(m[14]);
        for (i=0;i+16<=n;i+=16) {
            __m512 x=_mm512_loadu_ps(xin+i), y=_mm512_loadu_ps(yin+i), z=_mm512_loadu_ps(zin+i);
            _mm512_storeu_ps(xout+i, _mm512_fmadd_ps(m02,z,_mm512_fmadd_ps(m01,y,_mm512_fmadd_ps(m00,x,m03))));
            _mm512_storeu_ps(yout+i, _mm512_fmadd_ps(m12,z,_mm512_fmadd_ps(m11,y,_mm512_fmadd_ps(m10,x,m13))));
            _mm512_storeu_ps(zout+i, _mm512_fmadd_ps(m22,z,_mm512_fmadd_ps(m21,y,_mm512_fmadd_ps(m20,x,m23))));
        }
        for (;i<n;++i) {
            xout[i]=m[0]*xin[i]+m[4]*yin[i]+m[8]*zin[i]+m[12];
            yout[i]=m[1]*xin[i]+m[5]*yin[i]+m[9]*zin[i]+m[13];
            zout[i]=m[2]*xin[i]+m[6]*yin[i]+m[10]*zin[i]+m[14];
        }
        return;
    }
#elif defined(MU_RAW_AVX2)
    {
        const __m256 m00=_mm256_set1_ps(m[0]),m01=_mm256_set1_ps(m[4]),m02=_mm256_set1_ps(m[8]),m03=_mm256_set1_ps(m[12]);
        const __m256 m10=_mm256_set1_ps(m[1]),m11=_mm256_set1_ps(m[5]),m12=_mm256_set1_ps(m[9]),m13=_mm256_set1_ps(m[13]);
        const __m256 m20=_mm256_set1_ps(m[2]),m21=_mm256_set1_ps(m[6]),m22=_mm256_set1_ps(m[10]),m23=_mm256_set1_ps(m[14]);
        for (i=0;i+8<=n;i+=8) {
            __m256 x=_mm256_loadu_ps(xin+i), y=_mm256_loadu_ps(yin+i), z=_mm256_loadu_ps(zin+i);
            _mm256_storeu_ps(xout+i, _mm256_fmadd_ps(m02,z,_mm256_fmadd_ps(m01,y,_mm256_fmadd_ps(m00,x,m03))));
            _mm256_storeu_ps(yout+i, _mm256_fmadd_ps(m12,z,_mm256_fmadd_ps(m11,y,_mm256_fmadd_ps(m10,x,m13))));
            _mm256_storeu_ps(zout+i, _mm256_fmadd_ps(m22,z,_mm256_fmadd_ps(m21,y,_mm256_fmadd_ps(m20,x,m23))));
        }
        for (;i<n;++i) {
            xout[i]=m[0]*xin[i]+m[4]*yin[i]+m[8]*zin[i]+m[12];
            yout[i]=m[1]*xin[i]+m[5]*yin[i]+m[9]*zin[i]+m[13];
            zout[i]=m[2]*xin[i]+m[6]*yin[i]+m[10]*zin[i]+m[14];
        }
        return;
    }
#else
    for (i=0;i<n;++i) {
        xout[i]=m[0]*xin[i]+m[4]*yin[i]+m[8]*zin[i]+m[12];
        yout[i]=m[1]*xin[i]+m[5]*yin[i]+m[9]*zin[i]+m[13];
        zout[i]=m[2]*xin[i]+m[6]*yin[i]+m[10]*zin[i]+m[14];
    }
#endif
}

static inline void mu_xform_normals3_soa(const float* nm,
    const float* xin, const float* yin, const float* zin,
    float* xout, float* yout, float* zout, size_t n)
{
    size_t i;
    for (i=0;i<n;++i) {
        xout[i]=nm[0]*xin[i]+nm[3]*yin[i]+nm[6]*zin[i];
        yout[i]=nm[1]*xin[i]+nm[4]*yin[i]+nm[7]*zin[i];
        zout[i]=nm[2]*xin[i]+nm[5]*yin[i]+nm[8]*zin[i];
    }
}

static inline void mu_normalize3_soa(
    const float* xin, const float* yin, const float* zin,
    float* xout, float* yout, float* zout, size_t n)
{
    size_t i;
    for (i=0;i<n;++i) {
        float len2 = xin[i]*xin[i]+yin[i]*yin[i]+zin[i]*zin[i];
        if (!(len2 > 1e-30f)) { xout[i]=yout[i]=zout[i]=0.0f; continue; }
        float inv = mu_rsqrt_f32(len2);
        xout[i]=xin[i]*inv; yout[i]=yin[i]*inv; zout[i]=zin[i]*inv;
    }
}

static inline void mu_quat_rotate_vec3_soa(const float* q,
    const float* xin, const float* yin, const float* zin,
    float* xout, float* yout, float* zout, size_t n)
{
    float ux=q[0], uy=q[1], uz=q[2];
    float w2=2.0f*q[3];
    float u2x=2.0f*ux, u2y=2.0f*uy, u2z=2.0f*uz;
    size_t i;
    for (i=0;i<n;++i) {
        float cx = uy*zin[i] - uz*yin[i];
        float cy = uz*xin[i] - ux*zin[i];
        float cz = ux*yin[i] - uy*xin[i];
        float X = xin[i] + w2*cx;
        float Y = yin[i] + w2*cy;
        float Z = zin[i] + w2*cz;
        xout[i] = X + (u2y*cz - u2z*cy);
        yout[i] = Y + (u2z*cx - u2x*cz);
        zout[i] = Z + (u2x*cy - u2y*cx);
    }
}

static inline size_t mu_frustum_cull_spheres_compact(const mu_frustum* f,
    const float* cx, const float* cy, const float* cz, float radius,
    uint32_t* out, size_t n)
{
    size_t i, count=0;
    for (i=0;i<n;++i) {
        float center[3] = {cx[i], cy[i], cz[i]};
        if (mu_frustum_test_sphere(f, center, radius))
            out[count++] = (uint32_t)i;
    }
    return count;
}

static inline float mu_smin_f(float a, float b, float k)
{
    if (k <= 0.0f) return a < b ? a : b;
    float h = 0.5f + 0.5f * (b - a) / k;
    h = h < 0.0f ? 0.0f : (h > 1.0f ? 1.0f : h);
    return b + (a - b) * h - k * h * (1.0f - h);
}

static inline float mu_smax_f(float a, float b, float k)
{
    return -mu_smin_f(-a, -b, k);
}

static inline float mu_sdf_ssub(float a, float b, float k)
{
    return mu_smax_f(a, -b, k);
}

static inline float mu_sdf_round(float d, float r)
{
    return d - r;
}

static inline float mu_sdf_onion(float d, float thickness)
{
    return fabsf(d) - thickness;
}

static inline float mu_sdf2_circle(float px, float py, float cx, float cy, float r)
{
    float dx = px - cx, dy = py - cy;
    return sqrtf(dx * dx + dy * dy) - r;
}

static inline float mu_sdf2_box(float px, float py, float cx, float cy, float hx, float hy)
{
    float dx = fabsf(px - cx) - hx;
    float dy = fabsf(py - cy) - hy;
    float ox = dx > 0.0f ? dx : 0.0f;
    float oy = dy > 0.0f ? dy : 0.0f;
    float in_d = dx > dy ? dx : dy;
    return sqrtf(ox * ox + oy * oy) + (in_d < 0.0f ? in_d : 0.0f);
}

static inline float mu_sdf2_round_box(float px, float py, float cx, float cy, float hx, float hy, float r)
{
    return mu_sdf2_box(px, py, cx, cy, hx - r, hy - r) - r;
}

static inline float mu_sdf2_segment(float px, float py, float ax, float ay, float bx, float by, float r)
{
    float pax = px - ax, pay = py - ay;
    float bax = bx - ax, bay = by - ay;
    float denom = bax * bax + bay * bay;
    float h = denom > 1e-12f ? (pax * bax + pay * bay) / denom : 0.0f;
    h = h < 0.0f ? 0.0f : (h > 1.0f ? 1.0f : h);
    float dx = pax - bax * h, dy = pay - bay * h;
    return sqrtf(dx * dx + dy * dy) - r;
}

/* ---- 2D SDF boolean / chamfer / domain operators ---- */

static inline float mu_sdf2_union(float a, float b)     { return a < b ? a : b; }
static inline float mu_sdf2_intersect(float a, float b) { return a > b ? a : b; }
static inline float mu_sdf2_subtract(float a, float b)  { return a > -b ? a : -b; }
static inline float mu_sdf2_annular(float d, float r)   { return fabsf(d) - r; }

static inline float mu_sdf2_smin_exp(float a, float b, float k)
{
    if (k <= 0.0f) return a < b ? a : b;
    float r = exp2f(-a / k) + exp2f(-b / k);
    return -k * log2f(r > 1e-30f ? r : 1e-30f);
}

static inline float mu_sdf2_chamfer_union(float a, float b, float r)
{
    float m = a < b ? a : b;
    float c = (a - r + b) * 0.70710678f;
    return m < c ? m : c;
}

static inline float mu_sdf2_chamfer_intersect(float a, float b, float r)
{
    float m = a > b ? a : b;
    float c = (a + r + b) * 0.70710678f;
    return m > c ? m : c;
}

static inline float mu_sdf2_chamfer_sub(float a, float b, float r)
{
    return mu_sdf2_chamfer_intersect(a, -b, r);
}

static inline float mu_sdf2_groove(float a, float b, float ra, float rb)
{
    float g = fabsf(b) - rb;
    float c = (a + ra) > g ? (a + ra) : g;
    return a > -c ? a : -c;
}

static inline float mu_sdf2_tongue(float a, float b, float ra, float rb)
{
    float t = (a - ra) < (fabsf(b) - rb) ? (a - ra) : (fabsf(b) - rb);
    return a < t ? a : t;
}

static inline void mu_sdf2_rotate(float px, float py, float angle, float *out_x, float *out_y)
{
    float c = cosf(angle), s = sinf(angle);
    *out_x =  c * px + s * py;
    *out_y = -s * px + c * py;
}

static inline float mu_sdf2_repeat(float p, float period)
{
    return p - period * roundf(p / period);
}

static inline float mu_sdf2_repeat_lim(float p, float period, float lim_min, float lim_max)
{
    float id = roundf(p / period);
    id = id < lim_min ? lim_min : (id > lim_max ? lim_max : id);
    return p - period * id;
}

static inline void mu_sdf2_elongate(float px, float py, float hx, float hy, float *out_x, float *out_y)
{
    float qx = fabsf(px) - hx, qy = fabsf(py) - hy;
    *out_x = qx > 0.0f ? (px >= 0.0f ? qx : -qx) : 0.0f;
    *out_y = qy > 0.0f ? (py >= 0.0f ? qy : -qy) : 0.0f;
}

/* ---- 2D SDF primitives ---- */

static inline float mu_sdf2_plane(float px, float py, float nx, float ny, float d)
{
    return px * nx + py * ny + d;
}

static inline float mu_sdf2_ring(float px, float py, float cx, float cy, float r, float thickness)
{
    return fabsf(mu_sdf2_circle(px, py, cx, cy, r)) - thickness;
}

static inline float mu_sdf2_oriented_box(float px, float py, float ax, float ay, float bx, float by, float half_width)
{
    float dx = bx - ax, dy = by - ay;
    float l = sqrtf(dx * dx + dy * dy);
    if (l <= 1e-8f) return mu_sdf2_box(px, py, ax, ay, half_width, half_width);
    float ux = dx / l, uy = dy / l;
    float mx = px - (ax + bx) * 0.5f, my = py - (ay + by) * 0.5f;
    float qx = fabsf( mx * ux + my * uy) - l * 0.5f;
    float qy = fabsf(-mx * uy + my * ux) - half_width;
    float ox = qx > 0.0f ? qx : 0.0f, oy = qy > 0.0f ? qy : 0.0f;
    float in_d = qx > qy ? qx : qy;
    return sqrtf(ox * ox + oy * oy) + (in_d < 0.0f ? in_d : 0.0f);
}

static inline float mu_sdf2_rhombus(float px, float py, float cx, float cy, float hx, float hy)
{
    px = fabsf(px - cx);
    py = fabsf(py - cy);
    float bdot = hx * hx + hy * hy;
    float h = bdot > 1e-12f ? ((hx - 2.0f * px) * hx - (hy - 2.0f * py) * hy) / bdot : 0.0f;
    h = h < -1.0f ? -1.0f : (h > 1.0f ? 1.0f : h);
    float qx = px - 0.5f * hx * (1.0f - h);
    float qy = py - 0.5f * hy * (1.0f + h);
    float s = (px * hy + py * hx - hx * hy) >= 0.0f ? 1.0f : -1.0f;
    return sqrtf(qx * qx + qy * qy) * s;
}

static inline float mu_sdf2_trapezoid(float px, float py, float r1, float r2, float he)
{
    float k1x = r2, k1y = he;
    float k2x = r2 - r1, k2y = 2.0f * he;
    px = fabsf(px);
    float cax = px - (px < (py < 0.0f ? r1 : r2) ? px : (py < 0.0f ? r1 : r2));
    float cay = fabsf(py) - he;
    float k2_len2 = k2x * k2x + k2y * k2y;
    float t = k2_len2 > 1e-12f ? ((k1x - px) * k2x + (k1y - py) * k2y) / k2_len2 : 0.0f;
    t = t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t);
    float cbx = px - k1x + k2x * t;
    float cby = py - k1y + k2y * t;
    float s = (cbx < 0.0f && cay < 0.0f) ? -1.0f : 1.0f;
    float da = cax * cax + cay * cay;
    float db = cbx * cbx + cby * cby;
    return s * sqrtf(da < db ? da : db);
}

static inline float mu_sdf2_parallelogram(float px, float py, float wi, float he, float sk)
{
    float ex = sk, ey = he;
    if (py < 0.0f) { px = -px; py = -py; }
    float wx = px - ex, wy = py - ey;
    wx -= (wx < -wi ? -wi : (wx > wi ? wi : wx));
    float dx = wx, dy = wy;
    float d0 = dx * dx + dy * dy;
    float d1 = -wy;
    float s = px * ey - py * ex;
    if (s < 0.0f) { px = -px; py = -py; }
    float vx = px - wi, vy = py;
    float e_len2 = ex * ex + ey * ey;
    float t = e_len2 > 1e-12f ? (vx * ex + vy * ey) / e_len2 : 0.0f;
    t = t < -1.0f ? -1.0f : (t > 1.0f ? 1.0f : t);
    vx -= ex * t;
    vy -= ey * t;
    float d2 = vx * vx + vy * vy;
    float d_min = d0 < d2 ? d0 : d2;
    float sgn = -1.0f;
    if (d_min < d1 * d1) { sgn = (s > 0.0f ? 1.0f : -1.0f); }
    else if (d1 > 0.0f) { sgn = 1.0f; d_min = d1 * d1; }
    return sqrtf(d_min) * (s > 0.0f || d1 > 0.0f ? sgn : -1.0f);
}

static inline float mu_sdf2_triangle_eq(float px, float py, float r)
{
    const float k = 1.73205080757f;
    px = fabsf(px) - r;
    py = py + r / k;
    if (px + k * py > 0.0f) {
        float nx = (px - k * py) * 0.5f;
        float ny = (-k * px - py) * 0.5f;
        px = nx;
        py = ny;
    }
    px -= (px < -2.0f * r ? -2.0f * r : (px > 0.0f ? 0.0f : px));
    return -sqrtf(px * px + py * py) * (py >= 0.0f ? 1.0f : -1.0f);
}

static inline float mu_sdf2_triangle_iso(float px, float py, float qx, float qy)
{
    px = fabsf(px);
    float q_len2 = qx * qx + qy * qy;
    float t1 = q_len2 > 1e-12f ? (px * qx + py * qy) / q_len2 : 0.0f;
    t1 = t1 < 0.0f ? 0.0f : (t1 > 1.0f ? 1.0f : t1);
    float ax = px - qx * t1, ay = py - qy * t1;
    float t2 = qx > 1e-12f ? px / qx : 0.0f;
    t2 = t2 < 0.0f ? 0.0f : (t2 > 1.0f ? 1.0f : t2);
    float bx = px - qx * t2, by = py - qy;
    float da = ax * ax + ay * ay;
    float db = bx * bx + by * by;
    float s = qy >= 0.0f ? 1.0f : -1.0f;
    float dx = px * qy - py * qx;
    float dy = s * (py - qy);
    float d = da < db ? da : db;
    float k = (dx * s > 0.0f ? dx * s : 0.0f);
    (void)k;
    return -sqrtf(d) * ((s * (px * qy - py * qx) < 0.0f && dy < 0.0f) ? 1.0f : -1.0f);
}

static inline float mu_sdf2_triangle(float px, float py, float ax, float ay, float bx, float by, float cx, float cy)
{
    float e0x = bx - ax, e0y = by - ay;
    float e1x = cx - bx, e1y = cy - by;
    float e2x = ax - cx, e2y = ay - cy;
    float v0x = px - ax, v0y = py - ay;
    float v1x = px - bx, v1y = py - by;
    float v2x = px - cx, v2y = py - cy;
    float t0 = (v0x * e0x + v0y * e0y) / (e0x * e0x + e0y * e0y + 1e-12f);
    float t1 = (v1x * e1x + v1y * e1y) / (e1x * e1x + e1y * e1y + 1e-12f);
    float t2 = (v2x * e2x + v2y * e2y) / (e2x * e2x + e2y * e2y + 1e-12f);
    t0 = t0 < 0.0f ? 0.0f : (t0 > 1.0f ? 1.0f : t0);
    t1 = t1 < 0.0f ? 0.0f : (t1 > 1.0f ? 1.0f : t1);
    t2 = t2 < 0.0f ? 0.0f : (t2 > 1.0f ? 1.0f : t2);
    float pq0x = v0x - e0x * t0, pq0y = v0y - e0y * t0;
    float pq1x = v1x - e1x * t1, pq1y = v1y - e1y * t1;
    float pq2x = v2x - e2x * t2, pq2y = v2y - e2y * t2;
    float d0 = pq0x * pq0x + pq0y * pq0y;
    float d1 = pq1x * pq1x + pq1y * pq1y;
    float d2 = pq2x * pq2x + pq2y * pq2y;
    float s = (e0x * e2y - e0y * e2x) >= 0.0f ? 1.0f : -1.0f;
    float s0 = s * (v0x * e0y - v0y * e0x);
    float s1 = s * (v1x * e1y - v1y * e1x);
    float s2 = s * (v2x * e2y - v2y * e2x);
    float d = d0 < d1 ? d0 : d1;
    d = d < d2 ? d : d2;
    float sm = s0 < s1 ? s0 : s1;
    sm = sm < s2 ? sm : s2;
    return -sqrtf(d) * (sm >= 0.0f ? 1.0f : -1.0f);
}

static inline float mu_sdf2_uneven_capsule(float px, float py, float r1, float r2, float h)
{
    px = fabsf(px);
    float b = (r1 - r2) / h;
    float a = sqrtf(1.0f - b * b > 0.0f ? 1.0f - b * b : 0.0f);
    float k = -px * b + py * a;
    if (k < 0.0f) return sqrtf(px * px + py * py) - r1;
    if (k > a * h) return sqrtf(px * px + (py - h) * (py - h)) - r2;
    return px * a + py * b - r1;
}

static inline float mu_sdf2_regular_ngon(float px, float py, float r, int n)
{
    float an = 3.14159265359f / (float)n;
    float acs_x = cosf(an), acs_y = sinf(an);
    float bn = fmodf(atan2f(px, py) + 6.28318530718f, 2.0f * an) - an;
    float len = sqrtf(px * px + py * py);
    float rx = len * cosf(bn) - r * acs_x;
    float ry = len * fabsf(sinf(bn));
    ry -= (ry < r * acs_y ? ry : r * acs_y);
    return sqrtf(rx * rx + ry * ry) * (rx >= 0.0f ? 1.0f : -1.0f);
}

static inline float mu_sdf2_star(float px, float py, float r, int n, float m)
{
    float an = 3.14159265359f / (float)n;
    float en = 3.14159265359f / m;
    float acs_x = cosf(an), acs_y = sinf(an);
    float ecs_x = cosf(en), ecs_y = sinf(en);
    float bn = fmodf(atan2f(px, py) + 6.28318530718f, 2.0f * an) - an;
    float len = sqrtf(px * px + py * py);
    float qx = len * cosf(bn) - r * acs_x;
    float qy = len * fabsf(sinf(bn)) - r * acs_y;
    float d = qx * (-ecs_y) + qy * ecs_x;
    float clamp_d = -(qx * ecs_x + qy * ecs_y);
    float t = clamp_d < 0.0f ? 0.0f : (clamp_d > r * acs_y / ecs_y ? r * acs_y / ecs_y : clamp_d);
    qx += ecs_x * t;
    qy += ecs_y * t;
    return sqrtf(qx * qx + qy * qy) * (d >= 0.0f ? 1.0f : -1.0f);
}

static inline float mu_sdf2_pie(float px, float py, float sin_a, float cos_a, float r)
{
    px = fabsf(px);
    float l = sqrtf(px * px + py * py) - r;
    float dot = px * sin_a + py * cos_a;
    float cl = dot < 0.0f ? 0.0f : (dot > r ? r : dot);
    float mx = px - sin_a * cl, my = py - cos_a * cl;
    float m = sqrtf(mx * mx + my * my);
    float s = (px * cos_a - py * sin_a) >= 0.0f ? 1.0f : -1.0f;
    return l > m * s ? l : m * s;
}

static inline float mu_sdf2_arc(float px, float py, float sca_x, float sca_y, float scb_x, float scb_y, float ra, float rb)
{
    float rx = sca_x * px + sca_y * py;
    float ry = -sca_y * px + sca_x * py;
    rx = fabsf(rx);
    if (scb_y * rx > scb_x * ry)
        return sqrtf((rx - scb_x * ra) * (rx - scb_x * ra) + (ry - scb_y * ra) * (ry - scb_y * ra)) - rb;
    return fabsf(sqrtf(rx * rx + ry * ry) - ra) - rb;
}

static inline float mu_sdf2_moon(float px, float py, float d, float ra, float rb)
{
    py = fabsf(py);
    float a = (ra * ra - rb * rb + d * d) / (2.0f * d);
    float b = sqrtf(ra * ra - a * a > 0.0f ? ra * ra - a * a : 0.0f);
    if (d * (px * b - py * a) > d * d * (b - py > 0.0f ? b - py : 0.0f))
        return sqrtf((px - a) * (px - a) + (py - b) * (py - b));
    float d0 = sqrtf(px * px + py * py) - ra;
    float d1 = -(sqrtf((px - d) * (px - d) + py * py) - rb);
    return d0 > d1 ? d0 : d1;
}

static inline float mu_sdf2_ellipse(float px, float py, float rx, float ry)
{
    px = fabsf(px); py = fabsf(py);
    if (px > py) { float tp = px; px = py; py = tp; float tr = rx; rx = ry; ry = tr; }
    float l = ry * ry - rx * rx;
    if (fabsf(l) < 1e-12f) return sqrtf(px * px + py * py) - rx;
    float m = rx * px / l, m2 = m * m;
    float n = ry * py / l, n2 = n * n;
    float c = (m2 + n2 - 1.0f) / 3.0f, c3 = c * c * c;
    float q = c3 + m2 * n2 * 2.0f;
    float d = c3 + m2 * n2;
    float g = m + m * n2;
    float co;
    if (d < 0.0f) {
        float h = acosf(q / c3 < -1.0f ? -1.0f : (q / c3 > 1.0f ? 1.0f : q / c3)) / 3.0f;
        float s = cosf(h), t = sinf(h) * 1.73205080757f;
        float r_x = sqrtf(-c * (s + t + 2.0f) + m2 > 0.0f ? -c * (s + t + 2.0f) + m2 : 0.0f);
        float r_y = sqrtf(-c * (s - t + 2.0f) + m2 > 0.0f ? -c * (s - t + 2.0f) + m2 : 0.0f);
        co = (r_y + (l > 0.0f ? r_x : -r_x) + fabsf(g) / (r_x * r_y) - m) * 0.5f;
    } else {
        float h = 2.0f * m * n * sqrtf(d);
        float s = cbrtf(q + h);
        float u = cbrtf(q - h);
        float r_x = -s - u - c * 4.0f + 2.0f * m2;
        float r_y = (s - u) * 1.73205080757f;
        float rm = sqrtf(r_x * r_x + r_y * r_y);
        co = (r_y / sqrtf(rm - r_x) + 2.0f * g / rm - m) * 0.5f;
    }
    float r_cx = rx * co, r_cy = ry * sqrtf(1.0f - co * co > 0.0f ? 1.0f - co * co : 0.0f);
    return sqrtf((r_cx - px) * (r_cx - px) + (r_cy - py) * (r_cy - py)) * ((py - r_cy) >= 0.0f ? 1.0f : -1.0f);
}

static inline float mu_sdf2_cross(float px, float py, float bx, float by, float r)
{
    px = fabsf(px); py = fabsf(py);
    if (py > px) { float t = px; px = py; py = t; }
    float qx = px - bx, qy = py - by;
    float k = qx > qy ? qx : qy;
    float wx = k > 0.0f ? qx : (by - px);
    float wy = k > 0.0f ? qy : (-k);
    float ox = wx > 0.0f ? wx : 0.0f, oy = wy > 0.0f ? wy : 0.0f;
    float in_d = wx > wy ? wx : wy;
    float d = sqrtf(ox * ox + oy * oy) + (in_d < 0.0f ? in_d : 0.0f);
    return (k > 0.0f ? d : -d) + r;
}

static inline float mu_sdf2_vesica(float px, float py, float r, float d)
{
    px = fabsf(px); py = fabsf(py);
    float b = sqrtf(r * r - d * d > 0.0f ? r * r - d * d : 0.0f);
    if ((py - b) * d > px * b)
        return sqrtf(px * px + (py - b) * (py - b));
    return sqrtf((px + d) * (px + d) + py * py) - r;
}

static inline float mu_sdf2_polygon(float px, float py, const float *vx, const float *vy, int n)
{
    float d = (px - vx[0]) * (px - vx[0]) + (py - vy[0]) * (py - vy[0]);
    float s = 1.0f;
    for (int i = 0, j = n - 1; i < n; j = i, i++) {
        float ex = vx[j] - vx[i], ey = vy[j] - vy[i];
        float wx = px - vx[i], wy = py - vy[i];
        float denom = ex * ex + ey * ey;
        float t = denom > 1e-12f ? (wx * ex + wy * ey) / denom : 0.0f;
        t = t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t);
        float bx = wx - ex * t, by = wy - ey * t;
        float bd = bx * bx + by * by;
        if (bd < d) d = bd;
        int c0 = py >= vy[i];
        int c1 = py <  vy[j];
        int c2 = ex * wy > ey * wx;
        if ((c0 && c1 && c2) || (!c0 && !c1 && !c2)) s = -s;
    }
    return s * sqrtf(d);
}

/* ---- 2D SDF queries ---- */

typedef float (*mu_sdf2_fn)(float x, float y, void *user);

static inline void mu_sdf2_grad(mu_sdf2_fn fn, void *user, float x, float y, float eps,
                                float *out_gx, float *out_gy)
{
    float gx = fn(x + eps, y, user) - fn(x - eps, y, user);
    float gy = fn(x, y + eps, user) - fn(x, y - eps, user);
    float len = sqrtf(gx * gx + gy * gy);
    if (len > 1e-12f) { *out_gx = gx / len; *out_gy = gy / len; }
    else { *out_gx = 0.0f; *out_gy = 0.0f; }
}

static inline float mu_sdf2_aa(float d, float px_width)
{
    float w = px_width > 1e-6f ? px_width : 1e-6f;
    float t = 0.5f - d / w;
    t = t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t);
    return t * t * (3.0f - 2.0f * t);
}

#ifdef __cplusplus
}
#endif

#endif /* MU_MATH_H */
