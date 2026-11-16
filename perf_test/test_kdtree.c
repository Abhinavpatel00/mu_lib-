#include "mu_kdtree.h"
#include <stdio.h>
#include <string.h>
#include <math.h>
#define N 257u
static int checks,failures;
static void check(int ok,const char *s){++checks;if(!ok){printf("FAIL %s\n",s);++failures;}}
int main(void)
{
    float x[N],y[N],z[N];mu_kdtree3 t;mu_aabb q;uint32_t out[N],i,n;int overflow;uint8_t seen[N];
    for(i=0;i<N;++i){x[i]=(float)(i%19u)-9.0f;y[i]=(float)((i*17u)%31u)-15.0f;z[i]=(float)((i*7u)%23u)-11.0f;}
    mu_kdtree3_init(&t);check(mu_kdtree3_build(&t,x,y,z,N),"KD tree builds");
    q.min[0]=-2;q.max[0]=3;q.min[1]=-4;q.max[1]=5;q.min[2]=-1;q.max[2]=6;
    n=mu_kdtree3_query_aabb(&t,&q,out,N,&overflow);memset(seen,0,sizeof seen);
    for(i=0;i<n;++i){check(out[i]<N&&!seen[out[i]],"KD range IDs unique");seen[out[i]]=1;}
    {uint32_t want=0;for(i=0;i<N;++i){int h=x[i]>=q.min[0]&&x[i]<=q.max[0]&&y[i]>=q.min[1]&&y[i]<=q.max[1]&&z[i]>=q.min[2]&&z[i]<=q.max[2];want+=(uint32_t)h;check((seen[i]!=0)==h,"KD range matches brute force");}check(n==want&&!overflow,"KD range count");}
    {float p[3]={0.2f,-0.4f,1.3f};mu_kdtree_nearest hit=mu_kdtree3_nearest(&t,p);float best=INFINITY;uint32_t id=0;for(i=0;i<N;++i){float a=x[i]-p[0],b=y[i]-p[1],c=z[i]-p[2],d=a*a+b*b+c*c;if(d<best){best=d;id=i;}}check(hit.found&&hit.id==id&&fabsf(hit.distance_sq-best)<1e-5f,"KD nearest matches brute force");}
    n=mu_kdtree3_query_aabb(&t,&q,out,1u,&overflow);check(overflow&&n>1u,"KD reports output truncation");
    check(!mu_kdtree3_build(&t,NULL,NULL,NULL,1u)&&t.node_count==0,"KD invalid input leaves empty");
    mu_kdtree3_destroy(&t);printf("KD-tree: %d checks, %d failures\n",checks,failures);return failures?1:0;
}
