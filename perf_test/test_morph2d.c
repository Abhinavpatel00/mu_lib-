/* Correctness gate for mu_morph2d.h. */
#include "mu_morph2d.h"

#include <math.h>
#include <stdio.h>

static int checks,failures;
static void check(int ok,const char *name)
{
    ++checks;
    if (!ok) { printf("FAIL %s\n",name); ++failures; }
}
static double area2(const mu_vec2 *p,uint32_t n)
{
    uint32_t i;
    double a=0.0;
    for (i=0;i<n;++i)
    {
        uint32_t j=(i+1u)%n;
        a+=(double)p[i][0]*p[j][1]-(double)p[i][1]*p[j][0];
    }
    return 0.5*a;
}

int main(void)
{
    mu_vec2 tri[]={{0,0},{4,0},{2,3}};
    mu_vec2 square[]={{0,0},{4,0},{4,4},{0,4}};
    mu_vec2 tri_rotated[]={{2,3},{0,0},{4,0},{2,3}};
    mu_vec2 line[]={{0,0},{1,0},{2,0}};
    mu_vec2 out[16];
    mu_morph2d m;
    uint32_t i;

    m=mu_morph2d_prepare(tri,3,square,4);
    check(m.count==4,"different vertex counts normalized");
    check(m.from_points && m.to_points,"preparation owns paired buffers");
    check(fabs(area2(m.from_points,m.count)-6.0)<1e-6,
          "added points preserve source outline");
    check(fabs(area2(m.to_points,m.count)-16.0)<1e-6,
          "target outline preserved");
    check(mu_morph2d_eval(&m,0.0f,out),"evaluate t=0");
    for (i=0;i<m.count;++i)
        check(out[i][0]==m.from_points[i][0] && out[i][1]==m.from_points[i][1],
              "t=0 exactly matches prepared source");
    check(mu_morph2d_eval(&m,1.0f,out),"evaluate t=1");
    for (i=0;i<m.count;++i)
        check(out[i][0]==m.to_points[i][0] && out[i][1]==m.to_points[i][1],
              "t=1 exactly matches prepared target");
    check(mu_morph2d_eval(&m,0.5f,out),"evaluate midpoint");
    check(mu_morph2d_eval(&m,-1.0f,out) &&
          out[0][0]==m.from_points[0][0],"t clamps below zero");
    check(mu_morph2d_eval(&m,2.0f,out) &&
          out[0][0]==m.to_points[0][0],"t clamps above one");
    mu_morph2d_free(&m);
    check(m.count==0 && !m.from_points && !m.to_points,"free resets the morph");

    /* Same triangle with a rotated start vertex and explicit closing point
     * should normalize to a stationary morph. */
    m=mu_morph2d_prepare(tri,3,tri_rotated,4);
    check(m.count==3,"repeated closing point is stripped");
    check(mu_morph2d_eval(&m,0.5f,out),"evaluate aligned identical rings");
    for (i=0;i<m.count;++i)
        check(hypot((double)out[i][0]-m.from_points[i][0],
                    (double)out[i][1]-m.from_points[i][1])<1e-6,
              "cyclic alignment avoids needless motion");
    mu_morph2d_free(&m);

    /* Reverse the square winding: preparation should normalize both to CCW. */
    {
        mu_vec2 cw[]={{0,0},{0,4},{4,4},{4,0}};
        m=mu_morph2d_prepare(square,4,cw,4);
        check(m.count==4 && area2(m.from_points,4)>0.0 &&
              area2(m.to_points,4)>0.0,"winding normalized");
        mu_morph2d_free(&m);
    }
    m=mu_morph2d_prepare(line,3,square,4);
    check(m.count==0,"zero-area input rejected");
    {
        mu_vec2 bad[]={{0,0},{1,0},{NAN,1}};
        m=mu_morph2d_prepare(bad,3,square,4);
        check(m.count==0,"non-finite ring rejected");
    }
    check(!mu_morph2d_eval(NULL,0.5f,out),"null morph evaluation rejected");
    printf("mu_morph2d: %d checks, %d failures\n",checks,failures);
    return failures?1:0;
}
