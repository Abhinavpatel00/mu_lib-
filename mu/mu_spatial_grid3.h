#pragma once
#ifndef MU_SPATIAL_GRID3_H
#define MU_SPATIAL_GRID3_H

/* mu_spatial_grid3.h — 3D point-to-cell uniform grid, CSR layout.
 *
 * Build is count -> prefix sum -> scatter. Query is a contiguous walk through
 * overlapping cell ranges, followed by an exact point-vs-query AABB test. Each
 * point is stored once, so range results contain no duplicate IDs. No per-cell
 * allocations and no pointer chasing. Input SoA arrays are borrowed and must
 * remain unchanged/alive until destroy or rebuild.
 *
 * Unlike mu_grid (2D), this 3D grid rejects requests above its cell budget
 * instead of silently changing the requested cell size.
 */

#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "mu_geom.h"

MU_BEGIN_EXTERN_C

#ifndef MU_SPATIAL_GRID3_MAX_CELLS
#  define MU_SPATIAL_GRID3_MAX_CELLS (1u<<20)
#endif
#define MU_SPATIAL_GRID3_NONE 0xFFFFFFFFu

typedef struct mu_spatial_grid3
{
    uint32_t *offsets;      /* cell_count+1 CSR offsets */
    uint32_t *items;        /* original point IDs by cell */
    const float *xs,*ys,*zs;/* borrowed SoA point coordinates */
    uint32_t count,cell_count;
    uint32_t dim_x,dim_y,dim_z;
    float origin[3],max[3],cell_size;
    double inv_cell_size;
} mu_spatial_grid3;

MU_INLINE void mu_spatial_grid3_init(mu_spatial_grid3 *g)
{
    if(g)memset(g,0,sizeof *g);
}

MU_INLINE void mu_spatial_grid3_destroy(mu_spatial_grid3 *g)
{
    if(!g)return;
    MU_FREE(g->offsets);MU_FREE(g->items);
    memset(g,0,sizeof *g);
}

MU_INLINE int mu_spatial_grid3__point_cell(const mu_spatial_grid3 *g,
                                            float x,float y,float z,
                                            uint32_t *cell)
{
    double fx,fy,fz;
    uint32_t ix,iy,iz;
    if(!isfinite(x)||!isfinite(y)||!isfinite(z))return 0;
    fx=((double)x-g->origin[0])*g->inv_cell_size;
    fy=((double)y-g->origin[1])*g->inv_cell_size;
    fz=((double)z-g->origin[2])*g->inv_cell_size;
    if(fx<0||fy<0||fz<0||fx>=g->dim_x||fy>=g->dim_y||fz>=g->dim_z)return 0;
    ix=(uint32_t)fx;iy=(uint32_t)fy;iz=(uint32_t)fz;
    *cell=ix+g->dim_x*(iy+g->dim_y*iz);
    return 1;
}

/* Build with a fixed cell size; fail rather than silently widening it if the
 * dense offset array would exceed MU_SPATIAL_GRID3_MAX_CELLS. */
MU_INLINE int mu_spatial_grid3_build(mu_spatial_grid3 *g,const float *xs,
                                     const float *ys,const float *zs,
                                     uint32_t count,float cell_size)
{
    mu_spatial_grid3 t;
    float mn[3],mx[3];
    uint32_t i;
    double dims[3],inv_cell_size;
    uint64_t total;
    if(!g)return 0;
    mu_spatial_grid3_destroy(g);
    if(!count)return 1;
    if(!xs||!ys||!zs||!(cell_size>0.0f)||!isfinite(cell_size))return 0;
    inv_cell_size=1.0/(double)cell_size;
    for(i=0;i<3u;++i)
    {
        const float *v=i==0?xs:(i==1?ys:zs);
        uint32_t j;
        mn[i]=mx[i]=v[0];
        if(!isfinite(v[0]))return 0;
        for(j=1;j<count;++j)
        {
            if(!isfinite(v[j]))return 0;
            if(v[j]<mn[i])mn[i]=v[j];
            if(v[j]>mx[i])mx[i]=v[j];
        }
        dims[i]=floor(((double)mx[i]-(double)mn[i])*inv_cell_size)+1.0;
        if(!(dims[i]>=1.0)||dims[i]>(double)UINT32_MAX)return 0;
    }
    if(dims[0]>(double)MU_SPATIAL_GRID3_MAX_CELLS/dims[1] ||
       dims[0]*dims[1]>(double)MU_SPATIAL_GRID3_MAX_CELLS/dims[2])return 0;
    total=(uint64_t)dims[0]*(uint64_t)dims[1]*(uint64_t)dims[2];
    if(total==0u||total>MU_SPATIAL_GRID3_MAX_CELLS||total>UINT32_MAX)return 0;
    mu_spatial_grid3_init(&t);
    t.count=count;t.cell_count=(uint32_t)total;
    t.dim_x=(uint32_t)dims[0];t.dim_y=(uint32_t)dims[1];t.dim_z=(uint32_t)dims[2];
    t.cell_size=cell_size;t.inv_cell_size=inv_cell_size;
    t.xs=xs;t.ys=ys;t.zs=zs;
    for(i=0;i<3u;++i){t.origin[i]=mn[i];t.max[i]=mx[i];}
    t.offsets=(uint32_t *)MU_MALLOC(((size_t)t.cell_count+1u)*sizeof *t.offsets);
    t.items=(uint32_t *)MU_MALLOC((size_t)count*sizeof *t.items);
    if(!t.offsets||!t.items){mu_spatial_grid3_destroy(&t);return 0;}
    memset(t.offsets,0,((size_t)t.cell_count+1u)*sizeof *t.offsets);
    for(i=0;i<count;++i)
    {
        uint32_t cell;
        if(!mu_spatial_grid3__point_cell(&t,xs[i],ys[i],zs[i],&cell))
        {mu_spatial_grid3_destroy(&t);return 0;}
        ++t.offsets[cell+1u];
    }
    for(i=1;i<=t.cell_count;++i)t.offsets[i]+=t.offsets[i-1u];
    for(i=0;i<count;++i)
    {
        uint32_t cell=0;
        if(!mu_spatial_grid3__point_cell(&t,xs[i],ys[i],zs[i],&cell))
        {mu_spatial_grid3_destroy(&t);return 0;}
        t.items[t.offsets[cell]++]=i;
    }
    /* Scatter advanced each start to the next cell start; restore the CSR
     * offsets with a backwards shift of the prefix ends. */
    for(i=t.cell_count;i>0u;--i)t.offsets[i]=t.offsets[i-1u];
    t.offsets[0]=0u;
    *g=t;
    return 1;
}

MU_INLINE uint32_t mu_spatial_grid3_cell(const mu_spatial_grid3 *g,
                                         float x,float y,float z)
{
    uint32_t c;
    return g&&g->offsets&&mu_spatial_grid3__point_cell(g,x,y,z,&c)?c:MU_SPATIAL_GRID3_NONE;
}

MU_INLINE uint32_t mu_spatial_grid3_cell_begin(const mu_spatial_grid3 *g,uint32_t c)
{ return g&&c<g->cell_count?g->offsets[c]:0u; }
MU_INLINE uint32_t mu_spatial_grid3_cell_end(const mu_spatial_grid3 *g,uint32_t c)
{ return g&&c<g->cell_count?g->offsets[c+1u]:0u; }

/* Returns exact point matches; output contains at most `capacity` IDs. */
MU_INLINE uint32_t mu_spatial_grid3_query_aabb(const mu_spatial_grid3 *g,
                                               const mu_aabb *q,uint32_t *out,
                                               uint32_t capacity,int *overflow)
{
    double fmin[3],fmax[3];
    uint32_t lo[3],hi[3],ix,iy,iz,total=0;
    int k;
    if(overflow)*overflow=0;
    if(!g||!g->offsets||!q)return 0;
    for(k=0;k<3;++k)
    {
        if(!isfinite(q->min[k])||!isfinite(q->max[k])||q->min[k]>q->max[k])return 0;
        if(q->max[k]<g->origin[k]||q->min[k]>g->max[k])return 0;
        fmin[k]=((double)q->min[k]-g->origin[k])*g->inv_cell_size;
        fmax[k]=((double)q->max[k]-g->origin[k])*g->inv_cell_size;
        if(fmin[k]<0.0)fmin[k]=0.0;
        if(fmax[k]>=(double)(k==0?g->dim_x:(k==1?g->dim_y:g->dim_z)))
            fmax[k]=(double)(k==0?g->dim_x-1u:(k==1?g->dim_y-1u:g->dim_z-1u));
        lo[k]=(uint32_t)fmin[k];hi[k]=(uint32_t)fmax[k];
    }
    for(iz=lo[2];iz<=hi[2];++iz)for(iy=lo[1];iy<=hi[1];++iy)
    for(ix=lo[0];ix<=hi[0];++ix)
    {
        uint32_t c=ix+g->dim_x*(iy+g->dim_y*iz),j;
        for(j=g->offsets[c];j<g->offsets[c+1u];++j)
        {
            uint32_t id=g->items[j];
            if(g->xs[id]>=q->min[0]&&g->xs[id]<=q->max[0]&&
               g->ys[id]>=q->min[1]&&g->ys[id]<=q->max[1]&&
               g->zs[id]>=q->min[2]&&g->zs[id]<=q->max[2])
            { if(total<capacity&&out)out[total]=id;else if(overflow)*overflow=1; ++total; }
        }
    }
    return total;
}

MU_END_EXTERN_C
#endif /* MU_SPATIAL_GRID3_H */
