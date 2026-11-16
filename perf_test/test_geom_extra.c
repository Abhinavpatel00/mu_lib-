#include "mu_geom_extra.h"
#include <stdio.h>
#include <math.h>
static int checks,failures;
static void check(int ok,const char *n){++checks;if(!ok){printf("FAIL %s\n",n);++failures;}}
int main(void)
{
    mu_aabb2 b={{-1.0f,-1.0f},{1.0f,1.0f}};
    mu_ray2 r={{-3.0f,0.0f},{1.0f,0.0f}};
    mu_circle2 c={{0.0f,0.0f},1.0f};
    mu_hit2 h2=mu_ray2_aabb(&r,&b),hc;
    mu_plane3 p={{0.0f,1.0f,0.0f},-2.0f};
    mu_ray ray={{0.0f,0.0f,0.0f},{0.0f,1.0f,0.0f}};
    mu_hit hp=mu_ray_plane3(&ray,&p);
    mu_frustum3 f={{{{1,0,0},1},{{-1,0,0},1},{{0,1,0},1},{{0,-1,0},1},{{0,0,1},1},{{0,0,-1},1}}};
    mu_aabb box={{-0.5f,-0.5f,-0.5f},{0.5f,0.5f,0.5f}};
    mu_sphere sphere={{2.0f,0.0f,0.0f},0.5f};
    int32_t cell[3];float origin[3]={0,0,0};uint32_t flat;
    check(mu_aabb2_intersects(&b,&b),"2D inclusive AABB overlap");
    check(mu_aabb2_contains_point(&b,(float[2]){1,0}),"2D AABB point edge");
    check(fabsf(mu_aabb2_distance_sq(&b,(float[2]){3,0})-4.0f)<1e-6f,"2D AABB squared distance");
    check(h2.hit&&h2.t==2.0f&&h2.normal[0]==-1.0f,"2D ray AABB hit");
    hc=mu_ray2_circle(&r,&c);check(hc.hit&&fabsf(hc.t-2.0f)<1e-6f,"2D ray circle hit");
    check(mu_circle2_contains_point(&c,(float[2]){0,0}),"circle containment");
    check(hp.hit&&hp.t==2.0f&&fabsf(mu_plane3_distance(&p,hp.point))<1e-6f,"ray plane intersection");
    check(mu_frustum3_intersects_aabb(&f,&box),"frustum contains central AABB");
    check(!mu_frustum3_intersects_sphere(&f,&sphere),"frustum rejects outside sphere");
    check(mu_sphere_intersects_aabb(&sphere,&(mu_aabb){{1.5f,-0.1f,-0.1f},{2.5f,0.1f,0.1f}}),"sphere AABB intersection");
    check(mu_point_to_cell3(-0.1f,8.0f,16.0f,origin,8.0f,cell)&&cell[0]==-1&&cell[1]==1&&cell[2]==2,"negative-safe point cell");
    check(mu_cell3_flatten(1,2,3,4,4,4,&flat)&&flat==57u,"flat cell index");
    check(!mu_cell3_flatten(4,0,0,4,4,4,&flat),"flat cell bounds check");
    check(!mu_cell3_flatten(0,UINT32_MAX-1u,UINT32_MAX-1u,UINT32_MAX,UINT32_MAX,UINT32_MAX,&flat),"flat index rejects overflow");
    check(!mu_point_to_cell2(INFINITY,0,0,0,1,(int32_t[2]){0,0}),"reject non-finite point");
    printf("extra geometry: %d checks, %d failures\n",checks,failures);return failures?1:0;
}
