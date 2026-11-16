#pragma once
#ifndef MU_CCD_H
#define MU_CCD_H

/* mu_ccd.h — allocation-free convex collision queries, single-header C99.
 *
 * GJK computes separation distance and witness points. Intersections optionally
 * run bounded EPA for a penetration depth/normal. Convex objects are supplied by
 * support callbacks; built-in support maps cover spheres, AABBs, capsules, and
 * point clouds. The caller owns all objects. No heap allocation or global state.
 *
 * This is a compact mu-native implementation of the useful libccd core, not an
 * ABI/API-compatible vendoring of libccd. EPA is deliberately bounded; when its
 * fixed workspace cannot converge, the collision status remains valid and the
 * best penetration estimate is returned with `penetration_converged == 0`.
 */

#include <float.h>
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "mu_macros.h"
#include "mu_math.h"

MU_BEGIN_EXTERN_C

#ifndef MU_CCD_EPA_MAX_VERTICES
#  define MU_CCD_EPA_MAX_VERTICES 64
#endif
#ifndef MU_CCD_EPA_MAX_FACES
#  define MU_CCD_EPA_MAX_FACES 128
#endif
#ifndef MU_CCD_EPA_MAX_ITERATIONS
#  define MU_CCD_EPA_MAX_ITERATIONS 48
#endif

typedef void (*mu_ccd_support_fn)(const void *object, const mu_vec3 direction,
                                  mu_vec3 point_out);

typedef struct mu_ccd_convex
{
    mu_ccd_support_fn support;
    const void *object;
} mu_ccd_convex;

typedef enum mu_ccd_status
{
    MU_CCD_INVALID = -1,
    MU_CCD_SEPARATED = 0,
    MU_CCD_INTERSECT = 1,
    MU_CCD_INDETERMINATE = 2
} mu_ccd_status;

typedef struct mu_ccd_config
{
    uint32_t gjk_iterations; /* 32 default */
    uint32_t epa_iterations; /* 48 default */
    float tolerance;         /* absolute world-space tolerance; 1e-5 default */
} mu_ccd_config;

typedef struct mu_ccd_result
{
    mu_ccd_status status;
    float distance;             /* separated distance, else 0 */
    float penetration;          /* EPA estimate; 0 if no enclosing tetra found */
    mu_vec3 normal;             /* A -> B when separated; EPA direction if hit */
    mu_vec3 point_a;            /* closest/contact witness on A */
    mu_vec3 point_b;            /* closest/contact witness on B */
    uint32_t gjk_iterations;
    uint32_t epa_iterations;
    int penetration_converged;
} mu_ccd_result;

typedef struct mu_ccd_sphere { mu_vec3 center; float radius; } mu_ccd_sphere;
typedef struct mu_ccd_aabb { mu_vec3 min; mu_vec3 max; } mu_ccd_aabb;
typedef struct mu_ccd_capsule { mu_vec3 a; mu_vec3 b; float radius; } mu_ccd_capsule;
typedef struct mu_ccd_hull { const mu_vec3 *points; uint32_t count; } mu_ccd_hull;

MU_INLINE mu_ccd_config mu_ccd_config_default(void)
{
    mu_ccd_config c;
    c.gjk_iterations=32u; c.epa_iterations=MU_CCD_EPA_MAX_ITERATIONS;
    c.tolerance=1e-5f;
    return c;
}

MU_INLINE void mu_ccd_support_sphere(const void *object,const mu_vec3 d,mu_vec3 out)
{
    const mu_ccd_sphere *s=(const mu_ccd_sphere *)object;
    float d2=mu_vec3_length2(d);
    if (d2>1e-30f) mu_vec3_scale(out,d,s->radius/sqrtf(d2));
    else mu_vec3_make(out,s->radius,0.0f,0.0f);
    mu_vec3_add(out,out,s->center);
}

MU_INLINE void mu_ccd_support_aabb(const void *object,const mu_vec3 d,mu_vec3 out)
{
    const mu_ccd_aabb *b=(const mu_ccd_aabb *)object;
    int k;
    for (k=0;k<3;++k) out[k]=d[k]>=0.0f?b->max[k]:b->min[k];
}

MU_INLINE void mu_ccd_support_capsule(const void *object,const mu_vec3 d,mu_vec3 out)
{
    const mu_ccd_capsule *c=(const mu_ccd_capsule *)object;
    float d2=mu_vec3_length2(d);
    const mu_vec3 *p=mu_vec3_dot(c->a,d)>=mu_vec3_dot(c->b,d)?&c->a:&c->b;
    if (d2>1e-30f) mu_vec3_scale(out,d,c->radius/sqrtf(d2));
    else mu_vec3_make(out,c->radius,0.0f,0.0f);
    mu_vec3_add(out,out,*p);
}

MU_INLINE void mu_ccd_support_hull(const void *object,const mu_vec3 d,mu_vec3 out)
{
    const mu_ccd_hull *h=(const mu_ccd_hull *)object;
    uint32_t i,best=0u;
    float value=-FLT_MAX;
    if (!h || !h->points || !h->count) { mu_vec3_zero(out); return; }
    for (i=0;i<h->count;++i)
    {
        float v=mu_vec3_dot(h->points[i],d);
        if (v>value) { value=v; best=i; }
    }
    mu_vec3_copy(out,h->points[best]);
}

/* Internal support point stores both witnesses for distance/contact output. */
typedef struct mu_ccd__vertex { mu_vec3 w,a,b; } mu_ccd__vertex;
typedef struct mu_ccd__simplex { mu_ccd__vertex v[4]; float weight[4]; uint32_t n; } mu_ccd__simplex;
typedef struct mu_ccd__candidate { uint32_t id[3], n; float w[3]; mu_vec3 p; float d2; int valid; } mu_ccd__candidate;

MU_INLINE void mu_ccd__support(const mu_ccd_convex *a,const mu_ccd_convex *b,
                               const mu_vec3 d,mu_ccd__vertex *v)
{
    mu_vec3 nd;
    mu_vec3_copy(nd,d);
    a->support(a->object,d,v->a);
    mu_vec3_negate(nd,d);
    b->support(b->object,nd,v->b);
    mu_vec3_sub(v->w,v->a,v->b);
}

MU_INLINE void mu_ccd__candidate_set(mu_ccd__candidate *c,const uint32_t *id,
                                     const float *w,uint32_t n,
                                     const mu_ccd__simplex *s)
{
    uint32_t i;
    c->n=n; c->valid=1;
    mu_vec3_zero(c->p);
    for (i=0;i<n;++i)
    {
        c->id[i]=id[i]; c->w[i]=w[i];
        mu_vec3_muladd(c->p,s->v[id[i]].w,w[i],c->p);
    }
    c->d2=mu_vec3_length2(c->p);
}

MU_INLINE void mu_ccd__consider(mu_ccd__candidate *best,
                                const mu_ccd__candidate *c)
{
    if (c->valid && (!best->valid || c->d2<best->d2)) *best=*c;
}

/* Ericson closest point on triangle to the origin, with barycentric weights. */
MU_INLINE int mu_ccd__triangle_candidate(const mu_ccd__simplex *s,uint32_t ia,
                                        uint32_t ib,uint32_t ic,
                                        mu_ccd__candidate *out)
{
    const float *a=s->v[ia].w,*b=s->v[ib].w,*c=s->v[ic].w;
    mu_vec3 ab,ac,ap,bp,cp;
    float d1,d2,d3,d4,d5,d6,va,vb,vc,w[3];
    uint32_t id[3]={ia,ib,ic};
    mu_vec3_sub(ab,b,a); mu_vec3_sub(ac,c,a);
    mu_vec3_negate(ap,a); d1=mu_vec3_dot(ab,ap); d2=mu_vec3_dot(ac,ap);
    if (d1<=0.0f && d2<=0.0f) { w[0]=1;w[1]=w[2]=0; goto done; }
    mu_vec3_negate(bp,b); d3=mu_vec3_dot(ab,bp); d4=mu_vec3_dot(ac,bp);
    if (d3>=0.0f && d4<=d3) { w[0]=0;w[1]=1;w[2]=0; goto done; }
    vc=d1*d4-d3*d2;
    if (vc<=0.0f && d1>=0.0f && d3<=0.0f)
    { float t=d1/(d1-d3);w[0]=1-t;w[1]=t;w[2]=0;goto done; }
    mu_vec3_negate(cp,c); d5=mu_vec3_dot(ab,cp); d6=mu_vec3_dot(ac,cp);
    if (d6>=0.0f && d5<=d6) { w[0]=0;w[1]=0;w[2]=1;goto done; }
    vb=d5*d2-d1*d6;
    if (vb<=0.0f && d2>=0.0f && d6<=0.0f)
    { float t=d2/(d2-d6);w[0]=1-t;w[1]=0;w[2]=t;goto done; }
    va=d3*d6-d5*d4;
    if (va<=0.0f && (d4-d3)>=0.0f && (d5-d6)>=0.0f)
    { float t=(d4-d3)/((d4-d3)+(d5-d6));w[0]=0;w[1]=1-t;w[2]=t;goto done; }
    if (fabsf(va+vb+vc)<1e-30f) return 0;
    {
        float inv=1.0f/(va+vb+vc);
        w[0]=va*inv;w[1]=vb*inv;w[2]=vc*inv;
    }
done:
    mu_ccd__candidate_set(out,id,w,3u,s);
    return 1;
}

MU_INLINE int mu_ccd__tetra_contains(const mu_ccd__simplex *s,float weights[4])
{
    mu_vec3 ab,ac,ad,na;
    float det,u,v,w,tol=1e-6f;
    mu_vec3_sub(ab,s->v[1].w,s->v[0].w);
    mu_vec3_sub(ac,s->v[2].w,s->v[0].w);
    mu_vec3_sub(ad,s->v[3].w,s->v[0].w);
    mu_vec3_negate(na,s->v[0].w);
    { mu_vec3 cr;mu_vec3_cross(cr,ac,ad);det=mu_vec3_dot(ab,cr); }
    if (fabsf(det)<1e-20f) return 0;
    {
        mu_vec3 cr;
        mu_vec3_cross(cr,ac,ad);u=mu_vec3_dot(na,cr)/det;
        mu_vec3_cross(cr,na,ad);v=mu_vec3_dot(ab,cr)/det;
        mu_vec3_cross(cr,ac,na);w=mu_vec3_dot(ab,cr)/det;
    }
    weights[1]=u;weights[2]=v;weights[3]=w;weights[0]=1.0f-u-v-w;
    return weights[0]>=-tol && weights[1]>=-tol &&
           weights[2]>=-tol && weights[3]>=-tol;
}

/* Reduce simplex to the closest feature. Returns 1 if origin is enclosed. */
MU_INLINE int mu_ccd__reduce(mu_ccd__simplex *s,mu_vec3 closest,float tol)
{
    mu_ccd__candidate best,c;
    uint32_t i,j;
    float inside_w[4];
    memset(&best,0,sizeof best);
    if (s->n==4u && mu_ccd__tetra_contains(s,inside_w))
    {
        float sum=0.0f;
        for(i=0;i<4u;++i) { s->weight[i]=inside_w[i]<0?0:inside_w[i];sum+=s->weight[i]; }
        if(sum>0.0f)for(i=0;i<4u;++i)s->weight[i]/=sum;
        mu_vec3_zero(closest);
        return 1;
    }
    for(i=0;i<s->n;++i)
    {
        uint32_t id[1]={i}; float w[1]={1.0f};
        mu_ccd__candidate_set(&c,id,w,1u,s);mu_ccd__consider(&best,&c);
    }
    if(s->n>=2u) for(i=0;i<s->n;++i) for(j=i+1u;j<s->n;++j)
    {
        mu_vec3 ab;float den,t,w[2];uint32_t id[2]={i,j};
        mu_vec3_sub(ab,s->v[j].w,s->v[i].w);den=mu_vec3_length2(ab);
        t=den>1e-30f?-mu_vec3_dot(s->v[i].w,ab)/den:0.0f;
        if(t<0)t=0;
        if(t>1)t=1;
        w[0]=1-t;w[1]=t;
        mu_ccd__candidate_set(&c,id,w,2u,s);mu_ccd__consider(&best,&c);
    }
    if(s->n==3u)
    {
        if(mu_ccd__triangle_candidate(s,0u,1u,2u,&c))mu_ccd__consider(&best,&c);
    }
    else if(s->n==4u)
    {
        for(i=0;i<4u;++i)
        {
            uint32_t id[3],q=0;
            for(j=0;j<4u;++j)if(j!=i)id[q++]=j;
            if(mu_ccd__triangle_candidate(s,id[0],id[1],id[2],&c))mu_ccd__consider(&best,&c);
        }
    }
    if(!best.valid)return 0;
    s->n=best.n;
    for(i=0;i<best.n;++i)
    { s->v[i]=s->v[best.id[i]];s->weight[i]=best.w[i]; }
    mu_vec3_copy(closest,best.p);
    return mu_vec3_length2(closest)<=tol*tol;
}

MU_INLINE void mu_ccd__witness(const mu_ccd__simplex *s,mu_ccd_result *r)
{
    uint32_t i;
    mu_vec3_zero(r->point_a);mu_vec3_zero(r->point_b);
    for(i=0;i<s->n;++i)
    {
        mu_vec3_muladd(r->point_a,s->v[i].a,s->weight[i],r->point_a);
        mu_vec3_muladd(r->point_b,s->v[i].b,s->weight[i],r->point_b);
    }
}

/* GJK distance/intersection query. `cache_direction` may be NULL; otherwise it
 * stores a useful next-frame search direction. Returns the status also stored in
 * result. Separated result has closest witnesses and their Euclidean distance. */
MU_INLINE mu_ccd_status mu_ccd__gjk_core(const mu_ccd_convex *a,const mu_ccd_convex *b,
                                   const mu_ccd_config *config,
                                   mu_vec3 cache_direction,mu_ccd_result *result,
                                       mu_ccd__simplex *simplex_out)
{
    mu_ccd_config cfg= config?*config:mu_ccd_config_default();
    mu_ccd__simplex s;
    mu_vec3 d,q;
    uint32_t it;
    memset(&s,0,sizeof s);
    if(!result)return MU_CCD_INVALID;
    memset(result,0,sizeof *result);
    if(simplex_out)memset(simplex_out,0,sizeof *simplex_out);
    if(!a||!b||!a->support||!b->support)
    { result->status=MU_CCD_INVALID;return MU_CCD_INVALID; }
    if(cfg.gjk_iterations==0u)cfg.gjk_iterations=1u;
    if(!(cfg.tolerance>0.0f)||!isfinite(cfg.tolerance))cfg.tolerance=1e-5f;
    if(cache_direction && mu_vec3_length2(cache_direction)>1e-20f)
        mu_vec3_copy(d,cache_direction);
    else mu_vec3_make(d,1.0f,0.0f,0.0f);
    mu_ccd__support(a,b,d,&s.v[0]);s.n=1u;s.weight[0]=1.0f;
    for(it=0;it<cfg.gjk_iterations;++it)
    {
        float d2,advance;
        int enclosed=mu_ccd__reduce(&s,q,cfg.tolerance);
        if(enclosed)
        {
            result->status=MU_CCD_INTERSECT;
            result->gjk_iterations=it+1u;
            mu_ccd__witness(&s,result);
            if(cache_direction)mu_vec3_negate(cache_direction,d);
            if(simplex_out)*simplex_out=s;
            return result->status;
        }
        d2=mu_vec3_length2(q);
        if(!(d2>cfg.tolerance*cfg.tolerance))
        {
            result->status=MU_CCD_INTERSECT;
            result->gjk_iterations=it+1u;
            mu_ccd__witness(&s,result);
            if(cache_direction)mu_vec3_negate(cache_direction,q);
            if(simplex_out)*simplex_out=s;
            return result->status;
        }
        mu_vec3_negate(d,q);
        {
            mu_ccd__vertex next;
            uint32_t k;
            mu_ccd__support(a,b,d,&next);
            advance=mu_vec3_dot(next.w,d)+d2;
            if(advance<=cfg.tolerance*fmaxf(1.0f,sqrtf(d2)))
            {
                result->status=MU_CCD_SEPARATED;
                result->distance=sqrtf(d2);
                result->gjk_iterations=it+1u;
                mu_ccd__witness(&s,result);
                mu_vec3_sub(result->normal,result->point_b,result->point_a);
                mu_vec3_normalize(result->normal,result->normal);
                if(cache_direction)mu_vec3_copy(cache_direction,d);
                if(simplex_out)*simplex_out=s;
                return result->status;
            }
            for(k=0;k<s.n;++k)
            {
                mu_vec3 delta;mu_vec3_sub(delta,next.w,s.v[k].w);
                if(mu_vec3_length2(delta)<=cfg.tolerance*cfg.tolerance)
                {
                    result->status=MU_CCD_SEPARATED;
                    result->distance=sqrtf(d2);result->gjk_iterations=it+1u;
                    mu_ccd__witness(&s,result);
                    mu_vec3_sub(result->normal,result->point_b,result->point_a);
                    mu_vec3_normalize(result->normal,result->normal);
                    if(cache_direction)mu_vec3_copy(cache_direction,d);
                    if(simplex_out)*simplex_out=s;
                    return result->status;
                }
            }
            if(s.n>=4u)
            {
                result->status=MU_CCD_INDETERMINATE;
                result->gjk_iterations=it+1u;
                if(simplex_out)*simplex_out=s;
                return result->status;
            }
            s.v[s.n++]=next;
        }
    }
    mu_ccd__reduce(&s,q,cfg.tolerance);
    result->status=MU_CCD_INDETERMINATE;
    result->gjk_iterations=cfg.gjk_iterations;
    result->distance=mu_vec3_length(q);
    mu_ccd__witness(&s,result);
    if(result->distance>0.0f)
    {
        mu_vec3_sub(result->normal,result->point_b,result->point_a);
        mu_vec3_normalize(result->normal,result->normal);
    }
    if(simplex_out)*simplex_out=s;
    return result->status;
}


typedef struct mu_ccd__face { uint32_t a,b,c; mu_vec3 n; float d; } mu_ccd__face;
typedef struct mu_ccd__edge { uint32_t a,b; } mu_ccd__edge;

MU_INLINE int mu_ccd__face_make(mu_ccd__face *f,uint32_t a,uint32_t b,uint32_t c,
                                const mu_ccd__vertex *v)
{
    mu_vec3 ab,ac;
    f->a=a;f->b=b;f->c=c;
    mu_vec3_sub(ab,v[b].w,v[a].w);mu_vec3_sub(ac,v[c].w,v[a].w);
    mu_vec3_cross(f->n,ab,ac);
    if(mu_vec3_length2(f->n)<1e-20f)return 0;
    mu_vec3_normalize(f->n,f->n);
    f->d=mu_vec3_dot(f->n,v[a].w);
    if(f->d<0.0f)
    {
        uint32_t t=f->b;f->b=f->c;f->c=t;
        mu_vec3_negate(f->n,f->n);f->d=-f->d;
    }
    return isfinite(f->d);
}

MU_INLINE void mu_ccd__epa_contact(const mu_ccd__face *f,
                                   const mu_ccd__vertex *v,
                                   mu_ccd_result *r)
{
    mu_ccd__simplex tri;
    mu_ccd__candidate c;
    uint32_t ids[3]={f->a,f->b,f->c};
    float w[3];
    uint32_t i;
    memset(&tri,0,sizeof tri);tri.n=3;
    for(i=0;i<3;++i)tri.v[i]=v[ids[i]];
    if(mu_ccd__triangle_candidate(&tri,0,1,2,&c))
    {
        for(i=0;i<3;++i)w[i]=c.w[i];
        mu_vec3_zero(r->point_a);mu_vec3_zero(r->point_b);
        for(i=0;i<3;++i)
        {
            mu_vec3_muladd(r->point_a,tri.v[i].a,w[i],r->point_a);
            mu_vec3_muladd(r->point_b,tri.v[i].b,w[i],r->point_b);
        }
    }
    mu_vec3_copy(r->normal,f->n);
    r->penetration=f->d;
}

MU_INLINE int mu_ccd__epa_seed(const mu_ccd_convex *a,const mu_ccd_convex *b,
                               const mu_ccd__simplex *simplex,float tol,
                               mu_ccd__vertex out[4])
{
    mu_ccd__vertex candidates[20],v;
    mu_ccd__simplex t;
    mu_vec3 dirs[14];
    uint32_t count=0,i,j,k,l,q;
    static const int8_t signs[8][3]={
        {-1,-1,-1},{-1,-1,1},{-1,1,-1},{-1,1,1},
        {1,-1,-1},{1,-1,1},{1,1,-1},{1,1,1}
    };
    if(simplex->n==4u)
    {
        memcpy(out,simplex->v,4u*sizeof *out);
        return 1;
    }
    for(i=0;i<3u;++i)
    { mu_vec3_zero(dirs[i]);dirs[i][i]=1.0f; }
    for(i=0;i<3u;++i)
    { mu_vec3_zero(dirs[3u+i]);dirs[3u+i][i]=-1.0f; }
    for(i=0;i<8u;++i)mu_vec3_make(dirs[6u+i],(float)signs[i][0],
                                  (float)signs[i][1],(float)signs[i][2]);
    for(i=0;i<simplex->n;++i)candidates[count++]=simplex->v[i];
    for(i=0;i<14u;++i)
    {
        uint32_t j0;
        mu_ccd__support(a,b,dirs[i],&v);
        for(j0=0;j0<count;++j0)
        {
            mu_vec3 delta;mu_vec3_sub(delta,v.w,candidates[j0].w);
            if(mu_vec3_length2(delta)<=tol*tol)break;
        }
        if(j0==count && count<20u)candidates[count++]=v;
    }
    for(i=0;i<count;++i)for(j=i+1u;j<count;++j)
    for(k=j+1u;k<count;++k)for(l=k+1u;l<count;++l)
    {
        memset(&t,0,sizeof t);t.n=4;
        t.v[0]=candidates[i];t.v[1]=candidates[j];
        t.v[2]=candidates[k];t.v[3]=candidates[l];
        if(mu_ccd__tetra_contains(&t,t.weight))
        {
            for(q=0;q<4u;++q)out[q]=t.v[q];
            return 1;
        }
    }
    return 0;
}

MU_INLINE int mu_ccd__epa(const mu_ccd_convex *a,const mu_ccd_convex *b,
                          const mu_ccd__simplex *simplex,
                          const mu_ccd_config *cfg,mu_ccd_result *r)
{
    mu_ccd__vertex verts[MU_CCD_EPA_MAX_VERTICES],next;
    mu_ccd__face faces[MU_CCD_EPA_MAX_FACES],new_faces[MU_CCD_EPA_MAX_FACES];
    mu_ccd__edge edges[MU_CCD_EPA_MAX_FACES*3];
    uint32_t nv=4u,nf=0u,it;
    float tol=cfg->tolerance;
    if(MU_CCD_EPA_MAX_VERTICES<4 || MU_CCD_EPA_MAX_FACES<4)return 0;
    if(!mu_ccd__epa_seed(a,b,simplex,tol,verts))return 0;
#define MU_CCD_ADD_FACE(aa,bb,cc) \
    do { \
        if (nf>=MU_CCD_EPA_MAX_FACES || \
            !mu_ccd__face_make(&faces[nf],(aa),(bb),(cc),verts)) { return 0; } \
        ++nf; \
    } while (0)
    MU_CCD_ADD_FACE(0,1,2);MU_CCD_ADD_FACE(0,3,1);
    MU_CCD_ADD_FACE(0,2,3);MU_CCD_ADD_FACE(1,3,2);
#undef MU_CCD_ADD_FACE
    for(it=0;it<cfg->epa_iterations;++it)
    {
        uint32_t fi=0u,j,visible_count=0u,ne=0u,new_nf=0u;
        float best=FLT_MAX,advance;
        mu_ccd__face best_face;
        int found=0;
        for(j=0;j<nf;++j)if(faces[j].d<best)
        { best=faces[j].d;fi=j;found=1; }
        if(!found)return 0;
        best_face=faces[fi];
        mu_ccd__support(a,b,best_face.n,&next);
        advance=mu_vec3_dot(next.w,best_face.n)-best_face.d;
        r->epa_iterations=it+1u;
        if(advance<=tol || nv>=MU_CCD_EPA_MAX_VERTICES)
        {
            mu_ccd__epa_contact(&best_face,verts,r);
            r->penetration_converged=advance<=tol;
            return 1;
        }
        for(j=0;j<nv;++j)
        {
            mu_vec3 delta;mu_vec3_sub(delta,next.w,verts[j].w);
            if(mu_vec3_length2(delta)<=tol*tol)break;
        }
        if(j<nv)
        {
            mu_ccd__epa_contact(&best_face,verts,r);
            r->penetration_converged=1;
            return 1;
        }
        for(j=0;j<nf;++j)
        {
            mu_vec3 delta;
            float side;
            mu_vec3_sub(delta,next.w,verts[faces[j].a].w);
            side=mu_vec3_dot(faces[j].n,delta);
            if(side>tol)
            {
                uint32_t e;
                uint32_t ea[3]={faces[j].a,faces[j].b,faces[j].c};
                uint32_t eb[3]={faces[j].b,faces[j].c,faces[j].a};
                ++visible_count;
                for(e=0;e<3u;++e)
                {
                    uint32_t q;
                    for(q=0;q<ne;++q)
                        if(edges[q].a==eb[e] && edges[q].b==ea[e])break;
                    if(q<ne)edges[q]=edges[--ne];
                    else if(ne<MU_CCD_EPA_MAX_FACES*3u)
                    { edges[ne].a=ea[e];edges[ne++].b=eb[e]; }
                }
            }
            else if(new_nf<MU_CCD_EPA_MAX_FACES)new_faces[new_nf++]=faces[j];
            else break;
        }
        if(!visible_count || ne==0u)
        {
            mu_ccd__epa_contact(&best_face,verts,r);
            return 1;
        }
        verts[nv]=next;
        for(j=0;j<ne;++j)
        {
            mu_ccd__face f;
            if(!mu_ccd__face_make(&f,edges[j].a,edges[j].b,nv,verts))continue;
            if(new_nf>=MU_CCD_EPA_MAX_FACES)break;
            new_faces[new_nf++]=f;
        }
        if(new_nf>=MU_CCD_EPA_MAX_FACES)
        {
            mu_ccd__epa_contact(&best_face,verts,r);
            return 1;
        }
        ++nv;nf=new_nf;
        memcpy(faces,new_faces,(size_t)nf*sizeof *faces);
    }
    /* Return the best face at the iteration limit as an explicitly approximate
     * penetration estimate. */
    {
        uint32_t j,fi=0u;float best=FLT_MAX;
        for(j=0;j<nf;++j)if(faces[j].d<best){best=faces[j].d;fi=j;}
        if(nf){mu_ccd__epa_contact(&faces[fi],verts,r);r->penetration_converged=0;return 1;}
    }
    return 0;
}

/* Combined query. GJK separation is exact to tolerance; overlapping pairs run
 * EPA for a penetration estimate. */
MU_INLINE mu_ccd_status mu_ccd_query(const mu_ccd_convex *a,const mu_ccd_convex *b,
                                     const mu_ccd_config *config,
                                     mu_vec3 cache_direction,mu_ccd_result *result)
{
    mu_ccd_config cfg=config?*config:mu_ccd_config_default();
    mu_ccd__simplex simplex;
    mu_ccd_status status;
    if(cfg.gjk_iterations==0u)cfg.gjk_iterations=1u;
    if(!(cfg.tolerance>0.0f)||!isfinite(cfg.tolerance))cfg.tolerance=1e-5f;
    status=mu_ccd__gjk_core(a,b,&cfg,cache_direction,result,&simplex);
    if(status==MU_CCD_INTERSECT && cfg.epa_iterations>0u)
        mu_ccd__epa(a,b,&simplex,&cfg,result);
    return status;
}


MU_INLINE mu_ccd_status mu_ccd_gjk(const mu_ccd_convex *a,const mu_ccd_convex *b,
                                   const mu_ccd_config *config,
                                   mu_vec3 cache_direction,mu_ccd_result *result)
{
    return mu_ccd__gjk_core(a,b,config,cache_direction,result,NULL);
}

MU_END_EXTERN_C
#endif /* MU_CCD_H */
