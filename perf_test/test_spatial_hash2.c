#include "mu_spatial_hash.h"
#include <stdio.h>
#include <math.h>
#include <string.h>
#define N 129u
static int checks,failures;
static void check(int ok,const char*s){++checks;if(!ok){printf("FAIL %s\n",s);++failures;}}
int main(void)
{
    float x[N],y[N];uint32_t ids[N],i,n;uint8_t seen[N];mu_spatial_hash2 g;
    for(i=0;i<N;++i){x[i]=(float)(i%17u)-8.0f;y[i]=(float)((i*11u)%23u)-11.0f;}
    mu_spatial_hash2_init(&g);check(mu_spatial_hash2_build(&g,x,y,N,1.0f),"2D CSR grid builds");
    check(mu_spatial_hash2_cell_count(&g)>0&&mu_spatial_hash2_count(&g)==N,"2D grid basic counts");
    n=mu_spatial_hash2_query(&g,x,y,0.0f,0.0f,3.0f,ids,N);memset(seen,0,sizeof seen);
    for(i=0;i<n;++i){check(ids[i]<N&&!seen[ids[i]],"2D query IDs unique");seen[ids[i]]=1;}
    {uint32_t want=0;for(i=0;i<N;++i){float dx=x[i],dy=y[i];int h=dx*dx+dy*dy<=9.0f;want+=(uint32_t)h;check((seen[i]!=0)==h,"2D radius query matches brute force");}check(n==want,"2D query count");}
    check(mu_spatial_hash2_query(&g,x,y,0,0,3,ids,1)<=1u,"2D query respects output capacity");
    mu_spatial_hash2_destroy(&g);printf("2D spatial hash: %d checks, %d failures\n",checks,failures);return failures?1:0;
}
