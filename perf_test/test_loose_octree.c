#include "mu_loose_octree.h"
#include <stdio.h>
#include <string.h>
#define N 127u
static int checks,failures;
static void check(int ok,const char*s){++checks;if(!ok){printf("FAIL %s\n",s);++failures;}}
int main(void)
{
    mu_aabb b[N],q;mu_loose_octree3 t;uint32_t ids[N],i,n;uint8_t seen[N];int over;
    for(i=0;i<N;++i){float x=(float)(i%13u)-6.0f,y=(float)((i*7u)%17u)-8.0f,z=(float)((i*11u)%19u)-9.0f,r=(i%9u==0u)?1.5f:0.2f;b[i].min[0]=x-r;b[i].max[0]=x+r;b[i].min[1]=y-r;b[i].max[1]=y+r;b[i].min[2]=z-r;b[i].max[2]=z+r;}
    mu_loose_octree3_init(&t);check(mu_loose_octree3_build(&t,b,N,4,1.5f),"loose octree builds");
    q.min[0]=-2;q.max[0]=3;q.min[1]=-3;q.max[1]=4;q.min[2]=-4;q.max[2]=1;
    n=mu_loose_octree3_query_aabb(&t,&q,ids,N,&over);memset(seen,0,sizeof seen);
    for(i=0;i<n;++i){check(ids[i]<N&&!seen[ids[i]],"octree result IDs unique");seen[ids[i]]=1;}
    {uint32_t want=0;for(i=0;i<N;++i){int h=mu_aabb_intersects_aabb(&b[i],&q);want+=(uint32_t)h;check((seen[i]!=0)==h,"loose octree matches brute force");}check(n==want&&!over,"octree exact result count");}
    n=mu_loose_octree3_query_aabb(&t,&q,ids,1,&over);check(over&&n>1,"octree output truncation");
    check(!mu_loose_octree3_build(&t,NULL,1,0,1.5f)&&t.node_count==0,"invalid build empties object");
    check(!mu_loose_octree3_build(&t,b,N,4,2.5f),"reject invalid looseness");
    mu_loose_octree3_destroy(&t);printf("loose octree: %d checks, %d failures\n",checks,failures);return failures?1:0;
}
