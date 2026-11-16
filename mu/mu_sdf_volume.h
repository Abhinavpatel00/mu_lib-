#pragma once
#ifndef MU_SDF_VOLUME_H
#define MU_SDF_VOLUME_H

/* Immutable sparse-brick scalar/SDF volume. Input is a list of signed 8^3
 * brick coordinates plus brick-major float samples (x fastest). Bricks are
 * Morton-sorted into contiguous storage; missing bricks evaluate to background.
 * Trilinear queries allocate nothing. */
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "mu_sparse_voxel_grid.h"
MU_BEGIN_EXTERN_C
typedef struct mu_sdf_volume3
{
    uint32_t *keys;
    float *values;
    int32_t origin_brick[3];
    uint32_t brick_count;
    float voxel_size,world_origin[3],background;
} mu_sdf_volume3;
typedef struct mu_sdf_brick_ref { uint64_t key_id; } mu_sdf_brick_ref;
MU_INLINE int mu_sdf_volume3__count_fits(uint64_t n,size_t es)
{ uint64_t m=(uint64_t)(size_t)-1;return n==0u||n<=m/(uint64_t)es; }
MU_INLINE void mu_sdf_volume3_init(mu_sdf_volume3 *v){if(v)memset(v,0,sizeof *v);}
MU_INLINE void mu_sdf_volume3_destroy(mu_sdf_volume3 *v){if(v){MU_FREE(v->keys);MU_FREE(v->values);memset(v,0,sizeof *v);}}
MU_INLINE void mu_sdf_volume3__radix(uint64_t *a,uint64_t *tmp,uint32_t n)
{
    uint32_t p;uint64_t *src=a,*dst=tmp;
    for(p=0;p<8u;++p){uint32_t h[256]={0},off[256],i,sum=0,shift=p*8u;for(i=0;i<n;++i)++h[(src[i]>>shift)&255u];for(i=0;i<256u;++i){off[i]=sum;sum+=h[i];}for(i=0;i<n;++i){uint32_t b=(uint32_t)((src[i]>>shift)&255u);dst[off[b]++]=src[i];}{uint64_t *q=src;src=dst;dst=q;}}
    if(src!=a)memcpy(a,src,(size_t)n*sizeof *a);
}
MU_INLINE int mu_sdf_volume3_build(mu_sdf_volume3 *v,const int32_t *bxs,
                                    const int32_t *bys,const int32_t *bzs,
                                    const float *samples,uint32_t brick_count,
                                    float voxel_size,const float world_origin[3],
                                    float background)
{
    int32_t mn[3],mx[3];uint64_t *rec=NULL,*tmp=NULL;uint32_t *keys=NULL;float *values=NULL;uint32_t i;
    if(!v)return 0;
    mu_sdf_volume3_destroy(v);
    if(!brick_count)
    {
        if(!world_origin||!(voxel_size>0.0f)||!isfinite(voxel_size)||!isfinite(background)||
           !isfinite(world_origin[0])||!isfinite(world_origin[1])||!isfinite(world_origin[2]))return 0;
        v->background=background;v->voxel_size=voxel_size;
        memcpy(v->world_origin,world_origin,sizeof v->world_origin);return 1;
    }
    if(!bxs||!bys||!bzs||!samples||!world_origin||!(voxel_size>0.0f)||!isfinite(voxel_size)||!isfinite(background)||!isfinite(world_origin[0])||!isfinite(world_origin[1])||!isfinite(world_origin[2]))return 0;
    mn[0]=mx[0]=bxs[0];mn[1]=mx[1]=bys[0];mn[2]=mx[2]=bzs[0];
    for(i=0;i<brick_count;++i){int32_t a[3]={bxs[i],bys[i],bzs[i]};int k;for(k=0;k<3;++k){if(a[k]<mn[k])mn[k]=a[k];if(a[k]>mx[k])mx[k]=a[k];}}
    for(i=0;i<3u;++i)if((int64_t)mx[i]-(int64_t)mn[i]>=1024)return 0;
    if(!mu_sdf_volume3__count_fits(brick_count,sizeof *rec)||
       !mu_sdf_volume3__count_fits((uint64_t)brick_count*512u,sizeof *values))return 0;
    rec=(uint64_t *)MU_MALLOC((size_t)brick_count*sizeof *rec);tmp=(uint64_t *)MU_MALLOC((size_t)brick_count*sizeof *tmp);
    keys=(uint32_t *)MU_MALLOC((size_t)brick_count*sizeof *keys);values=(float *)MU_MALLOC((size_t)brick_count*512u*sizeof *values);
    if(!rec||!tmp||!keys||!values)goto fail;
    for(i=0;i<brick_count;++i)
    {
        uint32_t key=mu_morton3d_encode((uint16_t)(bxs[i]-mn[0]),(uint16_t)(bys[i]-mn[1]),(uint16_t)(bzs[i]-mn[2]));
        uint32_t j;for(j=0;j<512u;++j)if(!isfinite(samples[(size_t)i*512u+j]))goto fail;
        rec[i]=((uint64_t)key<<32)|i;
    }
    mu_sdf_volume3__radix(rec,tmp,brick_count);
    for(i=0;i<brick_count;++i)
    {
        uint32_t src=(uint32_t)rec[i],key=(uint32_t)(rec[i]>>32);
        if(i&&key==keys[i-1u])goto fail;
        keys[i]=key;memcpy(values+(size_t)i*512u,samples+(size_t)src*512u,512u*sizeof *values);
    }
    v->keys=keys;v->values=values;v->brick_count=brick_count;v->voxel_size=voxel_size;v->background=background;
    memcpy(v->world_origin,world_origin,sizeof v->world_origin);for(i=0;i<3u;++i)v->origin_brick[i]=mn[i];
    MU_FREE(rec);MU_FREE(tmp);return 1;
fail: MU_FREE(rec);MU_FREE(tmp);MU_FREE(keys);MU_FREE(values);return 0;
}
MU_INLINE float mu_sdf_volume3_get(const mu_sdf_volume3 *v,int32_t x,int32_t y,int32_t z)
{
    int64_t bx,by,bz;uint32_t key,lo=0,hi,local;
    if(!v)return 0.0f;
    if(!v->brick_count)return v->background;
    bx=(int64_t)mu_sparse_voxel_grid3__floor_div8(x)-v->origin_brick[0];by=(int64_t)mu_sparse_voxel_grid3__floor_div8(y)-v->origin_brick[1];bz=(int64_t)mu_sparse_voxel_grid3__floor_div8(z)-v->origin_brick[2];
    if(bx<0||by<0||bz<0||bx>=1024||by>=1024||bz>=1024)return v->background;
    key=mu_morton3d_encode((uint16_t)bx,(uint16_t)by,(uint16_t)bz);hi=v->brick_count;
    while(lo<hi){uint32_t m=lo+(hi-lo)/2u;if(v->keys[m]<key)lo=m+1u;else hi=m;}
    if(lo>=v->brick_count||v->keys[lo]!=key)return v->background;
    local=mu_sparse_voxel_grid3__local(x,y,z);return v->values[(size_t)lo*512u+local];
}
MU_INLINE float mu_sdf_volume3_sample_lattice(const mu_sdf_volume3 *v,float x,float y,float z)
{
    double fx=floor((double)x),fy=floor((double)y),fz=floor((double)z);int32_t ix,iy,iz;float tx,ty,tz,a[8],c00,c10,c01,c11,c0,c1;
    if(!v||!isfinite(x)||!isfinite(y)||!isfinite(z)||fx<INT32_MIN||fx>INT32_MAX-1||fy<INT32_MIN||fy>INT32_MAX-1||fz<INT32_MIN||fz>INT32_MAX-1)return v?v->background:0.0f;
    ix=(int32_t)fx;iy=(int32_t)fy;iz=(int32_t)fz;tx=x-(float)ix;ty=y-(float)iy;tz=z-(float)iz;
    a[0]=mu_sdf_volume3_get(v,ix,iy,iz);a[1]=mu_sdf_volume3_get(v,ix+1,iy,iz);a[2]=mu_sdf_volume3_get(v,ix,iy+1,iz);a[3]=mu_sdf_volume3_get(v,ix+1,iy+1,iz);
    a[4]=mu_sdf_volume3_get(v,ix,iy,iz+1);a[5]=mu_sdf_volume3_get(v,ix+1,iy,iz+1);a[6]=mu_sdf_volume3_get(v,ix,iy+1,iz+1);a[7]=mu_sdf_volume3_get(v,ix+1,iy+1,iz+1);
    c00=a[0]+(a[1]-a[0])*tx;c10=a[2]+(a[3]-a[2])*tx;c01=a[4]+(a[5]-a[4])*tx;c11=a[6]+(a[7]-a[6])*tx;
    c0=c00+(c10-c00)*ty;c1=c01+(c11-c01)*ty;return c0+(c1-c0)*tz;
}
MU_INLINE float mu_sdf_volume3_sample_world(const mu_sdf_volume3 *v,float x,float y,float z)
{
    if(!v||!(v->voxel_size>0.0f))return v?v->background:0.0f;
    return mu_sdf_volume3_sample_lattice(v,(x-v->world_origin[0])/v->voxel_size,(y-v->world_origin[1])/v->voxel_size,(z-v->world_origin[2])/v->voxel_size);
}
MU_END_EXTERN_C
#endif
