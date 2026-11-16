#include "mu_fast_math.h"
#include <stdio.h>
#include <math.h>
static int checks,failures;
static void check(int ok,const char *name){++checks;if(!ok){printf("FAIL %s\n",name);++failures;}}
int main(void)
{
    float max_rcp=0,max_rsqrt=0,max_trig=0,max_atan=0;
    uint32_t i;
    for(i=0;i<200000u;++i)
    {
        float x=0.01f+(float)(i%10000u)*0.03125f;
        float r=mu_rcp_fast_f32(x),rr=mu_rsqrt_fast_f32(x);
        float e=fabsf((r-1.0f/x)/(1.0f/x));if(e>max_rcp)max_rcp=e;
        e=fabsf((rr-1.0f/sqrtf(x))/(1.0f/sqrtf(x)));if(e>max_rsqrt)max_rsqrt=e;
    }
    for(i=0;i<=200000u;++i)
    {
        float x=-3.14159265358979323846f+(6.2831853071795864769f*(float)i/200000.0f),s,c;
        mu_sincos_fast_f32(x,&s,&c);
        {float e=fabsf(s-sinf(x));if(e>max_trig)max_trig=e;e=fabsf(c-cosf(x));if(e>max_trig)max_trig=e;}
    }
    for(i=0;i<300000u;++i)
    {
        float x=((float)(i%20001u)-10000.0f)*0.1f;
        float y=((float)((i*7919u)%20001u)-10000.0f)*0.1f;
        float e=fabsf(mu_atan2_fast_f32(y,x)-atan2f(y,x));if(e>max_atan)max_atan=e;
    }
    check(max_rcp<5e-4f,"reciprocal estimate error bound");
    check(max_rsqrt<5e-4f,"reciprocal square-root estimate error bound");
    check(max_trig<2e-6f,"bounded sincos polynomial error bound");
    check(max_atan<5e-4f,"atan2 approximation error bound");
    check(isinf(mu_rsqrt_fast_f32(0.0f)),"rsqrt zero fallback");
    check(mu_sin_fast_f32(4.0f)==sinf(4.0f),"sine wide-angle fallback");
    check(mu_cos_fast_f32(-4.0f)==cosf(-4.0f),"cosine wide-angle fallback");
    check(mu_atan2_fast_f32(0.0f,0.0f)==atan2f(0.0f,0.0f),"atan2 zero fallback");
    check(mu_atan2_fast_f32(FLT_MIN,FLT_MAX)==atan2f(FLT_MIN,FLT_MAX),"atan2 overflow-ratio fallback");
    check(isnan(mu_rsqrt_fast_f32(-1.0f)),"rsqrt negative-domain fallback");
    printf("fast math: %d checks, %d failures; max rel/abs errors rcp %.3g rsqrt %.3g trig %.3g atan2 %.3g\n",
           checks,failures,max_rcp,max_rsqrt,max_trig,max_atan);
    return failures?1:0;
}
