#include "mu_spatial_hash3.h"
#include <stdio.h>
#include <string.h>
#include <math.h>
#define N 129u
static int checks,failures;
static void check(int ok,const char*s){++checks;if(!ok){printf("FAIL %s\n",s);++failures;}}
int main(void)
{
    float x[N],y[N],z[N];mu_spatial_hash3 g;mu_aabb q;uint32_t ids[N],i,n;uint8_t seen[N];int over;
    for(i=0;i<N;++i){x[i]=(float)(i%17u)-8.25f;y[i]=(float)((i*13u)%19u)-9.5f;z[i]=(float)((i*7u)%23u)-11.0f;}
    mu_spatial_hash3_init(&g);check(mu_spatial_hash3_build(&g,x,y,z,N,1.0f),"sparse hash builds");
    check(g.cell_count<=N&&g.cell_count>1,"stores only occupied cells");
    n=mu_spatial_hash3_query_cell(&g,-9,-10,-11,ids,N,&over);
    for(i=0;i<n;++i)check(ids[i]<N,"cell range contains valid IDs");
    q.min[0]=-3.0f;q.max[0]=4.0f;q.min[1]=-2.0f;q.max[1]=5.0f;q.min[2]=-5.0f;q.max[2]=3.0f;
    n=mu_spatial_hash3_query_aabb(&g,&q,ids,N,&over);memset(seen,0,sizeof seen);
    for(i=0;i<n;++i){check(ids[i]<N&&!seen[ids[i]],"hash query IDs unique");seen[ids[i]]=1;}
    {uint32_t want=0;for(i=0;i<N;++i){int h=x[i]>=q.min[0]&&x[i]<=q.max[0]&&y[i]>=q.min[1]&&y[i]<=q.max[1]&&z[i]>=q.min[2]&&z[i]<=q.max[2];want+=(uint32_t)h;check((seen[i]!=0)==h,"hash AABB matches brute force");}check(n==want&&!over,"hash result count");}
    q.min[0]=-1e20f;q.max[0]=1e20f;q.min[1]=-1e20f;q.max[1]=1e20f;q.min[2]=-1e20f;q.max[2]=1e20f;
    check(mu_spatial_hash3_query_aabb(&g,&q,ids,N,&over)==0u&&over,"huge query reports bounded-work overflow");
    check(!mu_spatial_hash3_build(&g,(float[N]){NAN},y,z,1,1.0f)&&g.cell_count==0u,"reject non-finite coordinates and empty state");
    mu_spatial_hash3_destroy(&g);printf("3D spatial hash: %d checks, %d failures\n",checks,failures);return failures?1:0;
}
