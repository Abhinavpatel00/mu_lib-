#pragma once
#ifndef MU_BVH_H
#define MU_BVH_H

/* mu_bvh.h — static, flattened 3D bounding-volume hierarchy.
 *
 * Builds a binned-SAH BVH over borrowed AABBs, stores nodes in a contiguous
 * 32-byte preorder array, and traverses with a small explicit stack. Queries
 * allocate nothing. Good fit for mostly-static scene bounds, ray picking, and
 * AABB candidate queries. This is not a dynamic tree or a triangle-mesh BVH.
 *
 * Memory ownership: build owns nodes + primitive permutation; `bounds` remains
 * borrowed and must outlive queries. Rebuild after moving/changing primitives.
 */

#include <float.h>
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "mu_geom.h"

MU_BEGIN_EXTERN_C

#ifndef MU_BVH_SAH_BINS
#  define MU_BVH_SAH_BINS 12u
#endif
#ifndef MU_BVH_DEFAULT_LEAF_SIZE
#  define MU_BVH_DEFAULT_LEAF_SIZE 4u
#endif
#define MU_BVH_LEAF_BIT 0x80000000u
#define MU_BVH_STACK_CAP 128u

typedef struct mu_bvh_node
{
    mu_aabb bounds;       /* 24 B */
    uint32_t a;           /* leaf: LEAF_BIT | first; internal: left child */
    uint32_t b;           /* leaf: primitive count; internal: right child */
} mu_bvh_node;

MU_STATIC_ASSERT(sizeof(mu_bvh_node)==32,"BVH node must be one 32-byte cache record");

typedef struct mu_bvh
{
    mu_bvh_node *nodes;
    uint32_t *indices;          /* leaf ranges into original bounds[] */
    const mu_aabb *bounds;      /* borrowed input */
    uint32_t primitive_count;
    uint32_t node_count;
    uint32_t node_capacity;
    uint32_t leaf_size;
} mu_bvh;

typedef struct mu_bvh_hit
{
    bool hit;
    uint32_t primitive;
    float t;                    /* ray parameter, not necessarily distance */
} mu_bvh_hit;

MU_INLINE void mu_bvh_init(mu_bvh *b)
{
    if (!b) return;
    memset(b,0,sizeof *b);
}

MU_INLINE void mu_bvh_destroy(mu_bvh *b)
{
    if (!b) return;
    MU_CACHE_ALIGNED_FREE(b->nodes);
    MU_FREE(b->indices);
    memset(b,0,sizeof *b);
}

MU_INLINE int mu_bvh__valid_aabb(const mu_aabb *b)
{
    int k;
    if (!b) return 0;
    for (k=0;k<3;++k)
        if (!isfinite(b->min[k]) || !isfinite(b->max[k]) || b->min[k]>b->max[k])
            return 0;
    return 1;
}

MU_INLINE void mu_bvh__merge(mu_aabb *dst,const mu_aabb *a,const mu_aabb *b)
{
    int k;
    for(k=0;k<3;++k)
    { dst->min[k]=a->min[k]<b->min[k]?a->min[k]:b->min[k];
      dst->max[k]=a->max[k]>b->max[k]?a->max[k]:b->max[k]; }
}

MU_INLINE double mu_bvh__area(const mu_aabb *b)
{
    double x=(double)b->max[0]-b->min[0];
    double y=(double)b->max[1]-b->min[1];
    double z=(double)b->max[2]-b->min[2];
    return 2.0*(x*y+y*z+z*x);
}

MU_INLINE float mu_bvh__centroid(const mu_aabb *b,int axis)
{
    return b->min[axis]*0.5f+b->max[axis]*0.5f;
}

MU_INLINE int mu_bvh__count_fits(uint64_t n,size_t element_size)
{
    uint64_t max=(uint64_t)(size_t)-1;
    return n==0u || n<=max/(uint64_t)element_size;
}

MU_INLINE uint32_t mu_bvh__bin(float x,float lo,float inv_extent)
{
    int bin=(int)((x-lo)*inv_extent*(float)MU_BVH_SAH_BINS);
    if(bin<0)bin=0;
    if(bin>=(int)MU_BVH_SAH_BINS)bin=(int)MU_BVH_SAH_BINS-1;
    return (uint32_t)bin;
}

/* In-place Hoare partition around the median item centroid; duplicates split
 * evenly, so even coincident centroids cannot create a linear-depth tree. */
MU_INLINE uint32_t mu_bvh__median_partition(mu_bvh *b,uint32_t first,
                                            uint32_t count,int axis)
{
    uint32_t lo=first,hi=first+count-1u;
    float pivot=mu_bvh__centroid(&b->bounds[b->indices[first+count/2u]],axis);
    while(lo<=hi)
    {
        while(lo<=hi && mu_bvh__centroid(&b->bounds[b->indices[lo]],axis)<pivot)++lo;
        while(lo<=hi && mu_bvh__centroid(&b->bounds[b->indices[hi]],axis)>pivot)
        { if(hi==0u)break;--hi; }
        if(lo<=hi)
        {
            uint32_t t=b->indices[lo];b->indices[lo]=b->indices[hi];b->indices[hi]=t;
            ++lo;
            if(hi==0u)break;
            --hi;
        }
    }
    if(lo<=first)lo=first+1u;
    if(lo>=first+count)lo=first+count/2u;
    return lo;
}

MU_INLINE uint32_t mu_bvh__build_range(mu_bvh *b,uint32_t first,uint32_t count,
                                      uint32_t depth)
{
    uint32_t node_index=b->node_count++,i;
    mu_bvh_node *node=&b->nodes[node_index];
    float cmin[3],cmax[3];
    uint32_t best_axis=0,best_split=0,best_left=0;
    double best_cost=DBL_MAX;
    int have_split=0,axis;

    node->bounds=b->bounds[b->indices[first]];
    for(i=0;i<3;++i)
    { cmin[i]=FLT_MAX;cmax[i]=-FLT_MAX; }
    for(i=0;i<count;++i)
    {
        const mu_aabb *a=&b->bounds[b->indices[first+i]];
        int k;
        if(i)mu_bvh__merge(&node->bounds,&node->bounds,a);
        for(k=0;k<3;++k)
        {
            float c=mu_bvh__centroid(a,k);
            if(c<cmin[k])cmin[k]=c;
            if(c>cmax[k])cmax[k]=c;
        }
    }
    if(count<=b->leaf_size)
    {
        node->a=MU_BVH_LEAF_BIT|first;node->b=count;
        return node_index;
    }

    /* 12-bin SAH: skip completely at depth >= 24 where balanced cut overrides it. */
    if(depth<24u)for(axis=0;axis<3;++axis)
    {
        float extent=cmax[axis]-cmin[axis],inv;
        uint32_t bin_count[MU_BVH_SAH_BINS];
        mu_aabb bin_bounds[MU_BVH_SAH_BINS];
        uint32_t left_count[MU_BVH_SAH_BINS-1u],right_count[MU_BVH_SAH_BINS-1u];
        mu_aabb left_bounds[MU_BVH_SAH_BINS-1u],right_bounds[MU_BVH_SAH_BINS-1u];
        if(!(extent>1e-20f)||!isfinite(extent))continue;
        inv=1.0f/extent;
        for(i=0;i<MU_BVH_SAH_BINS;++i)
        { bin_count[i]=0;mu_aabb_empty(&bin_bounds[i]); }
        for(i=0;i<count;++i)
        {
            uint32_t id=b->indices[first+i];
            uint32_t bin=mu_bvh__bin(mu_bvh__centroid(&b->bounds[id],axis),cmin[axis],inv);
            if(!bin_count[bin])bin_bounds[bin]=b->bounds[id];
            else mu_bvh__merge(&bin_bounds[bin],&bin_bounds[bin],&b->bounds[id]);
            ++bin_count[bin];
        }
        {
            mu_aabb acc;uint32_t n=0;
            mu_aabb_empty(&acc);
            for(i=0;i<MU_BVH_SAH_BINS-1u;++i)
            {
                if(bin_count[i])
                { if(!n)acc=bin_bounds[i];else mu_bvh__merge(&acc,&acc,&bin_bounds[i]); }
                n+=bin_count[i];left_count[i]=n;left_bounds[i]=acc;
            }
            n=0;mu_aabb_empty(&acc);
            for(i=MU_BVH_SAH_BINS-1u;i>0u;--i)
            {
                uint32_t j=i-1u;
                if(bin_count[i])
                { if(!n)acc=bin_bounds[i];else mu_bvh__merge(&acc,&acc,&bin_bounds[i]); }
                n+=bin_count[i];right_count[j]=n;right_bounds[j]=acc;
            }
        }
        for(i=0;i<MU_BVH_SAH_BINS-1u;++i)
        {
            double cost;
            if(!left_count[i]||!right_count[i])continue;
            cost=mu_bvh__area(&left_bounds[i])*left_count[i]+
                 mu_bvh__area(&right_bounds[i])*right_count[i];
            if(cost<best_cost)
            { best_cost=cost;best_axis=(uint32_t)axis;best_split=i;have_split=1; }
        }
    }

    /* SAH may choose a highly skewed partition. Force a balanced cut periodically
     * to bound build recursion and traversal stack depth. */
    if(depth>=24u||!have_split)
    { best_axis=(cmax[1]-cmin[1] > cmax[0]-cmin[0])?1u:0u;
      if(cmax[2]-cmin[2]>cmax[best_axis]-cmin[best_axis])best_axis=2u;
      best_left=mu_bvh__median_partition(b,first,count,(int)best_axis); }
    else
    {
        uint32_t left=first,right=first+count;
        float extent=cmax[best_axis]-cmin[best_axis],inv=1.0f/extent;
        while(left<right)
        {
            uint32_t id=b->indices[left];
            uint32_t bin=mu_bvh__bin(mu_bvh__centroid(&b->bounds[id],(int)best_axis),
                                     cmin[best_axis],inv);
            if(bin<=best_split)++left;
            else { --right;b->indices[left]=b->indices[right];b->indices[right]=id; }
        }
        best_left=left;
        if(best_left==first||best_left==first+count)
        { best_axis=(cmax[1]-cmin[1] > cmax[0]-cmin[0])?1u:0u;
          if(cmax[2]-cmin[2]>cmax[best_axis]-cmin[best_axis])best_axis=2u;
          best_left=mu_bvh__median_partition(b,first,count,(int)best_axis); }
    }
    if(best_left<=first||best_left>=first+count)
    { best_left=first+count/2u; }
    node->a=mu_bvh__build_range(b,first,best_left-first,depth+1u);
    node->b=mu_bvh__build_range(b,best_left,first+count-best_left,depth+1u);
    return node_index;
}

/* Rebuild from finite, ordered AABBs. On validation/allocation failure the
 * object is left empty. `max_leaf_size=0` selects the default of four items. */
MU_INLINE int mu_bvh_build(mu_bvh *b,const mu_aabb *bounds,uint32_t count,
                           uint32_t max_leaf_size)
{
    uint32_t i;
    if(!b)return 0;
    mu_bvh_destroy(b);
    if(!count)return 1;
    if(!bounds||count>0x40000000u)return 0;
    for(i=0;i<count;++i)if(!mu_bvh__valid_aabb(&bounds[i]))return 0;
    b->node_capacity=count*2u-1u;
    if(!mu_bvh__count_fits(b->node_capacity,sizeof *b->nodes) ||
       !mu_bvh__count_fits(count,sizeof *b->indices))
    { mu_bvh_destroy(b);return 0; }
    b->nodes=(mu_bvh_node *)MU_CACHE_ALIGNED_MALLOC((size_t)b->node_capacity*sizeof *b->nodes);
    b->indices=(uint32_t *)MU_MALLOC((size_t)count*sizeof *b->indices);
    if(!b->nodes||!b->indices){mu_bvh_destroy(b);return 0;}
    for(i=0;i<count;++i)b->indices[i]=i;
    b->bounds=bounds;b->primitive_count=count;
    b->leaf_size=max_leaf_size?max_leaf_size:MU_BVH_DEFAULT_LEAF_SIZE;
    if(b->leaf_size>128u)b->leaf_size=128u;
    mu_bvh__build_range(b,0u,count,0u);
    return 1;
}

MU_INLINE int mu_bvh__ray_near(const mu_ray *r,const float inv_dir[3],
                                uint32_t parallel,const mu_aabb *b,float *near_t)
{
    float lo=0.0f,hi=FLT_MAX;
    int k;
    for(k=0;k<3;++k)
    {
        float o=r->origin[k];
        if(parallel&(1u<<(uint32_t)k))
        { if(o<b->min[k]||o>b->max[k])return 0; }
        else
        {
            float t0=(b->min[k]-o)*inv_dir[k],t1=(b->max[k]-o)*inv_dir[k];
            if(t0>t1){float t=t0;t0=t1;t1=t;}
            if(t0>lo)lo=t0;
            if(t1<hi)hi=t1;
            if(lo>hi)return 0;
        }
    }
    *near_t=lo;
    return 1;
}

/* AABB range query. Returns total matches even when output capacity is smaller;
 * `overflow` is optional and means some IDs were not written. */
MU_INLINE uint32_t mu_bvh_query_aabb(const mu_bvh *b,const mu_aabb *query,
                                     uint32_t *out,uint32_t capacity,int *overflow)
{
    uint32_t stack[MU_BVH_STACK_CAP],top=0,total=0;
    if(overflow)*overflow=0;
    if(!b||!b->node_count||!mu_bvh__valid_aabb(query))return 0;
    stack[top++]=0u;
    while(top)
    {
        uint32_t ni=stack[--top];
        const mu_bvh_node *n=&b->nodes[ni];
        if(!mu_aabb_intersects_aabb(&n->bounds,query))continue;
        if(n->a&MU_BVH_LEAF_BIT)
        {
            uint32_t first=n->a&~MU_BVH_LEAF_BIT,i;
            for(i=0;i<n->b;++i)
            {
                uint32_t id=b->indices[first+i];
                if(mu_aabb_intersects_aabb(&b->bounds[id],query))
                { if(total<capacity&&out)out[total]=id;else if(overflow)*overflow=1; ++total; }
            }
        }
        else
        {
            if(top+2u>MU_BVH_STACK_CAP){if(overflow)*overflow=1;return total;}
            stack[top++]=n->a;stack[top++]=n->b;
        }
    }
    return total;
}

/* Closest AABB hit along a ray. Rays may start inside bounds (such hits have
 * t=0). The ray direction need not be normalized; returned t is its parameter. */
MU_INLINE mu_bvh_hit mu_bvh_query_ray(const mu_bvh *b,const mu_ray *ray)
{
    mu_bvh_hit hit;
    uint32_t stack_idx[MU_BVH_STACK_CAP],top=0,k,parallel=0;
    float stack_t[MU_BVH_STACK_CAP],inv_dir[3],root_t;
    hit.hit=false;hit.primitive=0u;hit.t=FLT_MAX;
    if(!b||!b->node_count||!ray)return hit;
    for(k=0;k<3u;++k)
    {
        float d=ray->dir[k],inv;
        if(!isfinite(ray->origin[k])||!isfinite(d))return hit;
        if(d==0.0f){parallel|=1u<<k;inv_dir[k]=0.0f;continue;}
        inv=1.0f/d;
        if(!isfinite(inv)){parallel|=1u<<k;inv_dir[k]=0.0f;}
        else inv_dir[k]=inv;
    }
    if(!mu_bvh__ray_near(ray,inv_dir,parallel,&b->nodes[0].bounds,&root_t))return hit;
    stack_idx[top]=0u;stack_t[top]=root_t;++top;
    while(top)
    {
        uint32_t ni;float nt;const mu_bvh_node *n;
        --top;ni=stack_idx[top];nt=stack_t[top];
        if(nt>hit.t)continue;
        n=&b->nodes[ni];
        if(n->a&MU_BVH_LEAF_BIT)
        {
            uint32_t first=n->a&~MU_BVH_LEAF_BIT,i;
            for(i=0;i<n->b;++i)
            {
                uint32_t id=b->indices[first+i];float tn;
                if(mu_bvh__ray_near(ray,inv_dir,parallel,&b->bounds[id],&tn)&&tn<hit.t)
                {hit.hit=true;hit.primitive=id;hit.t=tn;}
            }
        }
        else
        {
            float tl=0.0f,tr=0.0f;
            int hl=mu_bvh__ray_near(ray,inv_dir,parallel,&b->nodes[n->a].bounds,&tl)&&(tl<=hit.t);
            int hr=mu_bvh__ray_near(ray,inv_dir,parallel,&b->nodes[n->b].bounds,&tr)&&(tr<=hit.t);
            if(hl&&hr)
            {
                if(top+2u>MU_BVH_STACK_CAP)break;
                if(tl<tr){stack_idx[top]=n->b;stack_t[top++]=tr;stack_idx[top]=n->a;stack_t[top++]=tl;}
                else {stack_idx[top]=n->a;stack_t[top++]=tl;stack_idx[top]=n->b;stack_t[top++]=tr;}
            }
            else if(hl)
            { if(top+1u>MU_BVH_STACK_CAP)break; stack_idx[top]=n->a;stack_t[top++]=tl; }
            else if(hr)
            { if(top+1u>MU_BVH_STACK_CAP)break; stack_idx[top]=n->b;stack_t[top++]=tr; }
        }
    }
    return hit;
}

MU_END_EXTERN_C
#endif /* MU_BVH_H */
