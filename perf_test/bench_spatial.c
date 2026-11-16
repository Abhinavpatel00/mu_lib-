/* Focused query benchmark: static AABB BVH vs linear scan; CSR 3D grid vs scan.
 * Run pinned with: make -C perf_test spatial-bench
 * Workloads and query inputs are deterministic and initialized outside timing.
 */
#define MU_BENCH_IMPLEMENTATION 1
#include "mu_bench.h" /* must precede system headers: requests POSIX clock */
#include "mu_bvh.h"
#include "mu_spatial_grid3.h"
#include "mu_spatial_hash3.h"
#include "mu_kdtree.h"
#include "mu_rtree.h"
#include "mu_loose_octree.h"

#define ITEMS 2048u
#define QUERIES 128u
static mu_aabb bounds[ITEMS],queries[QUERIES];
static float xs[ITEMS],ys[ITEMS],zs[ITEMS];
static uint32_t ids[ITEMS];
static mu_bvh bvh;
static mu_spatial_grid3 grid;
static mu_spatial_hash3 hash3;
static mu_kdtree3 kdtree;
static mu_rtree3 rtree;
static mu_loose_octree3 loose;
static int ready;

static void prepare(void)
{
    uint32_t i;
    if(ready)return;
    mu_bvh_init(&bvh);mu_spatial_grid3_init(&grid);mu_spatial_hash3_init(&hash3);
    mu_kdtree3_init(&kdtree);mu_rtree3_init(&rtree);mu_loose_octree3_init(&loose);
    for(i=0;i<ITEMS;++i)
    {
        xs[i]=(float)(i*73u%257u)*0.25f-32.0f;
        ys[i]=(float)(i*97u%251u)*0.25f-31.0f;
        zs[i]=(float)(i*131u%239u)*0.25f-29.0f;
        bounds[i].min[0]=xs[i]-0.45f;bounds[i].max[0]=xs[i]+0.45f;
        bounds[i].min[1]=ys[i]-0.45f;bounds[i].max[1]=ys[i]+0.45f;
        bounds[i].min[2]=zs[i]-0.45f;bounds[i].max[2]=zs[i]+0.45f;
    }
    for(i=0;i<QUERIES;++i)
    {
        float x=(float)(i*37u%251u)*0.25f-31.0f;
        float y=(float)(i*53u%239u)*0.25f-29.0f;
        float z=(float)(i*71u%233u)*0.25f-28.0f;
        queries[i].min[0]=x-2.0f;queries[i].max[0]=x+2.0f;
        queries[i].min[1]=y-2.0f;queries[i].max[1]=y+2.0f;
        queries[i].min[2]=z-2.0f;queries[i].max[2]=z+2.0f;
    }
    if(!mu_bvh_build(&bvh,bounds,ITEMS,4u) ||
       !mu_spatial_grid3_build(&grid,xs,ys,zs,ITEMS,2.0f) ||
       !mu_spatial_hash3_build(&hash3,xs,ys,zs,ITEMS,2.0f) ||
       !mu_kdtree3_build(&kdtree,xs,ys,zs,ITEMS) ||
       !mu_rtree3_build(&rtree,bounds,ITEMS,8u) ||
       !mu_loose_octree3_build(&loose,bounds,ITEMS,8u,1.5f))
    { fprintf(stderr,"spatial benchmark setup failed\n");exit(2); }
    ready=1;
}

MU_BENCH(spatial,aabb_bruteforce)
{
    uint32_t i;
    MU_BENCH_ITERATE(i)
    {
        const mu_aabb *q=&queries[i&(QUERIES-1u)];
        uint32_t j,matches=0;
        for(j=0;j<ITEMS;++j)
            if(mu_aabb_intersects_aabb(&bounds[j],q))ids[matches++]=j;
        MU_BENCH_DO_NOT_OPTIMIZE(matches);
        MU_BENCH_DO_NOT_OPTIMIZE(ids[matches?matches-1u:0u]);
    }
}

MU_BENCH_SETUP(spatial,aabb_bruteforce) { (void)state; prepare(); }

MU_BENCH(spatial,aabb_bvh)
{
    uint32_t i;
    MU_BENCH_ITERATE(i)
    {
        uint32_t matches=mu_bvh_query_aabb(&bvh,&queries[i&(QUERIES-1u)],ids,ITEMS,NULL);
        MU_BENCH_DO_NOT_OPTIMIZE(matches);
        MU_BENCH_DO_NOT_OPTIMIZE(ids[matches?matches-1u:0u]);
    }
}

MU_BENCH_SETUP(spatial,aabb_bvh) { (void)state; prepare(); }

MU_BENCH(spatial,point_aabb_bruteforce)
{
    uint32_t i;
    MU_BENCH_ITERATE(i)
    {
        const mu_aabb *q=&queries[i&(QUERIES-1u)];
        uint32_t j,matches=0;
        for(j=0;j<ITEMS;++j)
            if(xs[j]>=q->min[0]&&xs[j]<=q->max[0]&&
               ys[j]>=q->min[1]&&ys[j]<=q->max[1]&&
               zs[j]>=q->min[2]&&zs[j]<=q->max[2])ids[matches++]=j;
        MU_BENCH_DO_NOT_OPTIMIZE(matches);
        MU_BENCH_DO_NOT_OPTIMIZE(ids[matches?matches-1u:0u]);
    }
}

MU_BENCH_SETUP(spatial,point_aabb_bruteforce) { (void)state; prepare(); }

MU_BENCH(spatial,point_aabb_grid)
{
    uint32_t i;
    MU_BENCH_ITERATE(i)
    {
        uint32_t matches=mu_spatial_grid3_query_aabb(&grid,&queries[i&(QUERIES-1u)],ids,ITEMS,NULL);
        MU_BENCH_DO_NOT_OPTIMIZE(matches);
        MU_BENCH_DO_NOT_OPTIMIZE(ids[matches?matches-1u:0u]);
    }
}

MU_BENCH_SETUP(spatial,point_aabb_grid) { (void)state; prepare(); }


MU_BENCH(spatial,aabb_rtree)
{
    uint32_t i;
    MU_BENCH_ITERATE(i)
    {
        uint32_t matches=mu_rtree3_query_aabb(&rtree,&queries[i&(QUERIES-1u)],ids,ITEMS,NULL);
        MU_BENCH_DO_NOT_OPTIMIZE(matches);
        MU_BENCH_DO_NOT_OPTIMIZE(ids[matches?matches-1u:0u]);
    }
}
MU_BENCH_SETUP(spatial,aabb_rtree) { (void)state; prepare(); }

MU_BENCH(spatial,aabb_loose_octree)
{
    uint32_t i;
    MU_BENCH_ITERATE(i)
    {
        uint32_t matches=mu_loose_octree3_query_aabb(&loose,&queries[i&(QUERIES-1u)],ids,ITEMS,NULL);
        MU_BENCH_DO_NOT_OPTIMIZE(matches);
        MU_BENCH_DO_NOT_OPTIMIZE(ids[matches?matches-1u:0u]);
    }
}
MU_BENCH_SETUP(spatial,aabb_loose_octree) { (void)state; prepare(); }

MU_BENCH(spatial,point_aabb_hash)
{
    uint32_t i;
    MU_BENCH_ITERATE(i)
    {
        uint32_t matches=mu_spatial_hash3_query_aabb(&hash3,&queries[i&(QUERIES-1u)],ids,ITEMS,NULL);
        MU_BENCH_DO_NOT_OPTIMIZE(matches);
        MU_BENCH_DO_NOT_OPTIMIZE(ids[matches?matches-1u:0u]);
    }
}
MU_BENCH_SETUP(spatial,point_aabb_hash) { (void)state; prepare(); }

MU_BENCH(spatial,point_aabb_kdtree)
{
    uint32_t i;
    MU_BENCH_ITERATE(i)
    {
        uint32_t matches=mu_kdtree3_query_aabb(&kdtree,&queries[i&(QUERIES-1u)],ids,ITEMS,NULL);
        MU_BENCH_DO_NOT_OPTIMIZE(matches);
        MU_BENCH_DO_NOT_OPTIMIZE(ids[matches?matches-1u:0u]);
    }
}
MU_BENCH_SETUP(spatial,point_aabb_kdtree) { (void)state; prepare(); }

MU_BENCH(spatial,nearest_bruteforce)
{
    uint32_t i;
    MU_BENCH_ITERATE(i)
    {
        const mu_aabb *q=&queries[i&(QUERIES-1u)];
        float px=(q->min[0]+q->max[0])*0.5f,py=(q->min[1]+q->max[1])*0.5f,pz=(q->min[2]+q->max[2])*0.5f;
        float best=INFINITY;uint32_t j,id=0;
        for(j=0;j<ITEMS;++j){float x=xs[j]-px,y=ys[j]-py,z=zs[j]-pz,d=x*x+y*y+z*z;if(d<best){best=d;id=j;}}
        MU_BENCH_DO_NOT_OPTIMIZE(id);MU_BENCH_DO_NOT_OPTIMIZE(best);
    }
}
MU_BENCH_SETUP(spatial,nearest_bruteforce) { (void)state; prepare(); }

MU_BENCH(spatial,nearest_kdtree)
{
    uint32_t i;
    MU_BENCH_ITERATE(i)
    {
        const mu_aabb *q=&queries[i&(QUERIES-1u)];float p[3]={(q->min[0]+q->max[0])*0.5f,(q->min[1]+q->max[1])*0.5f,(q->min[2]+q->max[2])*0.5f};
        mu_kdtree_nearest h=mu_kdtree3_nearest(&kdtree,p);MU_BENCH_DO_NOT_OPTIMIZE(h.id);MU_BENCH_DO_NOT_OPTIMIZE(h.distance_sq);
    }
}
MU_BENCH_SETUP(spatial,nearest_kdtree) { (void)state; prepare(); }

MU_BENCH_MAIN()
