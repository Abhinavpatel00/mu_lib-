#pragma once
#ifndef MU_FAST_MATH_H
#define MU_FAST_MATH_H

/* Explicitly approximate alternatives to common libm calls. These do NOT
 * replace standard functions globally: each routine has a narrower input
 * contract and documented error. Keep libm for exceptional values, wide-angle
 * reduction, numerical algorithms, and any path whose error budget is unknown.
 */
#include <float.h>
#include <math.h>
#include <stdint.h>
#include <string.h>
#include "mu_common.h"
#if defined(__SSE__)
#  include <xmmintrin.h>
#endif
MU_BEGIN_EXTERN_C

#define MU_FAST_MATH_PI       3.14159265358979323846f
#define MU_FAST_MATH_HALF_PI  1.57079632679489661923f
#define MU_FAST_MATH_QUARTER_PI 0.78539816339744830962f

/* Hardware reciprocal estimate; on SSE its relative error is roughly 1e-4.
 * Use only when that error is acceptable. */
MU_INLINE float mu_rcp_fast_f32(float x)
{
#if defined(__SSE__)
    return _mm_cvtss_f32(_mm_rcp_ss(_mm_set_ss(x)));
#else
    return 1.0f/x;
#endif
}

/* Raw reciprocal-square-root estimate. For positive normal x on SSE, expected
 * relative error is about 3.7e-4. Exceptional and subnormal inputs use libm. */
MU_INLINE float mu_rsqrt_fast_f32(float x)
{
#if defined(__SSE__)
    if(x>=FLT_MIN&&isfinite(x))return _mm_cvtss_f32(_mm_rsqrt_ss(_mm_set_ss(x)));
#endif
    return 1.0f/sqrtf(x);
}

/* Simultaneous bounded-angle sine/cosine. For finite x in [-pi,pi], Taylor
 * polynomials after quadrant folding have absolute error below 3e-7 in the
 * tested float domain. Outside that domain it deliberately falls back to libm. */
MU_INLINE void mu_sincos_fast_f32(float x,float *sout,float *cout)
{
    float cs=1.0f,s,c,x2;
    if(!isfinite(x)||x < -MU_FAST_MATH_PI||x > MU_FAST_MATH_PI)
    { if(sout)*sout=sinf(x);if(cout)*cout=cosf(x);return; }
    if(x>MU_FAST_MATH_HALF_PI){x=MU_FAST_MATH_PI-x;cs=-1.0f;}
    else if(x< -MU_FAST_MATH_HALF_PI){x=-MU_FAST_MATH_PI-x;cs=-1.0f;}
    x2=x*x;
    s=x*(1.0f+x2*(-1.0f/6.0f+x2*(1.0f/120.0f+x2*(-1.0f/5040.0f+x2*(1.0f/362880.0f-x2*(1.0f/39916800.0f))))));
    c=1.0f+x2*(-0.5f+x2*(1.0f/24.0f+x2*(-1.0f/720.0f+x2*(1.0f/40320.0f-x2*(1.0f/3628800.0f)))));
    if(sout)*sout=s;
    if(cout)*cout=cs*c;
}
MU_INLINE float mu_sin_fast_f32(float x){float s;mu_sincos_fast_f32(x,&s,NULL);return s;}
MU_INLINE float mu_cos_fast_f32(float x){float c;mu_sincos_fast_f32(x,NULL,&c);return c;}

MU_INLINE float mu_fast_math__atan_unit(float z)
{
    const float cutoff=0.4142135623730950488f;
    float z2;
    if(z>cutoff){float w=(z-1.0f)*mu_rcp_fast_f32(z+1.0f),w2=w*w;return MU_FAST_MATH_QUARTER_PI+w*(1.0f+w2*(-1.0f/3.0f+w2*(1.0f/5.0f+w2*(-1.0f/7.0f+w2*(1.0f/9.0f-w2/11.0f)))));}
    z2=z*z;return z*(1.0f+z2*(-1.0f/3.0f+z2*(1.0f/5.0f+z2*(-1.0f/7.0f+z2*(1.0f/9.0f-z2/11.0f)))));
}
/* Approximate atan2 for finite inputs. Max absolute error is under 2e-4 rad on
 * the tested SSE range; signed zeros, infinities and NaNs fall back to libm. */
MU_INLINE float mu_atan2_fast_f32(float y,float x)
{
    float ax=fabsf(x),ay=fabsf(y),a,z;
    if(!isfinite(x)||!isfinite(y)||(x==0.0f&&y==0.0f)||ax<FLT_MIN||ay<FLT_MIN)return atan2f(y,x);
    if(ay<=ax){z=ay*mu_rcp_fast_f32(ax);if(!isfinite(z))return atan2f(y,x);a=mu_fast_math__atan_unit(z);}
    else {z=ax*mu_rcp_fast_f32(ay);if(!isfinite(z))return atan2f(y,x);a=MU_FAST_MATH_HALF_PI-mu_fast_math__atan_unit(z);}
    if(x<0.0f)a=MU_FAST_MATH_PI-a;
    return signbit(y)?-a:a;
}

MU_END_EXTERN_C
#endif /* MU_FAST_MATH_H */
