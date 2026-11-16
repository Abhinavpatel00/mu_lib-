/* Correctness gate for mu_ccd.h: GJK distance/intersection and bounded EPA. */
#include "mu_ccd.h"

#include <math.h>
#include <stdio.h>

static int checks,failures;
static void check(int ok,const char *name)
{
    ++checks;
    if(!ok){printf("FAIL %s\n",name);++failures;}
}
static int nearf(float a,float b,float e){return fabsf(a-b)<=e;}

int main(void)
{
    mu_ccd_sphere sa={ {0,0,0},1.0f }, sb={ {3,0,0},1.0f };
    mu_ccd_convex a={mu_ccd_support_sphere,&sa},b={mu_ccd_support_sphere,&sb};
    mu_ccd_result r;
    mu_vec3 cache={0,0,0};
    mu_ccd_status status;

    status=mu_ccd_query(&a,&b,NULL,cache,&r);
    check(status==MU_CCD_SEPARATED,"separate spheres");
    check(nearf(r.distance,1.0f,1e-5f),"sphere distance");
    check(nearf(r.point_a[0],1.0f,1e-5f)&&nearf(r.point_b[0],2.0f,1e-5f),
          "sphere closest witnesses");
    check(nearf(r.normal[0],1.0f,1e-5f),"separation normal A to B");

    sb.center[0]=1.5f;
    status=mu_ccd_query(&a,&b,NULL,cache,&r);
    check(status==MU_CCD_INTERSECT,"overlapping spheres");
    check(nearf(r.penetration,0.5f,2e-3f),"sphere EPA penetration");
    check(r.normal[0]>0.99f,"sphere EPA normal");
    check(r.epa_iterations>0u,"EPA ran for overlap");

    /* Axis-aligned boxes produce an exact polytope EPA answer. */
    {
        mu_ccd_aabb ba={{-1,-1,-1},{1,1,1}};
        mu_ccd_aabb bb={{0.5f,-0.5f,-0.5f},{2.5f,0.5f,0.5f}};
        mu_ccd_convex ca={mu_ccd_support_aabb,&ba};
        mu_ccd_convex cb={mu_ccd_support_aabb,&bb};
        status=mu_ccd_query(&ca,&cb,NULL,NULL,&r);
        check(status==MU_CCD_INTERSECT,"overlapping AABBs");
        check(nearf(r.penetration,0.5f,1e-5f),"box EPA penetration exact");
        check(r.penetration_converged,"box EPA converged");
        check(r.normal[0]>0.999f,"box contact normal");
        bb.min[0]=2.0f;bb.max[0]=4.0f;
        status=mu_ccd_query(&ca,&cb,NULL,NULL,&r);
        check(status==MU_CCD_SEPARATED && nearf(r.distance,1.0f,1e-5f),
              "separated AABBs");
    }

    sb.center[0]=2.0f;
    status=mu_ccd_query(&a,&b,NULL,NULL,&r);
    check(status==MU_CCD_INTERSECT,"touching spheres count as contact");

    /* Capsule support against a sphere tests a non-polytope support mapping. */
    {
        mu_ccd_capsule cap={{-1,0,0},{1,0,0},0.5f};
        mu_ccd_sphere ball={{0,1.25f,0},0.5f};
        mu_ccd_convex ca={mu_ccd_support_capsule,&cap};
        mu_ccd_convex cb={mu_ccd_support_sphere,&ball};
        status=mu_ccd_query(&ca,&cb,NULL,NULL,&r);
        check(status==MU_CCD_SEPARATED && nearf(r.distance,0.25f,2e-4f),
              "capsule-sphere distance");
    }

    /* Point-cloud hull support map. */
    {
        mu_vec3 points[]={{-1,-1,-1},{1,-1,-1},{0,1,-1},{0,0,1}};
        mu_ccd_hull hull={points,4};
        mu_ccd_convex ch={mu_ccd_support_hull,&hull};
        mu_ccd_aabb box={{4,-0.5f,-0.5f},{5,0.5f,0.5f}};
        mu_ccd_convex cb={mu_ccd_support_aabb,&box};
        status=mu_ccd_query(&ch,&cb,NULL,NULL,&r);
        check(status==MU_CCD_SEPARATED && r.distance>2.5f,
              "convex hull support mapping");
    }

    {
        mu_ccd_convex bad={NULL,NULL};
        status=mu_ccd_query(&bad,&b,NULL,NULL,&r);
        check(status==MU_CCD_INVALID,"invalid support callback rejected");
        check(r.status==MU_CCD_INVALID,"invalid status stored in result");
    }

    printf("mu_ccd: %d checks, %d failures\n",checks,failures);
    return failures?1:0;
}
