#pragma once
#ifndef MU_SPARSE_VOXEL_GRID_H
#define MU_SPARSE_VOXEL_GRID_H

/* Sparse static 3D occupancy field, packed as Morton-sorted 8^3-bit bricks.
 *
 * Build is a radix-sort/reduce pass over occupied integer voxel coordinates.
 * The final representation is two flat arrays: one 30-bit Morton key and eight
 * 64-bit occupancy words per non-empty brick. Queries binary-search the compact
 * key array, then test one bit. Duplicate input coordinates collapse naturally.
 *
 * Morton keys are relative to the minimum brick coordinate; each axis spans at
 * most 1024 bricks (8192 voxels). Coordinates may be signed world voxel indices.
 * The structure is immutable after build and owns all final storage.
 */

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "mu_fast_codec.h"

MU_BEGIN_EXTERN_C

#define MU_SPARSE_VOXEL_BRICK_LOG2 3u
#define MU_SPARSE_VOXEL_BRICK_SIZE 8u
#define MU_SPARSE_VOXEL_BRICK_VOXELS 512u
#define MU_SPARSE_VOXEL_BRICK_WORDS 8u

typedef struct mu_sparse_voxel_grid3
{
    uint32_t *keys;       /* strictly increasing mu_morton3d_encode keys */
    uint64_t *bits;       /* brick_count * 8 words; x-fastest local voxel bits */
    int32_t origin_brick[3];
    uint32_t brick_count;
    uint32_t voxel_count; /* distinct occupied voxels */
} mu_sparse_voxel_grid3;

MU_INLINE void mu_sparse_voxel_grid3_init(mu_sparse_voxel_grid3 *g)
{
    if(g)memset(g,0,sizeof *g);
}

MU_INLINE void mu_sparse_voxel_grid3_destroy(mu_sparse_voxel_grid3 *g)
{
    if(!g)return;
    MU_FREE(g->keys);MU_FREE(g->bits);
    memset(g,0,sizeof *g);
}

MU_INLINE int32_t mu_sparse_voxel_grid3__floor_div8(int32_t x)
{
    int32_t q=x/8;
    return (x<0 && x%8)?q-1:q;
}

MU_INLINE uint32_t mu_sparse_voxel_grid3__local(int32_t x,int32_t y,int32_t z)
{
    uint32_t lx=(uint32_t)(x-mu_sparse_voxel_grid3__floor_div8(x)*8);
    uint32_t ly=(uint32_t)(y-mu_sparse_voxel_grid3__floor_div8(y)*8);
    uint32_t lz=(uint32_t)(z-mu_sparse_voxel_grid3__floor_div8(z)*8);
    return lx+8u*(ly+8u*lz);
}

MU_INLINE int mu_sparse_voxel_grid3__count_fits(uint64_t n,size_t element_size)
{
    uint64_t max=(uint64_t)(size_t)-1;
    return n==0u||n<=max/(uint64_t)element_size;
}

/* Stable byte-wise LSD radix sort for packed `(Morton key << 9) | local_bit`
 * records. Five passes cover the 39 used bits. */
MU_INLINE void mu_sparse_voxel_grid3__radix(uint64_t *records,uint64_t *scratch,
                                            uint32_t count)
{
    uint32_t pass;
    uint64_t *src=records,*dst=scratch;
    for(pass=0;pass<5u;++pass)
    {
        uint32_t hist[256]={0},offset[256],i;
        uint32_t shift=pass*8u,sum=0;
        for(i=0;i<count;++i)++hist[(uint32_t)((src[i]>>shift)&255u)];
        for(i=0;i<256u;++i){offset[i]=sum;sum+=hist[i];}
        for(i=0;i<count;++i)
        {
            uint32_t b=(uint32_t)((src[i]>>shift)&255u);
            dst[offset[b]++]=src[i];
        }
        {uint64_t *t=src;src=dst;dst=t;}
    }
    if(src!=records)memcpy(records,src,(size_t)count*sizeof *records);
}

/* Build from signed world voxel coordinates in SoA form. On failure, `g` is
 * empty. An empty input builds a valid empty grid; arrays may then be NULL. */
MU_INLINE int mu_sparse_voxel_grid3_build(mu_sparse_voxel_grid3 *g,
                                           const int32_t *xs,const int32_t *ys,
                                           const int32_t *zs,uint32_t count)
{
    int32_t minb[3],maxb[3];
    uint64_t *records=NULL,*scratch=NULL;
    uint32_t *keys=NULL;
    uint64_t *bits=NULL;
    uint32_t i,brick_count=0,unique_voxels=0;
    if(!g)return 0;
    mu_sparse_voxel_grid3_destroy(g);
    if(!count)return 1;
    if(!xs||!ys||!zs)return 0;
    minb[0]=maxb[0]=mu_sparse_voxel_grid3__floor_div8(xs[0]);
    minb[1]=maxb[1]=mu_sparse_voxel_grid3__floor_div8(ys[0]);
    minb[2]=maxb[2]=mu_sparse_voxel_grid3__floor_div8(zs[0]);
    for(i=1;i<count;++i)
    {
        int32_t b[3];int k;
        b[0]=mu_sparse_voxel_grid3__floor_div8(xs[i]);
        b[1]=mu_sparse_voxel_grid3__floor_div8(ys[i]);
        b[2]=mu_sparse_voxel_grid3__floor_div8(zs[i]);
        for(k=0;k<3;++k){if(b[k]<minb[k])minb[k]=b[k];if(b[k]>maxb[k])maxb[k]=b[k];}
    }
    for(i=0;i<3u;++i)
        if((int64_t)maxb[i]-(int64_t)minb[i]>=1024)return 0;
    if(!mu_sparse_voxel_grid3__count_fits(count,sizeof *records))return 0;
    records=(uint64_t *)MU_MALLOC((size_t)count*sizeof *records);
    scratch=(uint64_t *)MU_MALLOC((size_t)count*sizeof *scratch);
    if(!records||!scratch)goto fail;
    for(i=0;i<count;++i)
    {
        int32_t bx=mu_sparse_voxel_grid3__floor_div8(xs[i]);
        int32_t by=mu_sparse_voxel_grid3__floor_div8(ys[i]);
        int32_t bz=mu_sparse_voxel_grid3__floor_div8(zs[i]);
        uint32_t key=mu_morton3d_encode((uint16_t)(bx-minb[0]),
                                         (uint16_t)(by-minb[1]),
                                         (uint16_t)(bz-minb[2]));
        records[i]=((uint64_t)key<<9)|mu_sparse_voxel_grid3__local(xs[i],ys[i],zs[i]);
    }
    mu_sparse_voxel_grid3__radix(records,scratch,count);
    for(i=0;i<count;++i)
        if(i==0u||(records[i]>>9)!=(records[i-1u]>>9))++brick_count;
    for(i=0;i<count;++i)
        if(i==0u||records[i]!=records[i-1u])++unique_voxels;
    if(!mu_sparse_voxel_grid3__count_fits(brick_count,sizeof *keys) ||
       !mu_sparse_voxel_grid3__count_fits(brick_count,
           MU_SPARSE_VOXEL_BRICK_WORDS*sizeof *bits))goto fail;
    keys=(uint32_t *)MU_MALLOC((size_t)brick_count*sizeof *keys);
    bits=(uint64_t *)MU_CALLOC((size_t)brick_count*MU_SPARSE_VOXEL_BRICK_WORDS,sizeof *bits);
    if(!keys||!bits)goto fail;
    {
        uint32_t bi=0;
        for(i=0;i<count;++i)
        {
            uint32_t key=(uint32_t)(records[i]>>9),local=(uint32_t)(records[i]&511u);
            if(i==0u||key!=(uint32_t)(records[i-1u]>>9))keys[bi++]=key;
            /* Repeated same-voxel records set an already-set bit; harmless. */
            bits[(size_t)(bi-1u)*MU_SPARSE_VOXEL_BRICK_WORDS+(local>>6)]|=UINT64_C(1)<<(local&63u);
        }
    }
    g->keys=keys;g->bits=bits;g->brick_count=brick_count;g->voxel_count=unique_voxels;
    for(i=0;i<3u;++i)g->origin_brick[i]=minb[i];
    MU_FREE(records);MU_FREE(scratch);
    return 1;
fail:
    MU_FREE(records);MU_FREE(scratch);MU_FREE(keys);MU_FREE(bits);
    return 0;
}

MU_INLINE int mu_sparse_voxel_grid3_contains(const mu_sparse_voxel_grid3 *g,
                                              int32_t x,int32_t y,int32_t z)
{
    int64_t bx,by,bz;
    uint32_t key,lo=0,hi,local;
    if(!g||!g->brick_count)return 0;
    bx=(int64_t)mu_sparse_voxel_grid3__floor_div8(x)-g->origin_brick[0];
    by=(int64_t)mu_sparse_voxel_grid3__floor_div8(y)-g->origin_brick[1];
    bz=(int64_t)mu_sparse_voxel_grid3__floor_div8(z)-g->origin_brick[2];
    if(bx<0||by<0||bz<0||bx>=1024||by>=1024||bz>=1024)return 0;
    key=mu_morton3d_encode((uint16_t)bx,(uint16_t)by,(uint16_t)bz);
    hi=g->brick_count;
    while(lo<hi)
    {
        uint32_t mid=lo+(hi-lo)/2u;
        if(g->keys[mid]<key)lo=mid+1u;else hi=mid;
    }
    if(lo>=g->brick_count||g->keys[lo]!=key)return 0;
    local=mu_sparse_voxel_grid3__local(x,y,z);
    return (int)((g->bits[(size_t)lo*MU_SPARSE_VOXEL_BRICK_WORDS+(local>>6)]>>(local&63u))&1u);
}

MU_INLINE uint32_t mu_sparse_voxel_grid3_count(const mu_sparse_voxel_grid3 *g)
{ return g?g->voxel_count:0u; }

MU_END_EXTERN_C
#endif /* MU_SPARSE_VOXEL_GRID_H */
