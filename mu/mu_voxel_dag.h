#pragma once
#ifndef MU_VOXEL_DAG_H
#define MU_VOXEL_DAG_H

/* Static sparse voxel DAG derived from mu_svo3. Identical occupancy tiles and
 * identical same-depth subtrees are hash-consed into shared flat arrays. The
 * tree geometry and source voxel grid must use the supported 10-bit brick
 * Morton domain. */
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "mu_svo.h"
MU_BEGIN_EXTERN_C
typedef struct mu_voxel_dag_node3
{
    uint32_t child[8];
    uint8_t mask,depth,leaf,reserved;
} mu_voxel_dag_node3;
typedef struct mu_voxel_dag3
{
    mu_voxel_dag_node3 *nodes;
    uint64_t *tiles; /* unique occupancy tiles, 8 words each */
    int32_t origin_brick[3];
    uint32_t root,node_count,tile_count,voxel_count;
} mu_voxel_dag3;
typedef struct mu_voxel_dag3__builder
{
    mu_voxel_dag3 *dag;const mu_svo3 *src;
    uint32_t *node_slots,*tile_slots;uint32_t node_slot_cap,tile_slot_cap;
} mu_voxel_dag3__builder;
MU_INLINE uint64_t mu_voxel_dag3__mix(uint64_t x)
{x^=x>>30;x*=UINT64_C(0xbf58476d1ce4e5b9);x^=x>>27;x*=UINT64_C(0x94d049bb133111eb);return x^(x>>31);}
MU_INLINE uint32_t mu_voxel_dag3__hash_tile(const uint64_t *p)
{uint64_t h=UINT64_C(0x9e3779b97f4a7c15);uint32_t i;for(i=0;i<8u;++i)h=mu_voxel_dag3__mix(h^p[i]);return (uint32_t)(h^(h>>32));}
MU_INLINE uint32_t mu_voxel_dag3__intern_tile(mu_voxel_dag3__builder *b,uint32_t src_tile)
{
    const uint64_t *p=b->src->brick_bits+(size_t)src_tile*8u;uint32_t slot=mu_voxel_dag3__hash_tile(p)&(b->tile_slot_cap-1u);
    for(;;){uint32_t id=b->tile_slots[slot];if(!id){id=b->dag->tile_count++;memcpy(b->dag->tiles+(size_t)id*8u,p,8u*sizeof *p);b->tile_slots[slot]=id+1u;return id;}
        --id;if(memcmp(b->dag->tiles+(size_t)id*8u,p,8u*sizeof *p)==0)return id;slot=(slot+1u)&(b->tile_slot_cap-1u);}
}
MU_INLINE uint64_t mu_voxel_dag3__node_hash(uint8_t depth,uint8_t mask,const uint32_t child[8])
{uint64_t h=mu_voxel_dag3__mix(((uint64_t)depth<<8)|mask);uint32_t i;for(i=0;i<8u;++i)if(mask&(1u<<i))h=mu_voxel_dag3__mix(h^((uint64_t)child[i]+UINT64_C(0x9e3779b97f4a7c15)*i));return h;}
MU_INLINE uint32_t mu_voxel_dag3__intern_node(mu_voxel_dag3__builder *b,uint8_t depth,uint8_t mask,const uint32_t child[8])
{
    uint32_t slot=(uint32_t)mu_voxel_dag3__node_hash(depth,mask,child)&(b->node_slot_cap-1u);
    for(;;){uint32_t id=b->node_slots[slot];if(!id){mu_voxel_dag_node3 *n=&b->dag->nodes[b->dag->node_count];uint32_t i;id=b->dag->node_count++;n->depth=depth;n->mask=mask;n->leaf=(uint8_t)(depth==MU_SVO3_DEPTH-1u);n->reserved=0;for(i=0;i<8u;++i)n->child[i]=child[i];b->node_slots[slot]=id+1u;return id;}
        --id;{const mu_voxel_dag_node3 *n=&b->dag->nodes[id];uint32_t i;if(n->depth==depth&&n->mask==mask){for(i=0;i<8u;++i)if((mask&(1u<<i))&&n->child[i]!=child[i])break;if(i==8u)return id;}}
        slot=(slot+1u)&(b->node_slot_cap-1u);}
}
MU_INLINE uint32_t mu_voxel_dag3__convert(mu_voxel_dag3__builder *b,uint32_t src_id,uint32_t depth)
{
    const mu_svo3_node *s=&b->src->nodes[src_id];uint32_t child[8]={0},oct;
    for(oct=0;oct<8u;++oct)if(s->child_mask&(1u<<oct))
    {
        uint32_t source=s->child_base+mu_svo3__rank(s->child_mask,oct);
        child[oct]=s->leaf?mu_voxel_dag3__intern_tile(b,source):mu_voxel_dag3__convert(b,source,depth+1u);
    }
    return mu_voxel_dag3__intern_node(b,(uint8_t)depth,s->child_mask,child);
}
MU_INLINE uint32_t mu_voxel_dag3__table_cap(uint32_t n)
{uint64_t need=(uint64_t)n*2u+1u;uint32_t c=1u;while(c<need&&c<0x80000000u)c<<=1;return c>=need?c:0u;}
MU_INLINE void mu_voxel_dag3_init(mu_voxel_dag3 *d){if(d)memset(d,0,sizeof *d);}
MU_INLINE void mu_voxel_dag3_destroy(mu_voxel_dag3 *d){if(d){MU_FREE(d->nodes);MU_FREE(d->tiles);memset(d,0,sizeof *d);}}
MU_INLINE int mu_voxel_dag3_build(mu_voxel_dag3 *d,const mu_svo3 *src)
{
    mu_voxel_dag3__builder b;uint32_t nc,tc;
    if(!d)return 0;
    mu_voxel_dag3_destroy(d);
    if(!src)return 0;
    if(!src->brick_count)return 1;
    if(!src->node_count||!src->nodes||!src->brick_bits)return 0;
    nc=mu_voxel_dag3__table_cap(src->node_count);tc=mu_voxel_dag3__table_cap(src->brick_count);
    if(!nc||!tc||
       !mu_svo3__count_fits(src->node_count,sizeof *d->nodes)||
       !mu_svo3__count_fits(src->brick_count,8u*sizeof *d->tiles)||
       !mu_svo3__count_fits(nc,sizeof *b.node_slots)||!mu_svo3__count_fits(tc,sizeof *b.tile_slots))return 0;
    d->nodes=(mu_voxel_dag_node3 *)MU_MALLOC((size_t)src->node_count*sizeof *d->nodes);
    d->tiles=(uint64_t *)MU_MALLOC((size_t)src->brick_count*8u*sizeof *d->tiles);
    b.node_slots=(uint32_t *)MU_CALLOC(nc,sizeof *b.node_slots);b.tile_slots=(uint32_t *)MU_CALLOC(tc,sizeof *b.tile_slots);
    if(!d->nodes||!d->tiles||!b.node_slots||!b.tile_slots){MU_FREE(b.node_slots);MU_FREE(b.tile_slots);mu_voxel_dag3_destroy(d);return 0;}
    b.dag=d;b.src=src;b.node_slot_cap=nc;b.tile_slot_cap=tc;d->voxel_count=src->voxel_count;
    memcpy(d->origin_brick,src->origin_brick,sizeof d->origin_brick);
    d->root=mu_voxel_dag3__convert(&b,0u,0u);
    MU_FREE(b.node_slots);MU_FREE(b.tile_slots);
    if(d->node_count>0u&&d->node_count<src->node_count)
    {
        mu_voxel_dag_node3 *sn=(mu_voxel_dag_node3 *)MU_REALLOC(d->nodes,(size_t)d->node_count*sizeof *d->nodes);
        if(sn)d->nodes=sn;
    }
    if(d->tile_count>0u&&d->tile_count<src->brick_count)
    {
        uint64_t *st=(uint64_t *)MU_REALLOC(d->tiles,(size_t)d->tile_count*8u*sizeof *d->tiles);
        if(st)d->tiles=st;
    }
    return 1;
}
MU_INLINE int mu_voxel_dag3_contains(const mu_voxel_dag3 *d,int32_t x,int32_t y,int32_t z)
{
    int64_t bx,by,bz;uint32_t key,ni,depth,local,tile;
    if(!d||!d->node_count||!d->tile_count)return 0;
    bx=(int64_t)mu_sparse_voxel_grid3__floor_div8(x)-d->origin_brick[0];by=(int64_t)mu_sparse_voxel_grid3__floor_div8(y)-d->origin_brick[1];bz=(int64_t)mu_sparse_voxel_grid3__floor_div8(z)-d->origin_brick[2];
    if(bx<0||by<0||bz<0||bx>=1024||by>=1024||bz>=1024)return 0;
    key=mu_morton3d_encode((uint16_t)bx,(uint16_t)by,(uint16_t)bz);ni=d->root;
    for(depth=0;depth<MU_SVO3_DEPTH;++depth){uint32_t oct=(key>>(3u*(MU_SVO3_DEPTH-1u-depth)))&7u;const mu_voxel_dag_node3 *n=&d->nodes[ni];if(!(n->mask&(1u<<oct)))return 0;ni=n->child[oct];if(depth+1u==MU_SVO3_DEPTH){tile=ni;break;}}
    local=mu_sparse_voxel_grid3__local(x,y,z);return (int)((d->tiles[(size_t)tile*8u+(local>>6)]>>(local&63u))&1u);
}
MU_END_EXTERN_C
#endif
