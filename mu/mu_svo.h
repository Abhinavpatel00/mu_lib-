#pragma once
#ifndef MU_SVO_H
#define MU_SVO_H

/* Static sparse voxel octree over occupied 8^3 bricks. The input brick keys
 * and masks come from mu_sparse_voxel_grid3; the octree copies the masks and
 * builds a flat level-aware tree with child masks + contiguous child ranges.
 * Depth 0 is the root, depth 10 addresses a leaf brick. No per-node pointers. */
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "mu_sparse_voxel_grid.h"
MU_BEGIN_EXTERN_C
#define MU_SVO3_DEPTH 10u
typedef struct mu_svo3_node
{
    uint32_t child_base;  /* internal: nodes; leaf level: brick_base */
    uint8_t child_mask;
    uint8_t leaf;
    uint16_t reserved;
} mu_svo3_node;
typedef struct mu_svo3
{
    mu_svo3_node *nodes;
    uint64_t *brick_bits;
    int32_t origin_brick[3];
    uint32_t brick_count,node_count,voxel_count;
} mu_svo3;
MU_INLINE int mu_svo3__count_fits(uint64_t n,size_t es)
{ uint64_t m=(uint64_t)(size_t)-1;return n==0u||n<=m/(uint64_t)es; }
MU_INLINE void mu_svo3_init(mu_svo3 *s){if(s)memset(s,0,sizeof *s);}
MU_INLINE void mu_svo3_destroy(mu_svo3 *s){if(s){MU_FREE(s->nodes);MU_FREE(s->brick_bits);memset(s,0,sizeof *s);}}
MU_INLINE uint32_t mu_svo3__pop8(uint8_t m)
{ m=(uint8_t)(m-((m>>1)&0x55u));m=(uint8_t)((m&0x33u)+((m>>2)&0x33u));return (uint32_t)((m+(m>>4))&0x0Fu); }
MU_INLINE uint32_t mu_svo3__rank(uint8_t mask,uint32_t oct)
{ uint8_t below=(uint8_t)(mask&((1u<<oct)-1u));return mu_svo3__pop8(below); }
MU_INLINE uint32_t mu_svo3__prefix_count(const uint32_t *keys,uint32_t n,uint32_t depth)
{
    uint32_t i,count=0,shift=3u*(MU_SVO3_DEPTH-depth),prev=UINT32_MAX;
    for(i=0;i<n;++i){uint32_t p=keys[i]>>shift;if(i==0u||p!=prev){++count;prev=p;}}
    return count;
}
MU_INLINE void mu_svo3__build_node(mu_svo3 *s,const uint32_t *keys,uint32_t ni,
                                    uint32_t depth,uint32_t first,uint32_t count)
{
    uint32_t shift=3u*(MU_SVO3_DEPTH-1u-depth),i,groups=0;
    uint8_t mask=0;
    for(i=0;i<count;)
    {
        uint32_t oct=(keys[first+i]>>shift)&7u,j=i+1u;
        while(j<count&&((keys[first+j]>>shift)&7u)==oct)++j;
        mask|=(uint8_t)(1u<<oct);++groups;i=j;
    }
    s->nodes[ni].child_mask=mask;
    if(depth==MU_SVO3_DEPTH-1u)
    { s->nodes[ni].leaf=1u;s->nodes[ni].child_base=first;return; }
    s->nodes[ni].leaf=0u;s->nodes[ni].child_base=s->node_count;s->node_count+=groups;
    {
        uint32_t child=0;
        for(i=0;i<count;)
        {
            uint32_t oct=(keys[first+i]>>shift)&7u,j=i+1u;
            while(j<count&&((keys[first+j]>>shift)&7u)==oct)++j;
            mu_svo3__build_node(s,keys,s->nodes[ni].child_base+child,depth+1u,first+i,j-i);
            ++child;i=j;
        }
    }
}
MU_INLINE int mu_svo3_build(mu_svo3 *s,const mu_sparse_voxel_grid3 *grid)
{
    uint64_t node_count=0;uint32_t d;
    if(!s)return 0;
    mu_svo3_destroy(s);
    if(!grid)return 0;
    if(!grid->brick_count)return 1;
    for(d=0;d<MU_SVO3_DEPTH;++d)node_count+=mu_svo3__prefix_count(grid->keys,grid->brick_count,d);
    if(node_count>UINT32_MAX||!mu_svo3__count_fits(node_count,sizeof *s->nodes)||
       !mu_svo3__count_fits(grid->brick_count,
           MU_SPARSE_VOXEL_BRICK_WORDS*sizeof(uint64_t)))return 0;
    s->nodes=(mu_svo3_node *)MU_MALLOC((size_t)node_count*sizeof *s->nodes);
    s->brick_bits=(uint64_t *)MU_MALLOC((size_t)grid->brick_count*MU_SPARSE_VOXEL_BRICK_WORDS*sizeof *s->brick_bits);
    if(!s->nodes||!s->brick_bits){mu_svo3_destroy(s);return 0;}
    memcpy(s->brick_bits,grid->bits,(size_t)grid->brick_count*MU_SPARSE_VOXEL_BRICK_WORDS*sizeof *s->brick_bits);
    s->brick_count=grid->brick_count;s->voxel_count=grid->voxel_count;
    memcpy(s->origin_brick,grid->origin_brick,sizeof s->origin_brick);
    s->node_count=1u;
    mu_svo3__build_node(s,grid->keys,0u,0u,0u,grid->brick_count);
    return 1;
}
MU_INLINE int mu_svo3_region_occupied(const mu_svo3 *s,uint32_t bx,uint32_t by,
                                       uint32_t bz,uint32_t depth)
{
    uint32_t key,ni=0,d;if(!s||!s->node_count||depth>MU_SVO3_DEPTH||bx>=1024u||by>=1024u||bz>=1024u)return 0;
    key=mu_morton3d_encode((uint16_t)bx,(uint16_t)by,(uint16_t)bz);
    for(d=0;d<depth;++d)
    {
        uint32_t oct=(key>>(3u*(MU_SVO3_DEPTH-1u-d)))&7u;const mu_svo3_node *n=&s->nodes[ni];
        if(!(n->child_mask&(1u<<oct)))return 0;
        if(d+1u==depth)return 1;
        if(n->leaf)return 0;
        ni=n->child_base+mu_svo3__rank(n->child_mask,oct);
    }
    return 1;
}
MU_INLINE int mu_svo3_contains(const mu_svo3 *s,int32_t x,int32_t y,int32_t z)
{
    int64_t bx,by,bz;uint32_t key,ni=0,d,brick,local;
    if(!s||!s->brick_count)return 0;
    bx=(int64_t)mu_sparse_voxel_grid3__floor_div8(x)-s->origin_brick[0];
    by=(int64_t)mu_sparse_voxel_grid3__floor_div8(y)-s->origin_brick[1];
    bz=(int64_t)mu_sparse_voxel_grid3__floor_div8(z)-s->origin_brick[2];
    if(bx<0||by<0||bz<0||bx>=1024||by>=1024||bz>=1024)return 0;
    key=mu_morton3d_encode((uint16_t)bx,(uint16_t)by,(uint16_t)bz);
    for(d=0;d<MU_SVO3_DEPTH;++d)
    {
        uint32_t oct=(key>>(3u*(MU_SVO3_DEPTH-1u-d)))&7u;
        const mu_svo3_node *n=&s->nodes[ni];
        if(!(n->child_mask&(1u<<oct)))return 0;
        if(d+1u==MU_SVO3_DEPTH)
        { brick=n->child_base+mu_svo3__rank(n->child_mask,oct);break; }
        if(n->leaf)return 0;
        ni=n->child_base+mu_svo3__rank(n->child_mask,oct);
    }
    local=mu_sparse_voxel_grid3__local(x,y,z);
    return (int)((s->brick_bits[(size_t)brick*MU_SPARSE_VOXEL_BRICK_WORDS+(local>>6)]>>(local&63u))&1u);
}
MU_END_EXTERN_C
#endif
