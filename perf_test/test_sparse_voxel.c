#include "mu_sparse_voxel_grid.h"
#include <stdio.h>

static int checks,failures;
static void check(int ok,const char *name)
{ ++checks;if(!ok){printf("FAIL %s\n",name);++failures;} }

int main(void)
{
    const int32_t x[]={-1,-1,0,7,8,-8,0,0,-1};
    const int32_t y[]={-1,-1,0,7,0,0,-8,0,-1};
    const int32_t z[]={-1,-1,0,7,0,0,0,-8,-1};
    mu_sparse_voxel_grid3 g;
    uint32_t i;
    mu_sparse_voxel_grid3_init(&g);
    check(mu_sparse_voxel_grid3_build(&g,x,y,z,9u),"sparse occupancy builds");
    check(g.voxel_count==7u,"duplicate coordinates reduce to unique voxel count");
    check(g.brick_count==6u,"occupied bricks are coalesced");
    check(mu_sparse_voxel_grid3_count(&g)==7u,"public count accessor");
    for(i=1;i<g.brick_count;++i)
        check(g.keys[i-1u]<g.keys[i],"Morton brick keys sorted and unique");
    check(mu_sparse_voxel_grid3_contains(&g,-1,-1,-1),"negative coordinate membership");
    check(mu_sparse_voxel_grid3_contains(&g,0,0,0),"origin membership");
    check(mu_sparse_voxel_grid3_contains(&g,7,7,7),"last local voxel in brick");
    check(mu_sparse_voxel_grid3_contains(&g,8,0,0),"positive brick boundary");
    check(mu_sparse_voxel_grid3_contains(&g,-8,0,0),"negative brick boundary");
    check(mu_sparse_voxel_grid3_contains(&g,0,-8,0),"negative y brick boundary");
    check(mu_sparse_voxel_grid3_contains(&g,0,0,-8),"negative z brick boundary");
    check(!mu_sparse_voxel_grid3_contains(&g,1,0,0),"unoccupied voxel within active brick");
    check(!mu_sparse_voxel_grid3_contains(&g,100,100,100),"missing brick membership");
    check(!mu_sparse_voxel_grid3_contains(&g,INT32_MIN,INT32_MAX,INT32_MIN),
          "extreme out-of-range query is safe");
    check(!mu_sparse_voxel_grid3_contains(NULL,0,0,0),"NULL grid query is safe");
    mu_sparse_voxel_grid3_destroy(&g);

    {
        const int32_t far_x[]={0,8388608};
        const int32_t z0[]={0,0};
        check(!mu_sparse_voxel_grid3_build(&g,far_x,z0,z0,2u),"rejects span beyond Morton domain");
        check(g.brick_count==0u&&g.keys==NULL,"failed build leaves empty object");
    }
    check(mu_sparse_voxel_grid3_build(&g,NULL,NULL,NULL,0u),"empty grid builds from NULL arrays");
    check(g.brick_count==0u&&g.voxel_count==0u,"empty grid has no storage");
    mu_sparse_voxel_grid3_destroy(&g);
    printf("sparse voxel occupancy: %d checks, %d failures\n",checks,failures);
    return failures?1:0;
}
