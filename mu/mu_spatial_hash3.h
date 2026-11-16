#pragma once
#ifndef MU_SPATIAL_HASH3_H
#define MU_SPATIAL_HASH3_H

/* Sparse 3D point spatial hash with flat CSR cell membership. Unlike the dense
 * uniform grid, storage scales with occupied cells, not the bounding-box volume.
 * Each point belongs to one signed integer cell; AABB queries enumerate cells
 * and apply exact point tests. */
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "mu_geom.h"
MU_BEGIN_EXTERN_C
#ifndef MU_SPATIAL_HASH3_MAX_QUERY_CELLS
# define MU_SPATIAL_HASH3_MAX_QUERY_CELLS (1u<<24)
#endif
typedef struct mu_spatial_hash3_coord { int32_t x,y,z; } mu_spatial_hash3_coord;
typedef struct mu_spatial_hash3
{
    uint32_t *slots;       /* hash bucket -> cell index + 1, zero is empty */
    mu_spatial_hash3_coord *cells;
    uint32_t *offsets,*items;
    const float *xs,*ys,*zs;
    uint32_t table_capacity,cell_count,count;
    float cell_size;
    double inv_cell_size;
} mu_spatial_hash3;
MU_INLINE int mu_spatial_hash3__fits(uint64_t n,size_t es){uint64_t m=(uint64_t)(size_t)-1;return n==0u||n<=m/(uint64_t)es;}
MU_INLINE void mu_spatial_hash3_init(mu_spatial_hash3 *g){if(g)memset(g,0,sizeof *g);}
MU_INLINE void mu_spatial_hash3_destroy(mu_spatial_hash3 *g){if(g){MU_FREE(g->slots);MU_FREE(g->cells);MU_FREE(g->offsets);MU_FREE(g->items);memset(g,0,sizeof *g);}}
MU_INLINE uint32_t mu_spatial_hash3__hash(int32_t x,int32_t y,int32_t z)
{
    uint64_t a=(uint32_t)x,b=(uint32_t)y,c=(uint32_t)z;
    uint64_t h=a*UINT64_C(0x9e3779b185ebca87)^b*UINT64_C(0xc2b2ae3d27d4eb4f)^c*UINT64_C(0x165667b19e3779f9);
    h^=h>>30;h*=UINT64_C(0xbf58476d1ce4e5b9);h^=h>>27;h*=UINT64_C(0x94d049bb133111eb);h^=h>>31;return (uint32_t)h;
}
MU_INLINE int mu_spatial_hash3__cell(float x,float y,float z,double inv,mu_spatial_hash3_coord *c)
{
    double a,b,d;if(!isfinite(x)||!isfinite(y)||!isfinite(z))return 0;
    a=floor((double)x*inv);b=floor((double)y*inv);d=floor((double)z*inv);
    if(a<INT32_MIN||a>INT32_MAX||b<INT32_MIN||b>INT32_MAX||d<INT32_MIN||d>INT32_MAX)return 0;
    c->x=(int32_t)a;c->y=(int32_t)b;c->z=(int32_t)d;return 1;
}
MU_INLINE uint32_t mu_spatial_hash3__find(const mu_spatial_hash3 *g,mu_spatial_hash3_coord c)
{
    uint32_t i=mu_spatial_hash3__hash(c.x,c.y,c.z)&(g->table_capacity-1u);
    while(g->slots[i]){uint32_t id=g->slots[i]-1u;mu_spatial_hash3_coord q=g->cells[id];if(q.x==c.x&&q.y==c.y&&q.z==c.z)return id;i=(i+1u)&(g->table_capacity-1u);}
    return UINT32_MAX;
}
MU_INLINE int mu_spatial_hash3_build(mu_spatial_hash3 *g,const float *xs,const float *ys,
                                      const float *zs,uint32_t count,float cell_size)
{
    mu_spatial_hash3 t;mu_spatial_hash3_coord *point_cells=NULL;uint32_t *counts=NULL;
    uint32_t cap=1u,i,unique=0;
    if(!g)return 0;
    mu_spatial_hash3_destroy(g);
    if(!count)return 1;
    if(!xs||!ys||!zs||!(cell_size>0.0f)||!isfinite(cell_size)||count>0x20000000u)return 0;
    while(cap<count*2u){if(cap>0x40000000u)return 0;cap<<=1;}
    if(!mu_spatial_hash3__fits(cap,sizeof(uint32_t))||
       !mu_spatial_hash3__fits(count,sizeof(mu_spatial_hash3_coord))||
       !mu_spatial_hash3__fits((uint64_t)count+1u,sizeof(uint32_t)))return 0;
    mu_spatial_hash3_init(&t);t.count=count;t.cell_size=cell_size;t.inv_cell_size=1.0/(double)cell_size;t.table_capacity=cap;t.xs=xs;t.ys=ys;t.zs=zs;
    t.slots=(uint32_t *)MU_CALLOC(cap,sizeof *t.slots);t.cells=(mu_spatial_hash3_coord *)MU_MALLOC((size_t)count*sizeof *t.cells);
    t.offsets=(uint32_t *)MU_CALLOC((size_t)count+1u,sizeof *t.offsets);t.items=(uint32_t *)MU_MALLOC((size_t)count*sizeof *t.items);
    point_cells=(mu_spatial_hash3_coord *)MU_MALLOC((size_t)count*sizeof *point_cells);counts=(uint32_t *)MU_CALLOC(count,sizeof *counts);
    if(!t.slots||!t.cells||!t.offsets||!t.items||!point_cells||!counts)goto fail;
    for(i=0;i<count;++i)
    {
        mu_spatial_hash3_coord c;uint32_t b,id;
        if(!mu_spatial_hash3__cell(xs[i],ys[i],zs[i],t.inv_cell_size,&c))goto fail;
        point_cells[i]=c;b=mu_spatial_hash3__hash(c.x,c.y,c.z)&(cap-1u);
        while(t.slots[b]){id=t.slots[b]-1u;if(t.cells[id].x==c.x&&t.cells[id].y==c.y&&t.cells[id].z==c.z)break;b=(b+1u)&(cap-1u);}
        if(!t.slots[b]){id=unique++;t.slots[b]=id+1u;t.cells[id]=c;}
        else id=t.slots[b]-1u;
        ++counts[id];
    }
    t.cell_count=unique;
    for(i=0;i<unique;++i)t.offsets[i+1u]=t.offsets[i]+counts[i];
    for(i=0;i<count;++i){uint32_t id=mu_spatial_hash3__find(&t,point_cells[i]);t.items[t.offsets[id]++]=i;}
    for(i=unique;i>0u;--i)t.offsets[i]=t.offsets[i-1u];
    t.offsets[0]=0;
    *g=t;MU_FREE(point_cells);MU_FREE(counts);return 1;
fail:
    mu_spatial_hash3_destroy(&t);MU_FREE(point_cells);MU_FREE(counts);return 0;
}
MU_INLINE uint32_t mu_spatial_hash3_query_cell(const mu_spatial_hash3 *g,int32_t cx,int32_t cy,int32_t cz,
                                                uint32_t *out,uint32_t cap,int *overflow)
{
    mu_spatial_hash3_coord c;uint32_t id,i,n=0;if(overflow)*overflow=0;if(!g||!g->table_capacity)return 0;
    c.x=cx;c.y=cy;c.z=cz;id=mu_spatial_hash3__find(g,c);if(id==UINT32_MAX)return 0;
    for(i=g->offsets[id];i<g->offsets[id+1u];++i){if(n<cap&&out)out[n]=g->items[i];else if(overflow)*overflow=1;++n;}return n;
}
MU_INLINE uint32_t mu_spatial_hash3_query_aabb(const mu_spatial_hash3 *g,const mu_aabb *q,
                                                uint32_t *out,uint32_t cap,int *overflow)
{
    mu_spatial_hash3_coord lo,hi;uint64_t nx,ny,nz,total_cells;uint32_t total=0;int64_t x,y,z;
    if(overflow)*overflow=0;
    if(!g||!g->table_capacity||!q)return 0;
    if(q->min[0]>q->max[0]||q->min[1]>q->max[1]||q->min[2]>q->max[2]||
       !isfinite(q->min[0])||!isfinite(q->min[1])||!isfinite(q->min[2])||
       !isfinite(q->max[0])||!isfinite(q->max[1])||!isfinite(q->max[2]))return 0;
    if(!mu_spatial_hash3__cell(q->min[0],q->min[1],q->min[2],g->inv_cell_size,&lo)||
       !mu_spatial_hash3__cell(q->max[0],q->max[1],q->max[2],g->inv_cell_size,&hi)){if(overflow)*overflow=1;return 0;}
    nx=(uint64_t)((int64_t)hi.x-lo.x+1);ny=(uint64_t)((int64_t)hi.y-lo.y+1);nz=(uint64_t)((int64_t)hi.z-lo.z+1);
    if(nx>MU_SPATIAL_HASH3_MAX_QUERY_CELLS||ny>MU_SPATIAL_HASH3_MAX_QUERY_CELLS||nx*ny>MU_SPATIAL_HASH3_MAX_QUERY_CELLS/nz){if(overflow)*overflow=1;return 0;}
    total_cells=nx*ny*nz;(void)total_cells;
    for(z=lo.z;z<=hi.z;++z)for(y=lo.y;y<=hi.y;++y)for(x=lo.x;x<=hi.x;++x)
    {
        mu_spatial_hash3_coord c={(int32_t)x,(int32_t)y,(int32_t)z};uint32_t id=mu_spatial_hash3__find(g,c),j;
        if(id==UINT32_MAX)continue;
        for(j=g->offsets[id];j<g->offsets[id+1u];++j)
        {
            uint32_t item=g->items[j];
            if(g->xs[item]>=q->min[0]&&g->xs[item]<=q->max[0]&&g->ys[item]>=q->min[1]&&g->ys[item]<=q->max[1]&&g->zs[item]>=q->min[2]&&g->zs[item]<=q->max[2])
            {if(total<cap&&out)out[total]=item;else if(overflow)*overflow=1;++total;}
        }
    }
    return total;
}
MU_END_EXTERN_C
#endif
