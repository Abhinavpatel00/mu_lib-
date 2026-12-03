#pragma once
#ifndef MU_KDTREE_H
#define MU_KDTREE_H

/* Static 3D point KD-tree. Median-balanced, flattened preorder nodes, borrowed
 * SoA coordinates, owned permutation + node arrays. Queries allocate nothing. */
#include <float.h>
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "mu_geom_extra.h"
MU_BEGIN_EXTERN_C
#define MU_KDTREE_LEAF_SIZE 8u
#define MU_KDTREE_STACK_CAP 64u
#define MU_KDTREE_LEAF_BIT  UINT32_C(0x80000000)
#define MU_KDTREE_AXIS_SHIFT 29u
#define MU_KDTREE_VAL_MASK  UINT32_C(0x1FFFFFFF)

typedef struct mu_kdtree_node
{
    mu_aabb bounds; /* 24 B */
    uint32_t a;     /* leaf: first primitive; internal: left child */
    uint32_t b;     /* leaf: LEAF_BIT | count; internal: (axis << 29) | right */
} mu_kdtree_node;

MU_STATIC_ASSERT(sizeof(mu_kdtree_node) == 32u, "KD-tree node must fit two nodes per 64B cache line");
typedef struct mu_kdtree3
{
    mu_kdtree_node *nodes;
    uint32_t *indices;
    const float *xs,*ys,*zs;
    uint32_t count,node_count,node_capacity;
} mu_kdtree3;
typedef struct mu_kdtree_nearest { bool found;uint32_t id;float distance_sq; } mu_kdtree_nearest;

MU_INLINE int mu_kdtree3__count_fits(uint64_t n,size_t es)
{ uint64_t m=(uint64_t)(size_t)-1;return n==0u||n<=m/(uint64_t)es; }
MU_INLINE void mu_kdtree3_init(mu_kdtree3 *t){if(t)memset(t,0,sizeof *t);}
MU_INLINE void mu_kdtree3_destroy(mu_kdtree3 *t){if(t){MU_CACHE_ALIGNED_FREE(t->nodes);MU_CACHE_ALIGNED_FREE(t->indices);memset(t,0,sizeof *t);}}
MU_INLINE int mu_kdtree3__less(const mu_kdtree3 *t,uint32_t a,uint32_t b,int axis)
{
    float x=axis==0?t->xs[a]:(axis==1?t->ys[a]:t->zs[a]);
    float y=axis==0?t->xs[b]:(axis==1?t->ys[b]:t->zs[b]);
    return x<y||(x==y&&a<b);
}
MU_INLINE void mu_kdtree3__select(mu_kdtree3 *t,uint32_t first,uint32_t count,uint32_t kth,int axis)
{
    uint32_t lo=first,hi=first+count;
    while(hi-lo>1u)
    {
        uint32_t pi=lo+(hi-lo)/2u,pivot=t->indices[pi],i=lo,j=hi-1u;
        while(i<=j)
        {
            while(i<hi&&mu_kdtree3__less(t,t->indices[i],pivot,axis))++i;
            while(j>=lo&&mu_kdtree3__less(t,pivot,t->indices[j],axis)){if(j==0u)break;--j;}
            if(i<=j){uint32_t q=t->indices[i];t->indices[i]=t->indices[j];t->indices[j]=q;++i;if(j==0u)break;--j;}
        }
        if(kth<=j)hi=j+1u;else if(kth>=i)lo=i;else return;
    }
}
MU_INLINE uint32_t mu_kdtree3__build_range(mu_kdtree3 *t,uint32_t first,uint32_t count)
{
    uint32_t ni=t->node_count++,i;mu_kdtree_node *n=&t->nodes[ni];
    float mn[3],mx[3];
    for(i=0;i<3u;++i){mn[i]=FLT_MAX;mx[i]=-FLT_MAX;}
    for(i=0;i<count;++i)
    {
        uint32_t id=t->indices[first+i];float p[3]={t->xs[id],t->ys[id],t->zs[id]};uint32_t k;
        for(k=0;k<3u;++k){if(p[k]<mn[k])mn[k]=p[k];if(p[k]>mx[k])mx[k]=p[k];}
    }
    for(i=0;i<3u;++i){n->bounds.min[i]=mn[i];n->bounds.max[i]=mx[i];}
    if(count<=MU_KDTREE_LEAF_SIZE){n->a=first;n->b=MU_KDTREE_LEAF_BIT|(count&MU_KDTREE_VAL_MASK);return ni;}
    {
        int axis=(mx[1]-mn[1]>mx[0]-mn[0])?1:0;
        if(mx[2]-mn[2]>mx[axis]-mn[axis])axis=2;
        uint32_t mid=first+count/2u, right;
        mu_kdtree3__select(t,first,count,mid,axis);
        n->a=mu_kdtree3__build_range(t,first,mid-first);
        right=mu_kdtree3__build_range(t,mid,first+count-mid);
        n->b=(((uint32_t)axis&3u)<<MU_KDTREE_AXIS_SHIFT)|(right&MU_KDTREE_VAL_MASK);
    }
    return ni;
}
MU_INLINE int mu_kdtree3_build(mu_kdtree3 *t,const float *xs,const float *ys,
                                const float *zs,uint32_t count)
{
    uint32_t i;
    if(!t)return 0;
    mu_kdtree3_destroy(t);
    if(!count)return 1;
    if(!xs||!ys||!zs||count>0x10000000u)return 0;
    for(i=0;i<count;++i)if(!isfinite(xs[i])||!isfinite(ys[i])||!isfinite(zs[i]))return 0;
    t->node_capacity=count*2u-1u;
    if(!mu_kdtree3__count_fits(t->node_capacity,sizeof *t->nodes)||
       !mu_kdtree3__count_fits(count,sizeof *t->indices)){mu_kdtree3_init(t);return 0;}
    t->nodes=(mu_kdtree_node *)MU_CACHE_ALIGNED_MALLOC((size_t)t->node_capacity*sizeof *t->nodes);
    t->indices=(uint32_t *)MU_CACHE_ALIGNED_MALLOC((size_t)count*sizeof *t->indices);
    if(!t->nodes||!t->indices){mu_kdtree3_destroy(t);return 0;}
    t->xs=xs;t->ys=ys;t->zs=zs;t->count=count;
    for(i=0;i<count;++i)t->indices[i]=i;
    (void)mu_kdtree3__build_range(t,0u,count);
    return 1;
}
MU_INLINE uint32_t mu_kdtree3_query_aabb(const mu_kdtree3 *t,const mu_aabb *q,
                                         uint32_t *out,uint32_t cap,int *overflow)
{
    uint32_t stack[MU_KDTREE_STACK_CAP],sp=0,total=0;if(overflow)*overflow=0;
    if(!t||!t->node_count||!q)return 0;
    stack[sp++]=0;
    while(sp)
    {
        const mu_kdtree_node *n=&t->nodes[stack[--sp]];uint32_t i;
        if(!mu_aabb_intersects_aabb(&n->bounds,q))continue;
        if(n->b&MU_KDTREE_LEAF_BIT)
        {
            uint32_t cnt=n->b&MU_KDTREE_VAL_MASK;
            for(i=0;i<cnt;++i){uint32_t id=t->indices[n->a+i];if(t->xs[id]>=q->min[0]&&t->xs[id]<=q->max[0]&&t->ys[id]>=q->min[1]&&t->ys[id]<=q->max[1]&&t->zs[id]>=q->min[2]&&t->zs[id]<=q->max[2]){if(total<cap&&out)out[total]=id;else if(overflow)*overflow=1;++total;}}
        }
        else {uint32_t r=n->b&MU_KDTREE_VAL_MASK;if(sp+2u>MU_KDTREE_STACK_CAP){if(overflow)*overflow=1;return total;}stack[sp++]=n->a;stack[sp++]=r;}
    }
    return total;
}
MU_INLINE float mu_kdtree3__box_dist(const mu_aabb *b,const float p[3]){return mu_aabb3_distance_sq(b,p);}
MU_INLINE mu_kdtree_nearest mu_kdtree3_nearest(const mu_kdtree3 *t,const float p[3])
{
    mu_kdtree_nearest best;uint32_t stack[MU_KDTREE_STACK_CAP],sp=0;
    best.found=false;best.id=0;best.distance_sq=FLT_MAX;
    if(!t||!t->node_count||!p||!isfinite(p[0])||!isfinite(p[1])||!isfinite(p[2]))return best;
    stack[sp++]=0;
    while(sp)
    {
        uint32_t ni=stack[--sp],i;const mu_kdtree_node *n=&t->nodes[ni];
        if(mu_kdtree3__box_dist(&n->bounds,p)>best.distance_sq)continue;
        if(n->b&MU_KDTREE_LEAF_BIT)
        {
            uint32_t cnt=n->b&MU_KDTREE_VAL_MASK;
            for(i=0;i<cnt;++i){uint32_t id=t->indices[n->a+i];float x=t->xs[id]-p[0],y=t->ys[id]-p[1],z=t->zs[id]-p[2],d=x*x+y*y+z*z;if(d<best.distance_sq){best.found=true;best.id=id;best.distance_sq=d;}}
        }
        else
        {
            uint32_t ri=n->b&MU_KDTREE_VAL_MASK;
            const mu_kdtree_node *l=&t->nodes[n->a],*r=&t->nodes[ri];
            float dl=mu_kdtree3__box_dist(&l->bounds,p),dr=mu_kdtree3__box_dist(&r->bounds,p);
            if(sp+2u>MU_KDTREE_STACK_CAP)break;
            if(dl<dr){if(dr<=best.distance_sq)stack[sp++]=ri;if(dl<=best.distance_sq)stack[sp++]=n->a;}
            else {if(dl<=best.distance_sq)stack[sp++]=n->a;if(dr<=best.distance_sq)stack[sp++]=ri;}
        }
    }
    return best;
}
MU_END_EXTERN_C
#endif
