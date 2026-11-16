#pragma once
#ifndef MU_RTREE_H
#define MU_RTREE_H

/* Static bulk-loaded 3D R-tree for AABB range queries. STR-like Morton order
 * groups nearby object bounds into compact fanout-8 nodes. Every node is a
 * 32-byte cache record; sibling ranges are contiguous. Input bounds are borrowed,
 * while the sorted item permutation and flat node array are owned. */
#include <float.h>
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "mu_fast_codec.h"
#include "mu_geom.h"
MU_BEGIN_EXTERN_C
#ifndef MU_RTREE_FANOUT
# define MU_RTREE_FANOUT 8u
#endif
#define MU_RTREE_STACK_CAP 64u
typedef struct mu_rtree_node
{
    mu_aabb bounds;
    uint32_t first;
    uint8_t count,leaf;
    uint16_t reserved;
} mu_rtree_node;
MU_STATIC_ASSERT(sizeof(mu_rtree_node)==32,"R-tree node must be 32 bytes");
typedef struct mu_rtree3
{
    mu_rtree_node *nodes;
    uint32_t *items;
    const mu_aabb *bounds;
    uint32_t item_count,node_count,root;
} mu_rtree3;

MU_INLINE int mu_rtree3__count_fits(uint64_t n,size_t element_size)
{ uint64_t max=(uint64_t)(size_t)-1;return n==0u||n<=max/(uint64_t)element_size; }
MU_INLINE void mu_rtree3_init(mu_rtree3 *t){if(t)memset(t,0,sizeof *t);}
MU_INLINE void mu_rtree3_destroy(mu_rtree3 *t){if(t){MU_FREE(t->nodes);MU_FREE(t->items);memset(t,0,sizeof *t);}}
MU_INLINE void mu_rtree3__radix(uint64_t *a,uint64_t *tmp,uint32_t n)
{
    uint32_t pass;uint64_t *src=a,*dst=tmp;
    for(pass=0;pass<8u;++pass)
    {
        uint32_t h[256]={0},off[256],i,sum=0,shift=pass*8u;
        for(i=0;i<n;++i)++h[(uint32_t)((src[i]>>shift)&255u)];
        for(i=0;i<256u;++i){off[i]=sum;sum+=h[i];}
        for(i=0;i<n;++i){uint32_t b=(uint32_t)((src[i]>>shift)&255u);dst[off[b]++]=src[i];}
        {uint64_t *p=src;src=dst;dst=p;}
    }
    if(src!=a)memcpy(a,src,(size_t)n*sizeof *a);
}
MU_INLINE int mu_rtree3_build(mu_rtree3 *t,const mu_aabb *bounds,
                               uint32_t count,uint32_t leaf_size)
{
    uint64_t *records=NULL,*scratch=NULL;
    uint32_t *items=NULL;mu_rtree_node *nodes=NULL;
    float cmin[3]={FLT_MAX,FLT_MAX,FLT_MAX},cmax[3]={-FLT_MAX,-FLT_MAX,-FLT_MAX};
    uint64_t node_cap=0;uint32_t i,leaves,cur_start,cur_count,next_start;
    if(!t)return 0;
    mu_rtree3_destroy(t);
    if(!count)return 1;
    if(!bounds||count>0x40000000u)return 0;
    if(!leaf_size)leaf_size=MU_RTREE_FANOUT;
    if(leaf_size>MU_RTREE_FANOUT)leaf_size=MU_RTREE_FANOUT;
    for(i=0;i<count;++i)
    {
        int k;const mu_aabb *b=&bounds[i];
        for(k=0;k<3;++k)if(!isfinite(b->min[k])||!isfinite(b->max[k])||b->min[k]>b->max[k])return 0;
        for(k=0;k<3;++k){float c=b->min[k]*0.5f+b->max[k]*0.5f;if(c<cmin[k])cmin[k]=c;if(c>cmax[k])cmax[k]=c;}
    }
    leaves=(count+leaf_size-1u)/leaf_size;node_cap=leaves;
    {uint32_t n=leaves;while(n>1u){n=(n+MU_RTREE_FANOUT-1u)/MU_RTREE_FANOUT;node_cap+=n;}}
    if(node_cap>UINT32_MAX||!mu_rtree3__count_fits(node_cap,sizeof *nodes)||
       !mu_rtree3__count_fits(count,sizeof *records)||
       !mu_rtree3__count_fits(count,sizeof *items))return 0;
    records=(uint64_t *)MU_MALLOC((size_t)count*sizeof *records);
    scratch=(uint64_t *)MU_MALLOC((size_t)count*sizeof *scratch);
    items=(uint32_t *)MU_MALLOC((size_t)count*sizeof *items);
    nodes=(mu_rtree_node *)MU_MALLOC((size_t)node_cap*sizeof *nodes);
    if(!records||!scratch||!items||!nodes)goto fail;
    for(i=0;i<count;++i)
    {
        uint16_t q[3];int k;
        for(k=0;k<3;++k)
        {
            float c=bounds[i].min[k]*0.5f+bounds[i].max[k]*0.5f;
            double ext=(double)cmax[k]-cmin[k],u=ext>0.0?((double)c-cmin[k])/ext:0.5;
            if(u<0.0)u=0.0;
            if(u>1.0)u=1.0;
            q[k]=(uint16_t)(u*1023.0+0.5);
        }
        records[i]=((uint64_t)mu_morton3d_encode(q[0],q[1],q[2])<<32)|i;
    }
    mu_rtree3__radix(records,scratch,count);
    for(i=0;i<count;++i)items[i]=(uint32_t)records[i];
    cur_start=0;cur_count=leaves;
    for(i=0;i<leaves;++i)
    {
        uint32_t first=i*leaf_size,n=count-first;if(n>leaf_size)n=leaf_size;
        uint32_t j,k;mu_aabb *b=&nodes[i].bounds;
        *b=bounds[items[first]];
        for(j=1;j<n;++j)for(k=0;k<3u;++k){if(bounds[items[first+j]].min[k]<b->min[k])b->min[k]=bounds[items[first+j]].min[k];if(bounds[items[first+j]].max[k]>b->max[k])b->max[k]=bounds[items[first+j]].max[k];}
        nodes[i].first=first;nodes[i].count=(uint8_t)n;nodes[i].leaf=1u;
    }
    next_start=leaves;
    while(cur_count>1u)
    {
        uint32_t pcount=(cur_count+MU_RTREE_FANOUT-1u)/MU_RTREE_FANOUT,p;
        for(p=0;p<pcount;++p)
        {
            uint32_t first=cur_start+p*MU_RTREE_FANOUT,n=cur_count-p*MU_RTREE_FANOUT,j,k;
            if(n>MU_RTREE_FANOUT)n=MU_RTREE_FANOUT;
            nodes[next_start+p].bounds=nodes[first].bounds;
            for(j=1;j<n;++j)for(k=0;k<3u;++k){if(nodes[first+j].bounds.min[k]<nodes[next_start+p].bounds.min[k])nodes[next_start+p].bounds.min[k]=nodes[first+j].bounds.min[k];if(nodes[first+j].bounds.max[k]>nodes[next_start+p].bounds.max[k])nodes[next_start+p].bounds.max[k]=nodes[first+j].bounds.max[k];}
            nodes[next_start+p].first=first;nodes[next_start+p].count=(uint8_t)n;nodes[next_start+p].leaf=0u;
        }
        cur_start=next_start;cur_count=pcount;next_start+=pcount;
    }
    t->nodes=nodes;t->items=items;t->bounds=bounds;t->item_count=count;t->node_count=(uint32_t)node_cap;t->root=cur_start;
    MU_FREE(records);MU_FREE(scratch);return 1;
fail:
    MU_FREE(records);MU_FREE(scratch);MU_FREE(items);MU_FREE(nodes);return 0;
}
MU_INLINE uint32_t mu_rtree3_query_aabb(const mu_rtree3 *t,const mu_aabb *q,
                                         uint32_t *out,uint32_t cap,int *overflow)
{
    uint32_t stack[MU_RTREE_STACK_CAP],sp=0,total=0;if(overflow)*overflow=0;
    if(!t||!t->node_count||!q)return 0;
    stack[sp++]=t->root;
    while(sp)
    {
        const mu_rtree_node *n=&t->nodes[stack[--sp]];uint32_t i;
        if(!mu_aabb_intersects_aabb(&n->bounds,q))continue;
        if(n->leaf)
        {
            for(i=0;i<n->count;++i){uint32_t id=t->items[n->first+i];if(mu_aabb_intersects_aabb(&t->bounds[id],q)){if(total<cap&&out)out[total]=id;else if(overflow)*overflow=1;++total;}}
        }
        else {if(sp+n->count>MU_RTREE_STACK_CAP){if(overflow)*overflow=1;return total;}for(i=0;i<n->count;++i)stack[sp++]=n->first+i;}
    }
    return total;
}
MU_END_EXTERN_C
#endif
