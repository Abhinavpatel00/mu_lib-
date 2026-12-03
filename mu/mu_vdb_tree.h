#pragma once
#ifndef MU_VDB_TREE_H
#define MU_VDB_TREE_H

/* VDB-style immutable sparse scalar tree over Morton-sorted 8^3 leaf tiles.
 * This is a compact library-native tree, not an OpenVDB file/API compatible
 * implementation. It takes a mu_sdf_volume3 brick set and builds a flat 8-way
 * hierarchy; empty branches are represented by absent mask bits, and missing
 * samples return the configured background. */
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "mu_sdf_volume.h"
MU_BEGIN_EXTERN_C
#define MU_VDB3_DEPTH 10u
typedef struct mu_vdb3_node { uint32_t base;uint8_t mask,leaf;uint16_t reserved; } mu_vdb3_node;
typedef struct mu_vdb_tree3
{
    mu_vdb3_node *nodes;
    float *values;
    int32_t origin_brick[3];
    uint32_t brick_count,node_count;
    float voxel_size,inv_voxel_size,world_origin[3],background;
} mu_vdb_tree3;
MU_INLINE int mu_vdb3__fits(uint64_t n,size_t es){uint64_t m=(uint64_t)(size_t)-1;return n==0u||n<=m/(uint64_t)es;}
MU_INLINE uint32_t mu_vdb3__pop8(uint8_t m){return mu_popcount_u32((uint32_t)m);}
MU_INLINE uint32_t mu_vdb3__rank(uint8_t m,uint32_t oct){return mu_vdb3__pop8((uint8_t)(m&((1u<<oct)-1u)));}
MU_INLINE uint32_t mu_vdb3__prefix_count(const uint32_t *keys,uint32_t n,uint32_t depth)
{uint32_t i,c=0,prev=UINT32_MAX,shift=3u*(MU_VDB3_DEPTH-depth);for(i=0;i<n;++i){uint32_t p=keys[i]>>shift;if(i==0u||p!=prev){++c;prev=p;}}return c;}
MU_INLINE void mu_vdb3_init(mu_vdb_tree3 *v){if(v)memset(v,0,sizeof *v);}
MU_INLINE void mu_vdb3_destroy(mu_vdb_tree3 *v){if(v){MU_FREE(v->nodes);MU_FREE(v->values);memset(v,0,sizeof *v);}}
MU_INLINE void mu_vdb3__build_node(mu_vdb_tree3 *v,const uint32_t *keys,uint32_t ni,
                                    uint32_t depth,uint32_t first,uint32_t count)
{
    uint32_t shift=3u*(MU_VDB3_DEPTH-1u-depth),i,groups=0;uint8_t mask=0;
    for(i=0;i<count;){uint32_t o=(keys[first+i]>>shift)&7u,j=i+1u;while(j<count&&((keys[first+j]>>shift)&7u)==o)++j;mask|=(uint8_t)(1u<<o);++groups;i=j;}
    v->nodes[ni].mask=mask;
    if(depth==MU_VDB3_DEPTH-1u){v->nodes[ni].leaf=1u;v->nodes[ni].base=first;return;}
    v->nodes[ni].leaf=0u;v->nodes[ni].base=v->node_count;v->node_count+=groups;
    {uint32_t child=0;for(i=0;i<count;){uint32_t o=(keys[first+i]>>shift)&7u,j=i+1u;while(j<count&&((keys[first+j]>>shift)&7u)==o)++j;mu_vdb3__build_node(v,keys,v->nodes[ni].base+child,depth+1u,first+i,j-i);++child;i=j;}}
}
MU_INLINE int mu_vdb_tree3_build(mu_vdb_tree3 *v,const mu_sdf_volume3 *src)
{
    uint64_t nc=0;uint32_t d;
    if(!v)return 0;
    mu_vdb3_destroy(v);
    if(!src)return 0;
    {
        float inv=(src->voxel_size>0.0f&&isfinite(src->voxel_size))?(1.0f/src->voxel_size):0.0f;
        if(!src->brick_count){v->background=src->background;v->voxel_size=src->voxel_size;v->inv_voxel_size=inv;memcpy(v->world_origin,src->world_origin,sizeof v->world_origin);return 1;}
        if(!src->keys||!src->values)return 0;
        for(d=0;d<MU_VDB3_DEPTH;++d)nc+=mu_vdb3__prefix_count(src->keys,src->brick_count,d);
        if(nc>UINT32_MAX||!mu_vdb3__fits(nc,sizeof *v->nodes)||!mu_vdb3__fits((uint64_t)src->brick_count*512u,sizeof *v->values))return 0;
        v->nodes=(mu_vdb3_node *)MU_MALLOC((size_t)nc*sizeof *v->nodes);
        v->values=(float *)MU_MALLOC((size_t)src->brick_count*512u*sizeof *v->values);
        if(!v->nodes||!v->values){mu_vdb3_destroy(v);return 0;}
        memcpy(v->values,src->values,(size_t)src->brick_count*512u*sizeof *v->values);
        v->brick_count=src->brick_count;v->voxel_size=src->voxel_size;v->inv_voxel_size=inv;v->background=src->background;
        memcpy(v->world_origin,src->world_origin,sizeof v->world_origin);memcpy(v->origin_brick,src->origin_brick,sizeof v->origin_brick);
        v->node_count=1u;mu_vdb3__build_node(v,src->keys,0,0,0,src->brick_count);return 1;
    }
}
MU_INLINE const float *mu_vdb_tree3__find_brick(const mu_vdb_tree3 *v,int32_t vx,int32_t vy,int32_t vz)
{
    int64_t bx=(int64_t)mu_sparse_voxel_grid3__floor_div8(vx)-v->origin_brick[0];
    int64_t by=(int64_t)mu_sparse_voxel_grid3__floor_div8(vy)-v->origin_brick[1];
    int64_t bz=(int64_t)mu_sparse_voxel_grid3__floor_div8(vz)-v->origin_brick[2];
    uint32_t key,ni=0u,d;
    if(bx<0||by<0||bz<0||bx>=1024||by>=1024||bz>=1024)return NULL;
    key=mu_morton3d_encode((uint16_t)bx,(uint16_t)by,(uint16_t)bz);
    for(d=0;d<MU_VDB3_DEPTH;++d)
    {
        uint32_t o=(key>>(3u*(MU_VDB3_DEPTH-1u-d)))&7u;
        const mu_vdb3_node *n=&v->nodes[ni];
        if(!(n->mask&(1u<<o)))return NULL;
        ni=n->base+mu_vdb3__rank(n->mask,o);
    }
    return &v->values[(size_t)ni*512u];
}
MU_INLINE float mu_vdb_tree3_get(const mu_vdb_tree3 *v,int32_t x,int32_t y,int32_t z)
{
    const float *brick;
    if(!v)return 0.0f;
    if(!v->brick_count)return v->background;
    brick=mu_vdb_tree3__find_brick(v,x,y,z);
    if(!brick)return v->background;
    return brick[mu_sparse_voxel_grid3__local(x,y,z)];
}
MU_INLINE float mu_vdb_tree3_sample_lattice(const mu_vdb_tree3 *v,float x,float y,float z)
{
    double fx=floor(x),fy=floor(y),fz=floor(z);int32_t ix,iy,iz;float tx,ty,tz,a[8],u0,u1,u2,u3,w0,w1;
    uint32_t lx,ly,lz;
    if(!v||!isfinite(x)||!isfinite(y)||!isfinite(z)||fx<INT32_MIN||fx>INT32_MAX-1||fy<INT32_MIN||fy>INT32_MAX-1||fz<INT32_MIN||fz>INT32_MAX-1)return v?v->background:0.0f;
    if(!v->brick_count)return v->background;
    ix=(int32_t)fx;iy=(int32_t)fy;iz=(int32_t)fz;tx=x-(float)ix;ty=y-(float)iy;tz=z-(float)iz;
    lx=(uint32_t)ix&7u;ly=(uint32_t)iy&7u;lz=(uint32_t)iz&7u;
    if(lx<7u&&ly<7u&&lz<7u)
    {
        const float *brick=mu_vdb_tree3__find_brick(v,ix,iy,iz);
        if(!brick)return v->background;
        {
            uint32_t l=lx|(ly<<3)|(lz<<6);
            a[0]=brick[l];a[1]=brick[l+1u];a[2]=brick[l+8u];a[3]=brick[l+9u];
            a[4]=brick[l+64u];a[5]=brick[l+65u];a[6]=brick[l+72u];a[7]=brick[l+73u];
        }
    }
    else
    {
        a[0]=mu_vdb_tree3_get(v,ix,iy,iz);a[1]=mu_vdb_tree3_get(v,ix+1,iy,iz);a[2]=mu_vdb_tree3_get(v,ix,iy+1,iz);a[3]=mu_vdb_tree3_get(v,ix+1,iy+1,iz);
        a[4]=mu_vdb_tree3_get(v,ix,iy,iz+1);a[5]=mu_vdb_tree3_get(v,ix+1,iy,iz+1);a[6]=mu_vdb_tree3_get(v,ix,iy+1,iz+1);a[7]=mu_vdb_tree3_get(v,ix+1,iy+1,iz+1);
    }
    u0=a[0]+(a[1]-a[0])*tx;u1=a[2]+(a[3]-a[2])*tx;u2=a[4]+(a[5]-a[4])*tx;u3=a[6]+(a[7]-a[6])*tx;w0=u0+(u1-u0)*ty;w1=u2+(u3-u2)*ty;return w0+(w1-w0)*tz;
}
MU_INLINE float mu_vdb_tree3_sample_world(const mu_vdb_tree3 *v,float x,float y,float z)
{
    if(!v||!(v->voxel_size>0.0f)||!isfinite(v->voxel_size))return v?v->background:0.0f;
    {
        float inv=v->inv_voxel_size>0.0f?v->inv_voxel_size:(1.0f/v->voxel_size);
        return mu_vdb_tree3_sample_lattice(v,(x-v->world_origin[0])*inv,(y-v->world_origin[1])*inv,(z-v->world_origin[2])*inv);
    }
}
MU_END_EXTERN_C
#endif
