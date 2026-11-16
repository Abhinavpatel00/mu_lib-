#include "mu_voxel_dag.h"
#include <stdio.h>
#define N 16u
static int checks,failures;
static void check(int ok,const char*s){++checks;if(!ok){printf("FAIL %s\n",s);++failures;}}
int main(void)
{
    int32_t x[N],y[N],z[N];uint32_t i;mu_sparse_voxel_grid3 g;mu_svo3 s;mu_voxel_dag3 d;
    for(i=0;i<N;++i){x[i]=(int32_t)((i/2u)*16u+(i&1u));y[i]=0;z[i]=0;}
    mu_sparse_voxel_grid3_init(&g);mu_svo3_init(&s);mu_voxel_dag3_init(&d);
    check(mu_sparse_voxel_grid3_build(&g,x,y,z,N),"occupancy input builds");
    check(mu_svo3_build(&s,&g),"source SVO builds");
    check(mu_voxel_dag3_build(&d,&s),"voxel DAG builds");
    check(d.tile_count<g.brick_count,"identical occupancy tiles are shared");
    check(d.node_count<=s.node_count,"DAG node count does not exceed source tree");
    for(i=0;i<160u;++i){int32_t q=(int32_t)i-8;check(mu_voxel_dag3_contains(&d,q,0,0)==mu_sparse_voxel_grid3_contains(&g,q,0,0),"DAG query matches source grid");}
    check(!mu_voxel_dag3_contains(&d,0,1,0),"DAG rejects absent voxel");
    mu_voxel_dag3_destroy(&d);mu_svo3_destroy(&s);mu_sparse_voxel_grid3_destroy(&g);
    printf("voxel DAG: %d checks, %d failures\n",checks,failures);return failures?1:0;
}
