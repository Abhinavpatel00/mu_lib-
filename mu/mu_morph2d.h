#pragma once
#ifndef MU_MORPH2D_H
#define MU_MORPH2D_H

/* mu_morph2d.h — prepared polygon-ring morphs, single-header C99.
 *
 * This is a 2-D contour interpolator inspired by Flubber's useful heuristic,
 * not an SVG parser or a topology-preserving Boolean operation. Inputs are
 * simple, closed rings (one outer contour, no holes). Preparation removes
 * duplicate adjacent/closing points, normalizes winding, inserts perimeter-
 * spaced points into the ring with fewer vertices, and cyclically aligns the
 * pair. Eval is allocation-free and linearly interpolates corresponding points.
 *
 * A prepared morph owns two point arrays; free it explicitly. The input rings
 * are borrowed only during prepare. `m.count` is the required output count.
 * Preparation preserves each input's polygonal outline exactly (apart from
 * removing duplicate points); added points lie on existing edges.
 *
 * Complexity: preparation is O(n^2) for exact cyclic alignment up to 256 points;
 * larger rings use a deterministic coarse-to-fine search with O(n) work. Eval
 * is O(count). No SVG or third-party dependencies.
 */

#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "mu_macros.h"
#include "mu_math.h"

MU_BEGIN_EXTERN_C

typedef struct mu_morph2d
{
    mu_vec2 *from_points;
    mu_vec2 *to_points;
    uint32_t count;
} mu_morph2d;

MU_INLINE void mu_morph2d__copy(mu_vec2 dst,const mu_vec2 src)
{
    dst[0]=src[0]; dst[1]=src[1];
}

MU_INLINE int mu_morph2d__count_fits(uint32_t n,size_t element_size)
{
    return n==0u || ((size_t)-1/(size_t)n)>=element_size;
}

MU_INLINE mu_morph2d mu_morph2d_empty(void)
{
    mu_morph2d m;
    memset(&m,0,sizeof m);
    return m;
}

MU_INLINE void mu_morph2d_free(mu_morph2d *m)
{
    if (!m) return;
    MU_FREE(m->from_points);
    MU_FREE(m->to_points);
    memset(m,0,sizeof *m);
}

/* Copy a ring, dropping adjacent duplicates and an optional repeated closing
 * point. Returns its cleaned point count; zero means invalid or degenerate. */
MU_INLINE uint32_t mu_morph2d__clean(const mu_vec2 *src, uint32_t n,
                                     mu_vec2 *dst, double *area_out,
                                     double *perimeter_out)
{
    uint32_t i, count=0;
    double area=0.0, perimeter=0.0;
    double min_x=HUGE_VAL, min_y=HUGE_VAL, max_x=-HUGE_VAL, max_y=-HUGE_VAL;
    if (!src || !dst || n < 3) return 0;
    for (i=0;i<n;++i)
    {
        if (!isfinite(src[i][0]) || !isfinite(src[i][1])) return 0;
        if (src[i][0]<min_x) min_x=src[i][0];
        if (src[i][0]>max_x) max_x=src[i][0];
        if (src[i][1]<min_y) min_y=src[i][1];
        if (src[i][1]>max_y) max_y=src[i][1];
        if (count && src[i][0]==dst[count-1][0] && src[i][1]==dst[count-1][1])
            continue;
        mu_morph2d__copy(dst[count++],src[i]);
    }
    if (count > 1 && dst[0][0]==dst[count-1][0] && dst[0][1]==dst[count-1][1])
        --count;
    if (count < 3) return 0;
    for (i=0;i<count;++i)
    {
        uint32_t j=(i+1u)%count;
        double ax=dst[i][0], ay=dst[i][1], bx=dst[j][0], by=dst[j][1];
        double dx=bx-ax, dy=by-ay;
        area += ax*by-ay*bx;
        perimeter += sqrt(dx*dx+dy*dy);
    }
    area *= 0.5;
    {
        double scale=fmax(max_x-min_x,max_y-min_y);
        if (!(fabs(area)>1e-12*scale*scale) || !(perimeter>0.0) ||
            !isfinite(area) || !isfinite(perimeter)) return 0;
    }
    if (area < 0.0)
    {
        for (i=0;i<count/2u;++i)
        {
            mu_vec2 tmp;
            mu_morph2d__copy(tmp,dst[i]);
            mu_morph2d__copy(dst[i],dst[count-1u-i]);
            mu_morph2d__copy(dst[count-1u-i],tmp);
        }
        area=-area;
    }
    *area_out=area;
    *perimeter_out=perimeter;
    return count;
}

/* Keep all original corners and insert exactly `add` points at equal perimeter
 * intervals. A tiny offset avoids landing exactly on an existing corner. */
MU_INLINE int mu_morph2d__add_points(const mu_vec2 *src, uint32_t n,
                                     mu_vec2 *dst, uint32_t add,
                                     double perimeter)
{
    uint32_t i, out=0, inserted=0;
    double step=perimeter/(double)add;
    double next=step*0.5, cursor=0.0, eps=step*1e-7;
    mu_morph2d__copy(dst[out++],src[0]);
    for (i=0;i<n;++i)
    {
        uint32_t j=(i+1u)%n;
        double dx=(double)src[j][0]-src[i][0];
        double dy=(double)src[j][1]-src[i][1];
        double len=sqrt(dx*dx+dy*dy), end=cursor+len;
        while (inserted<add && next<end)
        {
            double along=next-cursor;
            if (along<=eps) { next=cursor+eps; along=eps; }
            if (end-next<=eps) { next=end+eps; break; }
            {
                double t=along/len;
                dst[out][0]=(float)((double)src[i][0]+((double)src[j][0]-src[i][0])*t);
                dst[out][1]=(float)((double)src[i][1]+((double)src[j][1]-src[i][1])*t);
                ++out; ++inserted; next=step*((double)inserted+0.5);
            }
        }
        cursor=end;
        if (j!=0u) mu_morph2d__copy(dst[out++],src[j]);
    }
    return out==(n+add) && inserted==add;
}

MU_INLINE double mu_morph2d__offset_cost(const mu_vec2 *a,const mu_vec2 *b,
                                          uint32_t n,uint32_t offset)
{
    uint32_t i;
    double cost=0.0;
    for (i=0;i<n;++i)
    {
        uint32_t j=offset<=n-1u-i ? i+offset : offset-(n-i);
        double dx=(double)a[i][0]-b[j][0], dy=(double)a[i][1]-b[j][1];
        cost+=dx*dx+dy*dy;
    }
    return cost;
}

MU_INLINE void mu_morph2d__reverse(mu_vec2 *p,uint32_t lo,uint32_t hi)
{
    while (lo<hi)
    {
        mu_vec2 tmp;
        mu_morph2d__copy(tmp,p[lo]);
        mu_morph2d__copy(p[lo],p[hi]);
        mu_morph2d__copy(p[hi],tmp);
        ++lo; --hi;
    }
}

MU_INLINE void mu_morph2d__rotate(mu_vec2 *p,uint32_t n,uint32_t offset)
{
    if (!offset) return;
    mu_morph2d__reverse(p,0u,offset-1u);
    mu_morph2d__reverse(p,offset,n-1u);
    mu_morph2d__reverse(p,0u,n-1u);
}

/* Prepare two rings. Pass counts excluding or including a repeated closing
 * point; both are accepted. The output count is max(cleaned input counts). */
MU_INLINE mu_morph2d mu_morph2d_prepare(const mu_vec2 *from,uint32_t nfrom,
                                        const mu_vec2 *to,uint32_t nto)
{
    mu_morph2d m=mu_morph2d_empty();
    mu_vec2 *a=NULL,*b=NULL;
    uint32_t na,nb,n,i,best=0u,stride,offset;
    double area_a,area_b,perim_a,perim_b,best_cost;
    if (!from || !to || nfrom<3u || nto<3u ||
        !mu_morph2d__count_fits(nfrom,sizeof *a) ||
        !mu_morph2d__count_fits(nto,sizeof *b)) return m;
    a=(mu_vec2 *)MU_MALLOC((size_t)nfrom*sizeof *a);
    b=(mu_vec2 *)MU_MALLOC((size_t)nto*sizeof *b);
    if (!a || !b) goto fail;
    na=mu_morph2d__clean(from,nfrom,a,&area_a,&perim_a);
    nb=mu_morph2d__clean(to,nto,b,&area_b,&perim_b);
    if (!na || !nb) goto fail;
    n=na>nb?na:nb;
    if (!mu_morph2d__count_fits(n,sizeof *m.from_points)) goto fail;
    m.from_points=(mu_vec2 *)MU_MALLOC((size_t)n*sizeof *m.from_points);
    m.to_points=(mu_vec2 *)MU_MALLOC((size_t)n*sizeof *m.to_points);
    if (!m.from_points || !m.to_points) goto fail;
    if (na==n) memcpy(m.from_points,a,(size_t)n*sizeof *a);
    else if (!mu_morph2d__add_points(a,na,m.from_points,n-na,perim_a)) goto fail;
    if (nb==n) memcpy(m.to_points,b,(size_t)n*sizeof *b);
    else if (!mu_morph2d__add_points(b,nb,m.to_points,n-nb,perim_b)) goto fail;

    /* Exact search for ordinary icon-sized contours. For larger rings, scan at
     * most ~256 coarse offsets, then refine around the best one. */
    stride=n>256u?(n-1u)/256u+1u:1u;
    best_cost=HUGE_VAL;
    for (offset=0u;offset<n;)
    {
        double cost=mu_morph2d__offset_cost(m.from_points,m.to_points,n,offset);
        if (cost<best_cost) { best_cost=cost; best=offset; }
        if (n-offset<=stride) break;
        offset+=stride;
    }
    if (stride>1u)
    {
        uint32_t radius=stride;
        uint32_t start=(uint32_t)(((uint64_t)best+n-(radius%n))%n);
        for (i=0u;i<=2u*radius;++i)
        {
            offset=(uint32_t)(((uint64_t)start+i)%n);
            {
                double cost=mu_morph2d__offset_cost(m.from_points,m.to_points,n,offset);
                if (cost<best_cost) { best_cost=cost; best=offset; }
            }
        }
    }
    mu_morph2d__rotate(m.to_points,n,best);
    m.count=n;
    MU_FREE(a); MU_FREE(b);
    return m;

fail:
    MU_FREE(a); MU_FREE(b);
    mu_morph2d_free(&m);
    return mu_morph2d_empty();
}

/* Evaluate into `out`, which must have m->count points. t is clamped to [0,1].
 * Returns 0 for an empty/invalid morph or null output; no allocation occurs. */
MU_INLINE int mu_morph2d_eval(const mu_morph2d *m,float t,mu_vec2 *out)
{
    uint32_t i;
    if (!m || !out || !m->from_points || !m->to_points || m->count<3u) return 0;
    if (!isfinite(t)) t=0.0f;
    if (t<=0.0f)
    {
        memcpy(out,m->from_points,(size_t)m->count*sizeof *out);
        return 1;
    }
    if (t>=1.0f)
    {
        memcpy(out,m->to_points,(size_t)m->count*sizeof *out);
        return 1;
    }
    for (i=0;i<m->count;++i)
    {
        out[i][0]=(float)((double)m->from_points[i][0]+t*((double)m->to_points[i][0]-m->from_points[i][0]));
        out[i][1]=(float)((double)m->from_points[i][1]+t*((double)m->to_points[i][1]-m->from_points[i][1]));
    }
    return 1;
}

MU_END_EXTERN_C
#endif /* MU_MORPH2D_H */
