/* Correctness gate for the BVH and 3D uniform spatial grid. */
#include "mu_bvh.h"
#include "mu_spatial_grid3.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#define N 256u
static int checks,failures;
static void check(int ok,const char *name)
{
    ++checks;if(!ok){printf("FAIL %s\n",name);++failures;}
}

static void make_bounds(mu_aabb *b,uint32_t i)
{
    float x=(float)(i%16u)-7.5f;
    float y=(float)((i/16u)%4u)-1.5f;
    float z=(float)(i/64u)-1.5f;
    b->min[0]=x-0.4f;b->max[0]=x+0.4f;
    b->min[1]=y-0.4f;b->max[1]=y+0.4f;
    b->min[2]=z-0.4f;b->max[2]=z+0.4f;
}

int main(void)
{
    mu_aabb bounds[N],query;
    mu_bvh bvh;
    uint32_t result[N],i,n;
    uint8_t seen[N];
    int overflow;

    for(i=0;i<N;++i)make_bounds(&bounds[i],i);
    mu_bvh_init(&bvh);
    check(mu_bvh_build(&bvh,bounds,N,4u),"BVH builds over static bounds");
    check(bvh.node_count>1u && bvh.node_count<=2u*N-1u,"BVH flattened node count");
    query.min[0]=-1.0f;query.max[0]=1.0f;
    query.min[1]=-0.5f;query.max[1]=0.5f;
    query.min[2]=-0.5f;query.max[2]=0.5f;
    n=mu_bvh_query_aabb(&bvh,&query,result,N,&overflow);
    memset(seen,0,sizeof seen);
    for(i=0;i<n;++i){check(result[i]<N&&!seen[result[i]],"BVH query IDs unique");seen[result[i]]=1;}
    check(!overflow,"BVH full output has no overflow");
    {
        uint32_t want=0;
        for(i=0;i<N;++i)
        {
            int h=mu_aabb_intersects_aabb(&bounds[i],&query);
            want+=(uint32_t)h;
            check((seen[i]!=0)==h,"BVH AABB query matches brute force");
        }
        check(n==want,"BVH total match count");
    }
    n=mu_bvh_query_aabb(&bvh,&query,result,1u,&overflow);
    check(overflow && n>1u,"BVH reports truncated output");
    {
        mu_ray ray={{-12.0f,-0.5f,-0.5f},{1.0f,0.0f,0.0f}};
        mu_bvh_hit hit=mu_bvh_query_ray(&bvh,&ray);
        float best=INFINITY;uint32_t best_id=0;
        for(i=0;i<N;++i)
        {
            mu_hit h=mu_ray_aabb(&ray,&bounds[i]);
            if(h.hit&&h.t<best){best=h.t;best_id=i;}
        }
        check(hit.hit && hit.primitive==best_id && fabsf(hit.t-best)<1e-5f,
              "BVH nearest ray hit matches brute force");
    }
    {
        mu_aabb bad=bounds[0];bad.min[1]=NAN;
        check(!mu_bvh_build(&bvh,&bad,1u,0u) && bvh.node_count==0u,
              "BVH rejects non-finite bounds and empties safely");
    }
    mu_bvh_destroy(&bvh);

    /* 3D CSR grid: negative world coordinates, exact range filtering, no
     * duplicate point IDs, and strict cell-budget failure. */
    {
        float xs[N],ys[N],zs[N];
        mu_spatial_grid3 grid;
        uint8_t grid_seen[N];
        mu_aabb q;
        mu_spatial_grid3_init(&grid);
        for(i=0;i<N;++i)
        {
            xs[i]=(float)(i%17u)-8.0f;
            ys[i]=(float)((i/17u)%9u)-4.0f;
            zs[i]=(float)(i%7u)-3.0f;
        }
        check(mu_spatial_grid3_build(&grid,xs,ys,zs,N,1.0f),"3D CSR grid builds");
        check(grid.cell_count==grid.dim_x*grid.dim_y*grid.dim_z,"3D grid dimensions consistent");
        q.min[0]=-2.0f;q.max[0]=2.0f;q.min[1]=-1.0f;q.max[1]=2.0f;
        q.min[2]=-2.0f;q.max[2]=1.0f;
        n=mu_spatial_grid3_query_aabb(&grid,&q,result,N,&overflow);
        memset(grid_seen,0,sizeof grid_seen);
        for(i=0;i<n;++i){check(result[i]<N&&!grid_seen[result[i]],"grid query IDs unique");grid_seen[result[i]]=1;}
        check(!overflow,"grid full output has no overflow");
        {
            uint32_t want=0;
            for(i=0;i<N;++i)
            {
                int h=xs[i]>=q.min[0]&&xs[i]<=q.max[0]&&ys[i]>=q.min[1]&&ys[i]<=q.max[1]&&
                      zs[i]>=q.min[2]&&zs[i]<=q.max[2];
                want+=(uint32_t)h;
                check((grid_seen[i]!=0)==h,"3D grid query matches brute force");
            }
            check(n==want,"3D grid exact result count");
        }
        check(mu_spatial_grid3_cell(&grid,-100.0f,0.0f,0.0f)==MU_SPATIAL_GRID3_NONE,
              "3D cell lookup rejects outside coordinate");
        q.min[0]=q.max[0]=10000.0f;
        check(mu_spatial_grid3_query_aabb(&grid,&q,result,N,&overflow)==0u,
              "3D query outside grid is empty");
        check(!mu_spatial_grid3_build(&grid,xs,ys,zs,N,0.001f),
              "3D grid rejects excessive cell count");
        check(grid.cell_count==0u,"failed grid build leaves empty object");
        mu_spatial_grid3_destroy(&grid);
    }

    printf("spatial: %d checks, %d failures\n",checks,failures);
    return failures?1:0;
}
