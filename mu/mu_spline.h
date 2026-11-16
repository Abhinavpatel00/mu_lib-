#pragma once
#ifndef MU_SPLINE_H
#define MU_SPLINE_H

/* mu_spline.h — allocation-free spline evaluation + arc-length resampling.
 *
 * C99, single header. Control points are borrowed (never copied or freed).
 * `mu_spline_sample` samples by parameter; `mu_spline_resample` samples at
 * approximately equal distances, which is usually what procedural geometry,
 * animation and particle paths want.
 *
 * Supported layouts:
 *   Bezier:    3*n + 1 points (p0, c0, c1, p1, c0, c1, p2, ...); a closed
 *              curve has matching first and last endpoints.
 *   Catmull:   2+ points, centripetal Catmull-Rom (alpha = 0.5); open endpoints
 *              are extrapolated. Closed Catmull-Rom wraps around the point array.
 *
 * `t` spans [0,1]. Open splines clamp; closed Catmull-Rom wraps. Allocation
 * only occurs in arc-length resampling; on failure it returns 0 and leaves
 * the output unspecified. Requires mu_math.h and the mu allocation macros.
 */

#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "mu_macros.h"
#include "mu_math.h"

MU_BEGIN_EXTERN_C

typedef enum mu_spline_kind
{
    MU_SPLINE_BEZIER = 0,
    MU_SPLINE_CATMULL_ROM = 1
} mu_spline_kind;

typedef struct mu_spline
{
    const mu_vec3 *points; /* borrowed control points */
    int count;
    mu_spline_kind kind;
    int closed;            /* Bezier endpoints must coincide; Catmull-Rom wraps */
} mu_spline;

MU_INLINE int mu_spline__descriptor_valid(const mu_spline *s)
{
    if (!s || !s->points || s->count < 2) return 0;
    if (s->kind == MU_SPLINE_CATMULL_ROM && s->closed && s->count < 3) return 0;
    if (s->kind == MU_SPLINE_BEZIER)
    {
        if (s->count < 4 || (s->count - 1) % 3 != 0) return 0;
        if (s->closed && mu_vec3_distance2(s->points[0],
                                           s->points[s->count-1]) > 1e-10f)
            return 0;
        return 1;
    }
    return s->kind == MU_SPLINE_CATMULL_ROM;
}

/* Full validation is useful at API boundaries. Evaluation only checks the
 * descriptor so sampling remains O(samples), not O(samples * control points). */
MU_INLINE int mu_spline_valid(const mu_spline *s)
{
    int i;
    if (!mu_spline__descriptor_valid(s)) return 0;
    for (i = 0; i < s->count; ++i)
        if (!isfinite(s->points[i][0]) || !isfinite(s->points[i][1]) ||
            !isfinite(s->points[i][2])) return 0;
    return 1;
}

MU_INLINE int mu_spline__segments(const mu_spline *s)
{
    return s->kind == MU_SPLINE_BEZIER ? (s->count - 1) / 3 :
           (s->closed ? s->count : s->count - 1);
}

MU_INLINE float mu_spline__param(const mu_spline *s, float t, int *segment,
                                 float *local)
{
    int n = mu_spline__segments(s);
    float x;
    if (!isfinite(t)) t = 0.0f;
    if (s->closed)
    {
        t -= floorf(t);
        x = t * (float)n;
    }
    else
    {
        if (t < 0.0f) t = 0.0f;
        if (t > 1.0f) t = 1.0f;
        x = t * (float)n;
        if (x >= (float)n) { *segment = n - 1; *local = 1.0f; return t; }
    }
    *segment = (int)x;
    *local = x - (float)*segment;
    if (*segment >= n) { *segment = n - 1; *local = 1.0f; }
    return t;
}

/* Fetch Catmull-Rom neighbours. Open splines extrapolate their end controls,
 * avoiding the zero endpoint tangent produced by duplicating endpoint points. */
MU_INLINE void mu_spline__catmull_controls(const mu_spline *s, int seg,
                                           mu_vec3 p0, mu_vec3 p1,
                                           mu_vec3 p2, mu_vec3 p3)
{
    int n=s->count, idx[4], k;
    if (s->closed)
    {
        idx[0]=(seg+n-1)%n; idx[1]=seg; idx[2]=(seg+1)%n; idx[3]=(seg+2)%n;
        for (k=0;k<3;++k)
        { p0[k]=s->points[idx[0]][k]; p1[k]=s->points[idx[1]][k];
          p2[k]=s->points[idx[2]][k]; p3[k]=s->points[idx[3]][k]; }
    }
    else
    {
        idx[1]=seg; idx[2]=seg+1; idx[0]=idx[1]-1; idx[3]=idx[2]+1;
        for (k=0;k<3;++k)
        {
            p1[k]=s->points[idx[1]][k]; p2[k]=s->points[idx[2]][k];
            p0[k]=idx[0]<0 ? 2.0f*p1[k]-p2[k] : s->points[idx[0]][k];
            p3[k]=idx[3]>=n ? 2.0f*p2[k]-p1[k] : s->points[idx[3]][k];
        }
    }
}

MU_INLINE void mu_spline__catmull_eval(const mu_vec3 p0, const mu_vec3 p1,
                                       const mu_vec3 p2, const mu_vec3 p3,
                                       float u, mu_vec3 out, mu_vec3 deriv)
{
    float d01=sqrtf(mu_vec3_distance(p0,p1));
    float d12=sqrtf(mu_vec3_distance(p1,p2));
    float d23=sqrtf(mu_vec3_distance(p2,p3));
    float d0=d01>1e-4f?d01:1e-4f;
    float d1=d12>1e-4f?d12:1e-4f;
    float d2=d23>1e-4f?d23:1e-4f;
    int k;
    for (k=0;k<3;++k)
    {
        float a=(p1[k]-p0[k])/d0-(p2[k]-p0[k])/(d0+d1)+(p2[k]-p1[k])/d1;
        float b=(p2[k]-p1[k])/d1-(p3[k]-p1[k])/(d1+d2)+(p3[k]-p2[k])/d2;
        float m1=a*d1, m2=b*d1;
        float u2=u*u, u3=u2*u;
        if (out)
            out[k]=(2*u3-3*u2+1)*p1[k]+(u3-2*u2+u)*m1+
                   (-2*u3+3*u2)*p2[k]+(u3-u2)*m2;
        if (deriv)
            deriv[k]=(6*u2-6*u)*p1[k]+(3*u2-4*u+1)*m1+
                     (-6*u2+6*u)*p2[k]+(3*u2-2*u)*m2;
    }
}

/* Evaluate position. Invalid descriptors yield the zero vector. */
MU_INLINE void mu_spline_eval(const mu_spline *s, float t, mu_vec3 out)
{
    int seg;
    float u;
    if (!mu_spline__descriptor_valid(s)) { mu_vec3_zero(out); return; }
    mu_spline__param(s, t, &seg, &u);
    if (s->kind == MU_SPLINE_BEZIER)
    {
        const mu_vec3 *p = s->points + 3 * seg;
        float v = 1.0f - u, b0 = v * v * v, b1 = 3.0f * v * v * u;
        float b2 = 3.0f * v * u * u, b3 = u * u * u;
        int k;
        for (k = 0; k < 3; ++k)
            out[k] = b0*p[0][k] + b1*p[1][k] + b2*p[2][k] + b3*p[3][k];
    }
    else
    {
        mu_vec3 p0, p1, p2, p3;
        mu_spline__catmull_controls(s,seg,p0,p1,p2,p3);
        mu_spline__catmull_eval(p0,p1,p2,p3,u,out,NULL);
    }
}

/* Analytic derivative with respect to global t (not necessarily unit length). */
MU_INLINE void mu_spline_tangent(const mu_spline *s, float t, mu_vec3 out)
{
    int seg;
    float u;
    if (!mu_spline__descriptor_valid(s)) { mu_vec3_zero(out); return; }
    mu_spline__param(s, t, &seg, &u);
    if (s->kind == MU_SPLINE_BEZIER)
    {
        const mu_vec3 *p = s->points + 3 * seg;
        float v = 1.0f-u, n=(float)mu_spline__segments(s);
        int k;
        for (k=0;k<3;++k)
            out[k] = 3.0f*n*(v*v*(p[1][k]-p[0][k]) +
                    2.0f*v*u*(p[2][k]-p[1][k]) + u*u*(p[3][k]-p[2][k]));
    }
    else
    {
        mu_vec3 p0, p1, p2, p3, d;
        mu_spline__catmull_controls(s,seg,p0,p1,p2,p3);
        mu_spline__catmull_eval(p0,p1,p2,p3,u,NULL,d);
        mu_vec3_scale(out,d,(float)mu_spline__segments(s));
    }
}

/* n equally spaced parameter samples; closed curves omit the duplicate end. */
MU_INLINE int mu_spline_sample(const mu_spline *s, mu_vec3 *out, int n)
{
    int i;
    if (!mu_spline_valid(s) || !out || n < (s && s->closed ? 3 : 2)) return 0;
    for (i=0;i<n;++i)
    {
        float t = s->closed ?
                  (float)i/(float)n : (float)i/(float)(n-1);
        mu_spline_eval(s,t,out[i]);
    }
    return n;
}

/* Approximately equal-distance samples using a dense polyline lookup table.
 * `steps_per_segment` controls the length estimate quality (16-64 is typical).
 * Output layout follows mu_spline_sample: closed curves omit the duplicated end. */
MU_INLINE int mu_spline_resample(const mu_spline *s, mu_vec3 *out, int n,
                                 int steps_per_segment)
{
    mu_vec3 *table;
    float *lengths;
    int segs, dense, i, j, result = 0;
    float total = 0.0f;
    int closed;
    if (!mu_spline_valid(s) || !out || n < (s && s->closed ? 3 : 2) ||
        steps_per_segment < 2) return 0;
    segs = mu_spline__segments(s);
    closed = s->closed;
    if (segs > (INT32_MAX - 1) / steps_per_segment) return 0;
    dense = segs * steps_per_segment + 1;
    if ((size_t)dense > (size_t)-1 / sizeof *table ||
        (size_t)dense > (size_t)-1 / sizeof *lengths) return 0;
    table = (mu_vec3 *)MU_MALLOC((size_t)dense * sizeof *table);
    lengths = (float *)MU_MALLOC((size_t)dense * sizeof *lengths);
    if (!table || !lengths) { MU_FREE(table); MU_FREE(lengths); return 0; }
    for (i=0;i<dense;++i)
    {
        float t = (float)i/(float)(dense-1);
        mu_spline_eval(s,t,table[i]);
        lengths[i] = i ? lengths[i-1] + mu_vec3_distance(table[i],table[i-1]) : 0.0f;
    }
    total = lengths[dense-1];
    if (!(total > 1e-12f) || !isfinite(total))
    {
        for (i=0;i<n;++i) mu_vec3_copy(out[i],table[0]);
        result=n;
    }
    else
    {
        j=1;
        for (i=0;i<n;++i)
        {
            float target = total * (closed ? (float)i/(float)n :
                                      (float)i/(float)(n-1));
            float span, a;
            while (j < dense-1 && lengths[j] < target) ++j;
            span = lengths[j]-lengths[j-1];
            a = span > 1e-12f ? (target-lengths[j-1])/span : 0.0f;
            mu_vec3_lerp(out[i],table[j-1],table[j],a);
        }
        result=n;
    }
    MU_FREE(table);
    MU_FREE(lengths);
    return result;
}

MU_END_EXTERN_C
#endif /* MU_SPLINE_H */
