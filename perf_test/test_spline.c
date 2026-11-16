/* Correctness gate for mu_spline.h and the spline-driven shape generator. */
#include "mu_spline.h"
#include "mu_shapes.h"

#include <math.h>
#include <stdio.h>

static int checks, failures;
static void check(int ok, const char *name)
{
    ++checks;
    if (!ok) { printf("FAIL %s\n", name); ++failures; }
}
static int nearf(float a, float b, float eps) { return fabsf(a-b) <= eps; }

int main(void)
{
    mu_vec3 bezier_points[] = {
        {0,0,0}, {0,1,0}, {1,1,0}, {1,0,0}
    };
    mu_spline bezier = { bezier_points, 4, MU_SPLINE_BEZIER, 0 };
    mu_vec3 p, d, samples[16];
    mu_vec3 line_points[] = { {0,0,0}, {1,0,0}, {10,0,0} };
    mu_spline line = { line_points, 3, MU_SPLINE_CATMULL_ROM, 0 };
    mu_vec3 loop_points[] = { {1,0,0}, {0,0,1}, {-1,0,0}, {0,0,-1} };
    mu_spline loop = { loop_points, 4, MU_SPLINE_CATMULL_ROM, 1 };
    mu_vec3 bez_loop_points[] = {
        {1,0,0}, {1,1,0}, {-1,1,0}, {-1,0,0},
        {-1,-1,0}, {1,-1,0}, {1,0,0}
    };
    mu_spline bez_loop = { bez_loop_points, 7, MU_SPLINE_BEZIER, 1 };
    int i;

    check(mu_spline_valid(&bezier), "valid cubic Bezier");
    mu_spline_eval(&bezier, 0.0f, p);
    check(nearf(p[0],0,1e-6f) && nearf(p[1],0,1e-6f), "Bezier start endpoint");
    mu_spline_eval(&bezier, 1.0f, p);
    check(nearf(p[0],1,1e-6f) && nearf(p[1],0,1e-6f), "Bezier end endpoint");
    mu_spline_eval(&bezier, 0.5f, p);
    check(nearf(p[0],0.5f,1e-6f) && nearf(p[1],0.75f,1e-6f), "Bezier midpoint");
    mu_spline_tangent(&bezier, 0.0f, d);
    check(nearf(d[0],0,1e-6f) && nearf(d[1],3,1e-6f), "analytic Bezier tangent");

    check(mu_spline_resample(&line, samples, 9, 48)==9, "arc-length resample succeeds");
    check(nearf(samples[0][0],0,1e-5f) && nearf(samples[8][0],10,1e-5f), "open resample endpoints");
    for (i=1;i<9;++i)
    {
        check(fabsf((samples[i][0]-samples[i-1][0])-1.25f)<0.08f,
              "arc-length spacing on straight Catmull curve");
        check(samples[i][0] >= -1e-5f && samples[i][0] <= 10.00001f,
              "centripetal Catmull avoids uneven-spacing overshoot");
    }
    {
        float t=0.37f, dt=1e-3f;
        mu_vec3 a,b,analytic;
        mu_spline_eval(&line,t-dt,a); mu_spline_eval(&line,t+dt,b);
        mu_spline_tangent(&line,t,analytic);
        check(fabsf((b[0]-a[0])/(2.0f*dt)-analytic[0])<0.02f,
              "Catmull analytic tangent matches finite difference");
    }

    check(mu_spline_sample(&loop, samples, 8)==8, "closed sample succeeds");
    check(mu_vec3_distance(samples[0], samples[7]) > 0.1f, "closed samples omit duplicate endpoint");
    mu_spline_eval(&loop, 0.0f, p);
    mu_spline_eval(&loop, 1.0f, d);
    check(mu_vec3_distance(p,d)<1e-6f, "closed Catmull wraps at t=1");
    check(mu_spline_valid(&bez_loop), "closed Bezier accepts matching endpoints");
    mu_spline_eval(&bez_loop, 0.0f, p);
    mu_spline_eval(&bez_loop, 1.0f, d);
    check(mu_vec3_distance(p,d)<1e-6f, "closed Bezier wraps at t=1");
    check(mu_spline_resample(&bez_loop,samples,12,32)==12,
          "closed Bezier arc-length resample");
    check(mu_vec3_distance(samples[0],samples[11])>0.1f,
          "closed Bezier samples omit duplicated endpoint");

    {
        mu_shape tube = mu_shape_spline_tube(&loop, 32, 24, 0.08f, 8, 0);
        char err[128];
        check(tube.npoints > 0 && tube.ntriangles > 0, "spline tube generated");
        check(mu_shape_validate(&tube, err, sizeof err), "spline tube validates");
        mu_shape_free(&tube);
    }
    {
        mu_spline bad = { bezier_points, 3, MU_SPLINE_BEZIER, 0 };
        check(!mu_spline_valid(&bad), "invalid Bezier control count rejected");
        mu_spline_eval(&bad, 0.5f, p);
        check(nearf(p[0],0,1e-6f) && nearf(p[1],0,1e-6f), "invalid eval returns zero");
    }
    printf("mu_spline: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
