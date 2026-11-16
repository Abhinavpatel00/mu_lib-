#include "mu_rtree.h"
#include <stdio.h>
#include <string.h>
#define N 513u
static int checks,failures;
static void check(int ok,const char *s){++checks;if(!ok){printf("FAIL %s\n",s);++failures;}}
int main(void)
{
    mu_aabb b[N],q;mu_rtree3 t;uint32_t out[N],i,n;uint8_t seen[N];int overflow;
    for(i=0;i<N;++i){float x=(float)(i%23u),y=(float)((i*17u)%31u),z=(float)((i*7u)%19u);b[i].min[0]=x-.25f;b[i].max[0]=x+.25f;b[i].min[1]=y-.25f;b[i].max[1]=y+.25f;b[i].min[2]=z-.25f;b[i].max[2]=z+.25f;}
    q.min[0]=3;q.max[0]=9;q.min[1]=7;q.max[1]=20;q.min[2]=2;q.max[2]=12;
    mu_rtree3_init(&t);check(mu_rtree3_build(&t,b,N,6),"R-tree builds with non-power-of-eight leaf size");
    check(t.node_count>1u&&t.root<t.node_count,"bulk hierarchy formed");
    n=mu_rtree3_query_aabb(&t,&q,out,N,&overflow);memset(seen,0,sizeof seen);
    for(i=0;i<n;++i){check(out[i]<N&&!seen[out[i]],"R-tree IDs unique");seen[out[i]]=1;}
    {uint32_t want=0;for(i=0;i<N;++i){int h=mu_aabb_intersects_aabb(&b[i],&q);want+=(uint32_t)h;check((seen[i]!=0)==h,"R-tree query matches brute force");}check(n==want&&!overflow,"R-tree exact count");}
    n=mu_rtree3_query_aabb(&t,&q,out,1,&overflow);check(overflow&&n>1,"R-tree truncation reported");
    check(!mu_rtree3_build(&t,NULL,1,0)&&t.node_count==0,"invalid build leaves empty");
    mu_rtree3_destroy(&t);printf("R-tree: %d checks, %d failures\n",checks,failures);return failures?1:0;
}
