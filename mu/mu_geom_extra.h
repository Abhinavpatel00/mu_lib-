#pragma once
#ifndef MU_GEOM_EXTRA_H
#define MU_GEOM_EXTRA_H

/* Additional spatial primitives that complement mu_geom.h's 3D ray/AABB and
 * sphere/capsule tests. Planes use dot(normal, point) + d = 0; frustum plane
 * normals point inward, so the inside half-space is >= 0. */
#include <float.h>
#include <math.h>
#include <stdint.h>
#include "mu_geom.h"

MU_BEGIN_EXTERN_C

typedef struct mu_aabb2 { float min[2],max[2]; } mu_aabb2;
typedef struct mu_ray2 { float origin[2],dir[2]; } mu_ray2;
typedef struct mu_circle2 { float center[2],radius; } mu_circle2;
typedef struct mu_hit2 { bool hit;float t,point[2],normal[2]; } mu_hit2;
typedef struct mu_plane3 { float normal[3],d; } mu_plane3;
typedef struct mu_frustum3 { mu_plane3 planes[6]; } mu_frustum3;

MU_INLINE bool mu_aabb2_valid(const mu_aabb2 *b)
{ return b&&b->min[0]<=b->max[0]&&b->min[1]<=b->max[1]; }
MU_INLINE bool mu_aabb2_contains_point(const mu_aabb2 *b,const float p[2])
{ return b&&p&&p[0]>=b->min[0]&&p[0]<=b->max[0]&&p[1]>=b->min[1]&&p[1]<=b->max[1]; }
MU_INLINE bool mu_aabb2_intersects(const mu_aabb2 *a,const mu_aabb2 *b)
{ return a&&b&&a->min[0]<=b->max[0]&&a->max[0]>=b->min[0]&&a->min[1]<=b->max[1]&&a->max[1]>=b->min[1]; }
MU_INLINE void mu_aabb2_closest_point(const mu_aabb2 *b,const float p[2],float out[2])
{ out[0]=MU_CLAMP(p[0],b->min[0],b->max[0]);out[1]=MU_CLAMP(p[1],b->min[1],b->max[1]); }
MU_INLINE bool mu_circle2_contains_point(const mu_circle2 *c,const float p[2])
{ float x,y;if(!c||!p||c->radius<0.0f)return false;x=p[0]-c->center[0];y=p[1]-c->center[1];return x*x+y*y<=c->radius*c->radius; }
MU_INLINE float mu_aabb2_distance_sq(const mu_aabb2 *b,const float p[2])
{ float x=p[0]<b->min[0]?b->min[0]-p[0]:(p[0]>b->max[0]?p[0]-b->max[0]:0.0f);float y=p[1]<b->min[1]?b->min[1]-p[1]:(p[1]>b->max[1]?p[1]-b->max[1]:0.0f);return x*x+y*y; }
MU_INLINE float mu_aabb3_distance_sq(const mu_aabb *b,const float p[3])
{ float d=0.0f;int k;for(k=0;k<3;++k){float x=p[k]<b->min[k]?b->min[k]-p[k]:(p[k]>b->max[k]?p[k]-b->max[k]:0.0f);d+=x*x;}return d; }
MU_INLINE float mu_sphere_distance_sq(const mu_sphere *a,const mu_sphere *b)
{ float x=a->center[0]-b->center[0],y=a->center[1]-b->center[1],z=a->center[2]-b->center[2];return x*x+y*y+z*z; }
MU_INLINE bool mu_sphere_intersects_sphere(const mu_sphere *a,const mu_sphere *b)
{ float r=a->radius+b->radius;return r>=0.0f&&mu_sphere_distance_sq(a,b)<=r*r; }
MU_INLINE bool mu_sphere_intersects_aabb(const mu_sphere *s,const mu_aabb *b)
{ return s&&b&&s->radius>=0.0f&&mu_aabb3_distance_sq(b,s->center)<=s->radius*s->radius; }

MU_INLINE mu_hit2 mu_ray2_aabb(const mu_ray2 *r,const mu_aabb2 *b)
{
    mu_hit2 h;float lo=0.0f,hi=FLT_MAX;int axis=-1,sign=0,k;
    h.hit=false;h.t=0.0f;h.point[0]=h.point[1]=h.normal[0]=h.normal[1]=0.0f;
    if(!r||!mu_aabb2_valid(b))return h;
    for(k=0;k<2;++k)
    {
        float d=r->dir[k],o=r->origin[k];
        if(d==0.0f){if(o<b->min[k]||o>b->max[k])return h;continue;}
        else
        {
            float a=(b->min[k]-o)/d,c=(b->max[k]-o)/d;
            if(a>c){float t=a;a=c;c=t;}
            if(a>lo){lo=a;axis=k;sign=d>0.0f?-1:1;}
            if(c<hi)hi=c;
            if(lo>hi)return h;
        }
    }
    if(hi<0.0f)return h;
    h.hit=true;h.t=lo;
    if(axis<0){h.t=0.0f;h.point[0]=r->origin[0];h.point[1]=r->origin[1];return h;}
    h.point[0]=r->origin[0]+h.t*r->dir[0];h.point[1]=r->origin[1]+h.t*r->dir[1];h.normal[axis]=(float)sign;
    return h;
}

MU_INLINE mu_hit2 mu_ray2_circle(const mu_ray2 *r,const mu_circle2 *c)
{
    mu_hit2 h;float ox,oy,a,b,q,t;h.hit=false;h.t=0.0f;h.point[0]=h.point[1]=h.normal[0]=h.normal[1]=0.0f;
    if(!r||!c||c->radius<0.0f)return h;
    ox=r->origin[0]-c->center[0];oy=r->origin[1]-c->center[1];
    a=r->dir[0]*r->dir[0]+r->dir[1]*r->dir[1];b=ox*r->dir[0]+oy*r->dir[1];q=ox*ox+oy*oy-c->radius*c->radius;
    if(q<=0.0f)t=0.0f;
    else
    {
        float disc=b*b-a*q;if(!(a>0.0f)||disc<0.0f)return h;
        t=(-b-sqrtf(disc))/a;if(t<0.0f)return h;
    }
    h.hit=true;h.t=t;h.point[0]=r->origin[0]+t*r->dir[0];h.point[1]=r->origin[1]+t*r->dir[1];
    if(t>0.0f&&c->radius>0.0f){h.normal[0]=(h.point[0]-c->center[0])/c->radius;h.normal[1]=(h.point[1]-c->center[1])/c->radius;}
    return h;
}

MU_INLINE float mu_plane3_distance(const mu_plane3 *p,const float x[3])
{ return p->normal[0]*x[0]+p->normal[1]*x[1]+p->normal[2]*x[2]+p->d; }
MU_INLINE bool mu_plane3_normalize(mu_plane3 *p)
{
    double q;
    if(!p)return false;
    q=(double)p->normal[0]*p->normal[0]+(double)p->normal[1]*p->normal[1]+(double)p->normal[2]*p->normal[2];
    float inv;if(!(q>0.0)||!isfinite(q)||!isfinite(p->d))return false;
    inv=(float)(1.0/sqrt(q));p->normal[0]*=inv;p->normal[1]*=inv;p->normal[2]*=inv;p->d*=inv;return true;
}
MU_INLINE mu_hit mu_ray_plane3(const mu_ray *r,const mu_plane3 *p)
{
    mu_hit h;float den,num,t;h.hit=false;h.t=0.0f;h.point[0]=h.point[1]=h.point[2]=0.0f;h.normal[0]=h.normal[1]=h.normal[2]=0.0f;
    if(!r||!p)return h;
    den=p->normal[0]*r->dir[0]+p->normal[1]*r->dir[1]+p->normal[2]*r->dir[2];
    if(den==0.0f)return h;
    num=-(mu_plane3_distance(p,r->origin));t=num/den;if(t<0.0f||!isfinite(t))return h;
    h.hit=true;h.t=t;h.point[0]=r->origin[0]+t*r->dir[0];h.point[1]=r->origin[1]+t*r->dir[1];h.point[2]=r->origin[2]+t*r->dir[2];
    h.normal[0]=p->normal[0];h.normal[1]=p->normal[1];h.normal[2]=p->normal[2];return h;
}
MU_INLINE bool mu_frustum3_intersects_sphere(const mu_frustum3 *f,const mu_sphere *s)
{
    int i;if(!f||!s||s->radius<0.0f)return false;
    for(i=0;i<6;++i)if(mu_plane3_distance(&f->planes[i],s->center)<-s->radius)return false;
    return true;
}
MU_INLINE bool mu_frustum3_intersects_aabb(const mu_frustum3 *f,const mu_aabb *b)
{
    int i;if(!f||!b)return false;
    for(i=0;i<3;++i)if(!isfinite(b->min[i])||!isfinite(b->max[i])||b->min[i]>b->max[i])return false;
    for(i=0;i<6;++i)
    {
        const mu_plane3 *p=&f->planes[i];
        float x=p->normal[0]>=0.0f?b->max[0]:b->min[0];
        float y=p->normal[1]>=0.0f?b->max[1]:b->min[1];
        float z=p->normal[2]>=0.0f?b->max[2]:b->min[2];
        if(p->normal[0]*x+p->normal[1]*y+p->normal[2]*z+p->d<0.0f)return false;
    }
    return true;
}

/* Floor-based world-to-cell mapping (correct for negative coordinates). */
MU_INLINE bool mu_point_to_cell2(float x,float y,float origin_x,float origin_y,
                                float cell_size,int32_t out[2])
{
    double a,b;if(!out||!(cell_size>0.0f)||!isfinite(x)||!isfinite(y)||!isfinite(origin_x)||!isfinite(origin_y)||!isfinite(cell_size))return false;
    a=floor(((double)x-origin_x)/cell_size);b=floor(((double)y-origin_y)/cell_size);
    if(a<INT32_MIN||a>INT32_MAX||b<INT32_MIN||b>INT32_MAX)return false;
    out[0]=(int32_t)a;out[1]=(int32_t)b;return true;
}
MU_INLINE bool mu_point_to_cell3(float x,float y,float z,const float origin[3],
                                float cell_size,int32_t out[3])
{
    double a,b,c;if(!origin||!out||!(cell_size>0.0f)||!isfinite(cell_size)||!isfinite(x)||!isfinite(y)||!isfinite(z))return false;
    if(!isfinite(origin[0])||!isfinite(origin[1])||!isfinite(origin[2]))return false;
    a=floor(((double)x-origin[0])/cell_size);b=floor(((double)y-origin[1])/cell_size);c=floor(((double)z-origin[2])/cell_size);
    if(a<INT32_MIN||a>INT32_MAX||b<INT32_MIN||b>INT32_MAX||c<INT32_MIN||c>INT32_MAX)return false;
    out[0]=(int32_t)a;out[1]=(int32_t)b;out[2]=(int32_t)c;return true;
}
MU_INLINE bool mu_cell3_flatten(uint32_t x,uint32_t y,uint32_t z,
                                uint32_t dim_x,uint32_t dim_y,uint32_t dim_z,uint32_t *out)
{
    uint64_t yz,n;if(!out||x>=dim_x||y>=dim_y||z>=dim_z)return false;
    yz=(uint64_t)y+(uint64_t)dim_y*z;
    if(yz>((uint64_t)UINT32_MAX-x)/dim_x)return false;
    n=(uint64_t)x+(uint64_t)dim_x*yz;
    *out=(uint32_t)n;
    return true;
}

MU_END_EXTERN_C
#endif
