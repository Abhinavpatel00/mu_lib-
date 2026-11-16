#include "../mu/mu_alloc_stats.h"
#include <assert.h>
#include <stdint.h>
#include <stdlib.h>
#include <stddef.h>
#include <string.h>

typedef struct test_heap { int fail_next; } test_heap;
static void* test_alloc(void* u,size_t n){test_heap*h=(test_heap*)u;if(h->fail_next){h->fail_next=0;return NULL;}return malloc(n);}
static void* test_realloc(void* u,void*p,size_t n){test_heap*h=(test_heap*)u;if(h->fail_next){h->fail_next=0;return NULL;}return realloc(p,n);}
static void test_free(void*u,void*p){(void)u;free(p);}

int main(void)
{
    mu_alloc_stats s;
    mu_alloc_stats_snapshot st;
    test_heap heap={0};
    unsigned char* p;
    assert(mu_alloc_stats_init(&s,NULL,NULL,NULL,NULL));
    assert(!mu_alloc_stats_init(&s,test_alloc,NULL,test_free,&heap));
    assert(mu_alloc_stats_init(&s,test_alloc,test_realloc,test_free,&heap));
    assert(mu_alloc_stats_alloc(&s,0)==NULL);
    p=(unsigned char*)mu_alloc_stats_alloc(&s,37);
    assert(p!=NULL);
    assert(((uintptr_t)p % (uintptr_t)_Alignof(max_align_t))==0);
    memset(p,0x5a,37);
    st=mu_alloc_stats_get(&s);
    assert(st.current_bytes==37 && st.peak_bytes==37);
    assert(st.current_allocations==1 && st.allocation_calls==1 && st.total_bytes==37);

    p=(unsigned char*)mu_alloc_stats_realloc(&s,p,91);
    assert(p!=NULL);
    {size_t i;for(i=0;i<37;++i)assert(p[i]==0x5a);}
    st=mu_alloc_stats_get(&s);
    assert(st.current_bytes==91 && st.peak_bytes==91 && st.realloc_calls==1);
    assert(st.total_bytes==128);

    heap.fail_next=1;
    assert(mu_alloc_stats_realloc(&s,p,2048)==NULL);
    assert(p[0]==0x5a);
    assert(mu_alloc_stats_get(&s).current_bytes==91);
    assert(mu_alloc_stats_get(&s).failed_calls==1);

    {
        unsigned char* q=(unsigned char*)mu_alloc_stats_calloc(&s,8,16);
        size_t i;assert(q!=NULL);
        for(i=0;i<128;++i)assert(q[i]==0);
        assert(mu_alloc_stats_get(&s).current_bytes==219);
        mu_alloc_stats_free(&s,q);
    }
    assert(mu_alloc_stats_calloc(&s,SIZE_MAX,2)==NULL);
    assert(mu_alloc_stats_get(&s).failed_calls==2);
    mu_alloc_stats_reset_peak(&s);
    assert(mu_alloc_stats_get(&s).peak_bytes==91);
    mu_alloc_stats_free(&s,p);
    st=mu_alloc_stats_get(&s);
    assert(st.current_bytes==0 && st.current_allocations==0);
    assert(st.peak_bytes==91 && st.free_calls==2);

    p=(unsigned char*)mu_alloc_stats_alloc(&s,13);
    assert(p!=NULL);
    assert(mu_alloc_stats_realloc(&s,p,0)==NULL);
    assert(mu_alloc_stats_get(&s).current_bytes==0);
    return 0;
}
