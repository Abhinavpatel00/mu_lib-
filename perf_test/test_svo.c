#include "mu_svo.h"
#include <stdio.h>
static int checks,failures;
static void check(int ok,const char*s){++checks;if(!ok){printf("FAIL %s\n",s);++failures;}}
int main(void)
{
    const int32_t x[]={-1,0,7,8,-8,100,100};
    const int32_t y[]={-1,0,7,0,0,100,100};
    const int32_t z[]={-1,0,7,0,0,100,100};
    mu_sparse_voxel_grid3 g;mu_svo3 s;int32_t a,b,c;
    mu_sparse_voxel_grid3_init(&g);mu_svo3_init(&s);
    check(mu_sparse_voxel_grid3_build(&g,x,y,z,7),"voxel grid source builds");
    check(mu_svo3_build(&s,&g),"SVO builds from sparse bricks");
    check(s.brick_count==g.brick_count&&s.voxel_count==g.voxel_count,"SVO copies occupancy cardinality");
    for(a=-16;a<=104;++a)for(b=-16;b<=104;b+=7)for(c=-16;c<=104;c+=11)
        check(mu_svo3_contains(&s,a,b,c)==mu_sparse_voxel_grid3_contains(&g,a,b,c),"SVO point membership matches brick grid");
    check(mu_svo3_region_occupied(&s,0,0,0,0),"SVO root occupancy");
    check(mu_svo3_region_occupied(&s,0,0,0,10),"SVO occupied leaf region");
    check(!mu_svo3_region_occupied(&s,500,500,500,10),"SVO empty leaf region");
    check(!mu_svo3_region_occupied(&s,0,0,0,11),"SVO rejects excessive depth");
    check(!mu_svo3_build(&s,NULL),"NULL source builds empty SVO");
    check(s.node_count==0u&&s.brick_count==0u,"empty SVO state");
    mu_svo3_destroy(&s);mu_sparse_voxel_grid3_destroy(&g);
    printf("SVO: %d checks, %d failures\n",checks,failures);return failures?1:0;
}
