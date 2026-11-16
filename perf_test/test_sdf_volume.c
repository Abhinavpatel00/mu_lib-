#include "mu_sdf_volume.h"
#include "mu_vdb_tree.h"
#include <stdio.h>
#include <math.h>
static int checks,failures;
static void check(int ok,const char*s){++checks;if(!ok){printf("FAIL %s\n",s);++failures;}}
int main(void)
{
    int32_t bx[]={0,-1},by[]={0,0},bz[]={0,0};float samples[1024],origin[3]={0,0,0};uint32_t i;
    mu_sdf_volume3 v;mu_vdb_tree3 tree;mu_sdf_volume3_init(&v);mu_vdb3_init(&tree);
    for(i=0;i<512u;++i){samples[i]=4.0f;samples[512u+i]=2.0f;}
    check(mu_sdf_volume3_build(&v,bx,by,bz,samples,2,1.0f,origin,10.0f),"SDF brick build");
    check(v.brick_count==2,"SDF bricks Morton sorted");
    check(mu_sdf_volume3_get(&v,-8,0,0)==2.0f,"negative brick sample");
    check(mu_sdf_volume3_get(&v,0,0,0)==4.0f,"positive brick sample");
    check(mu_sdf_volume3_get(&v,8,0,0)==10.0f,"missing brick background");
    check(fabsf(mu_sdf_volume3_sample_lattice(&v,-0.5f,0,0)-3.0f)<1e-5f,"trilinear interpolation across brick boundary");
    check(fabsf(mu_sdf_volume3_sample_world(&v,0,0,0)-4.0f)<1e-5f,"world to lattice sampling");
    check(mu_vdb_tree3_build(&tree,&v),"VDB-style hierarchy builds from scalar volume");
    for(i=0;i<40u;++i){int32_t x=(int32_t)i-16;check(mu_vdb_tree3_get(&tree,x,0,0)==mu_sdf_volume3_get(&v,x,0,0),"tree lookup matches sorted brick volume");}
    check(fabsf(mu_vdb_tree3_sample_lattice(&tree,-0.5f,0,0)-3.0f)<1e-5f,"tree trilinear sample");
    mu_vdb3_destroy(&tree);mu_sdf_volume3_destroy(&v);
    {
        int32_t dupx[]={0,0},zero[]={0,0};float vals[1024]={0};
        check(!mu_sdf_volume3_build(&v,dupx,zero,zero,vals,2,1.0f,origin,1.0f),"duplicate active brick rejected");
        check(v.brick_count==0u,"failed SDF build leaves empty volume");
    }
    check(mu_sdf_volume3_build(&v,NULL,NULL,NULL,NULL,0,0.5f,origin,7.0f),"empty SDF volume initializes background");
    check(mu_sdf_volume3_sample_lattice(&v,100,2,3)==7.0f,"empty volume returns background");
    check(mu_vdb_tree3_build(&tree,&v),"empty VDB tree initializes");
    check(mu_vdb_tree3_get(&tree,0,0,0)==7.0f,"empty tree returns background");
    mu_vdb3_destroy(&tree);mu_sdf_volume3_destroy(&v);
    printf("SDF volume: %d checks, %d failures\n",checks,failures);return failures?1:0;
}
