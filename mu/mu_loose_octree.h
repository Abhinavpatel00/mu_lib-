#pragma once
#ifndef MU_LOOSE_OCTREE_H
#define MU_LOOSE_OCTREE_H

/* Static loose octree over AABBs. Objects are stored once: each node owns a
 * contiguous resident-ID range and up to eight child indices. Children are
 * selected by object center and used only when the entire AABB fits their loose
 * bounds. The 1.0..2.0 looseness factor trades overlap for fewer relocations in
 * dynamic variants; this immutable bulk form is useful for spatial queries. */
#include <float.h>
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "mu_geom.h"
MU_BEGIN_EXTERN_C
#define MU_LOOSE_OCTREE_MAX_DEPTH 16u
#define MU_LOOSE_OCTREE_LEAF_SIZE 8u
#define MU_LOOSE_OCTREE_STACK_CAP 128u
typedef struct mu_loose_octree_node
{
    mu_aabb bounds;
    float center[3],half;
    uint32_t first,count,child[8];
    uint8_t child_mask,depth;
    uint16_t reserved;
} mu_loose_octree_node;
typedef struct mu_loose_octree3
{
    mu_loose_octree_node *nodes;
    uint32_t *items,*scratch;
    const mu_aabb *bounds;
    uint32_t count,node_count,node_capacity,leaf_size;
    float looseness;
} mu_loose_octree3;

MU_INLINE int mu_loose_octree3__count_fits(uint64_t n,size_t element_size)
{ uint64_t max=(uint64_t)(size_t)-1;return n==0u||n<=max/(uint64_t)element_size; }
MU_INLINE void mu_loose_octree3_init(mu_loose_octree3 *t){if(t)memset(t,0,sizeof *t);}
MU_INLINE void mu_loose_octree3_destroy(mu_loose_octree3 *t){if(t){MU_FREE(t->nodes);MU_FREE(t->items);MU_FREE(t->scratch);memset(t,0,sizeof *t);}}
MU_INLINE uint32_t mu_loose_octree3__build(mu_loose_octree3 *t,uint32_t first,uint32_t count,
                                            const float center[3],float half,uint32_t depth)
{
    uint32_t ni=t->node_count++,i,counts[9]={0},starts[9],cursor[9],nonempty=0;
    mu_loose_octree_node *node=&t->nodes[ni];
    for(i=0;i<3u;++i){node->center[i]=center[i];node->bounds.min[i]=center[i]-half*t->looseness;node->bounds.max[i]=center[i]+half*t->looseness;}
    node->half=half;node->depth=(uint8_t)depth;node->first=first;node->count=count;node->child_mask=0;
    for(i=0;i<8u;++i)node->child[i]=UINT32_MAX;
    if(count<=t->leaf_size||depth>=MU_LOOSE_OCTREE_MAX_DEPTH||!(half>FLT_MIN))return ni;
    for(i=0;i<count;++i)
    {
        uint32_t id=t->items[first+i],oct=0;float c[3];int k;
        for(k=0;k<3;++k)c[k]=t->bounds[id].min[k]*0.5f+t->bounds[id].max[k]*0.5f;
        if(c[0]>=center[0])oct|=1u;
        if(c[1]>=center[1])oct|=2u;
        if(c[2]>=center[2])oct|=4u;
        {
            float ch[3];int fits=1;
            for(k=0;k<3;++k){ch[k]=center[k]+((oct&(1u<<k))?half*0.5f:-half*0.5f);float lo=ch[k]-half*t->looseness*0.5f,hi=ch[k]+half*t->looseness*0.5f;if(t->bounds[id].min[k]<lo||t->bounds[id].max[k]>hi)fits=0;}
            ++counts[fits?oct+1u:0u];
        }
    }
    for(i=1;i<9u;++i)if(counts[i])++nonempty;
    /* Avoid unary chains: splitting is worthwhile only with >=2 occupied
     * child cells; otherwise keep all objects resident in this node. */
    if(nonempty<2u)return ni;
    starts[0]=first;for(i=1;i<9u;++i)starts[i]=starts[i-1u]+counts[i-1u];
    for(i=0;i<9u;++i)cursor[i]=starts[i];
    for(i=0;i<count;++i)
    {
        uint32_t id=t->items[first+i],oct=0,cat;float c[3],ch[3];int k,fits=1;
        for(k=0;k<3;++k)c[k]=t->bounds[id].min[k]*0.5f+t->bounds[id].max[k]*0.5f;
        if(c[0]>=center[0])oct|=1u;
        if(c[1]>=center[1])oct|=2u;
        if(c[2]>=center[2])oct|=4u;
        for(k=0;k<3;++k){ch[k]=center[k]+((oct&(1u<<k))?half*0.5f:-half*0.5f);if(t->bounds[id].min[k]<ch[k]-half*t->looseness*0.5f||t->bounds[id].max[k]>ch[k]+half*t->looseness*0.5f)fits=0;}
        cat=fits?oct+1u:0u;t->scratch[cursor[cat]++]=id;
    }
    memcpy(t->items+first,t->scratch+first,(size_t)count*sizeof *t->items);
    node->first=starts[0];node->count=counts[0];
    for(i=0;i<8u;++i)if(counts[i+1u])
    {
        float cc[3];int k;uint32_t child;
        for(k=0;k<3;++k)cc[k]=center[k]+((i&(1u<<k))?half*0.5f:-half*0.5f);
        child=mu_loose_octree3__build(t,starts[i+1u],counts[i+1u],cc,half*0.5f,depth+1u);
        node=&t->nodes[ni];node->child[i]=child;node->child_mask|=(uint8_t)(1u<<i);
    }
    return ni;
}
MU_INLINE int mu_loose_octree3_build(mu_loose_octree3 *t,const mu_aabb *bounds,
                                      uint32_t count,uint32_t leaf_size,float looseness)
{
    mu_aabb all;float center[3],half=0.0f;uint32_t i,k;
    if(!t)return 0;
    mu_loose_octree3_destroy(t);
    if(!count)return 1;
    if(!bounds||count>0x3FFFFFFFu||!(looseness>=1.0f&&looseness<=2.0f)||!isfinite(looseness))return 0;
    mu_aabb_empty(&all);
    for(i=0;i<count;++i)for(k=0;k<3u;++k){if(!isfinite(bounds[i].min[k])||!isfinite(bounds[i].max[k])||bounds[i].min[k]>bounds[i].max[k])return 0;if(bounds[i].min[k]<all.min[k])all.min[k]=bounds[i].min[k];if(bounds[i].max[k]>all.max[k])all.max[k]=bounds[i].max[k];}
    for(k=0;k<3u;++k){center[k]=all.min[k]*0.5f+all.max[k]*0.5f;{float h=(all.max[k]-all.min[k])*0.5f;if(h>half)half=h;}}
    if(!(half>0.0f))half=1.0f;
    if(half>FLT_MAX*0.25f)return 0;
    t->node_capacity=count*2u-1u;t->leaf_size=leaf_size?leaf_size:MU_LOOSE_OCTREE_LEAF_SIZE;t->looseness=looseness;t->bounds=bounds;t->count=count;
    if(!mu_loose_octree3__count_fits(t->node_capacity,sizeof *t->nodes)||
       !mu_loose_octree3__count_fits(count,sizeof *t->items)){mu_loose_octree3_init(t);return 0;}
    t->nodes=(mu_loose_octree_node *)MU_MALLOC((size_t)t->node_capacity*sizeof *t->nodes);
    t->items=(uint32_t *)MU_MALLOC((size_t)count*sizeof *t->items);t->scratch=(uint32_t *)MU_MALLOC((size_t)count*sizeof *t->scratch);
    if(!t->nodes||!t->items||!t->scratch){mu_loose_octree3_destroy(t);return 0;}
    for(i=0;i<count;++i)t->items[i]=i;
    (void)mu_loose_octree3__build(t,0,count,center,half,0);
    return 1;
}
MU_INLINE uint32_t mu_loose_octree3_query_aabb(const mu_loose_octree3 *t,const mu_aabb *q,
                                                uint32_t *out,uint32_t cap,int *overflow)
{
    uint32_t stack[MU_LOOSE_OCTREE_STACK_CAP],sp=0,total=0;if(overflow)*overflow=0;
    if(!t||!t->node_count||!q)return 0;
    stack[sp++]=0;
    while(sp)
    {
        const mu_loose_octree_node *n=&t->nodes[stack[--sp]];uint32_t i;
        if(!mu_aabb_intersects_aabb(&n->bounds,q))continue;
        for(i=0;i<n->count;++i){uint32_t id=t->items[n->first+i];if(mu_aabb_intersects_aabb(&t->bounds[id],q)){if(total<cap&&out)out[total]=id;else if(overflow)*overflow=1;++total;}}
        for(i=0;i<8u;++i)if(n->child_mask&(1u<<i)){if(sp>=MU_LOOSE_OCTREE_STACK_CAP){if(overflow)*overflow=1;return total;}stack[sp++]=n->child[i];}
    }
    return total;
}
MU_END_EXTERN_C
#endif
