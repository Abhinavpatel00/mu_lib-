/* Approximate libm alternatives vs standard libm, identical bounded inputs.
 * These are candidates, not universal wins: measure the real call site. */
#define MU_BENCH_IMPLEMENTATION 1
#include "mu_bench.h"
#include "mu_fast_math.h"
#define N 4096u
static float x[N],y[N];
static int seeded;
static void seed(void)
{
    uint32_t i;if(seeded)return;
    for(i=0;i<N;++i){float u=(float)(i*2654435761u%N)/(float)N;x[i]=0.125f+u*15.75f;y[i]=-3.1415926f+u*6.2831852f;}
    seeded=1;
}
#define SETUP(n) MU_BENCH_SETUP(fast_math,n) { (void)state; seed(); }

MU_BENCH(fast_math,div_libm)
{uint32_t i;MU_BENCH_ITERATE(i){float v=1.0f/x[i&(N-1u)];MU_BENCH_DO_NOT_OPTIMIZE(v);}}
SETUP(div_libm)
MU_BENCH(fast_math,rcp_estimate)
{uint32_t i;MU_BENCH_ITERATE(i){float v=mu_rcp_fast_f32(x[i&(N-1u)]);MU_BENCH_DO_NOT_OPTIMIZE(v);}}
SETUP(rcp_estimate)

MU_BENCH(fast_math,rsqrt_libm)
{uint32_t i;MU_BENCH_ITERATE(i){float v=1.0f/sqrtf(x[i&(N-1u)]);MU_BENCH_DO_NOT_OPTIMIZE(v);}}
SETUP(rsqrt_libm)
MU_BENCH(fast_math,rsqrt_estimate)
{uint32_t i;MU_BENCH_ITERATE(i){float v=mu_rsqrt_fast_f32(x[i&(N-1u)]);MU_BENCH_DO_NOT_OPTIMIZE(v);}}
SETUP(rsqrt_estimate)

MU_BENCH(fast_math,sin_libm)
{uint32_t i;MU_BENCH_ITERATE(i){float v=sinf(y[i&(N-1u)]);MU_BENCH_DO_NOT_OPTIMIZE(v);}}
SETUP(sin_libm)
MU_BENCH(fast_math,sin_poly)
{uint32_t i;MU_BENCH_ITERATE(i){float v=mu_sin_fast_f32(y[i&(N-1u)]);MU_BENCH_DO_NOT_OPTIMIZE(v);}}
SETUP(sin_poly)

MU_BENCH(fast_math,atan2_libm)
{uint32_t i;MU_BENCH_ITERATE(i){uint32_t j=i&(N-1u);float v=atan2f(y[j],x[j]);MU_BENCH_DO_NOT_OPTIMIZE(v);}}
SETUP(atan2_libm)
MU_BENCH(fast_math,atan2_approx)
{uint32_t i;MU_BENCH_ITERATE(i){uint32_t j=i&(N-1u);float v=mu_atan2_fast_f32(y[j],x[j]);MU_BENCH_DO_NOT_OPTIMIZE(v);}}
SETUP(atan2_approx)

MU_BENCH_MAIN()
