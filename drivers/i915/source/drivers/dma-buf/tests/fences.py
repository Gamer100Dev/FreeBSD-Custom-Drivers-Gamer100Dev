"""Compile the production functions with instrumented userland allocators and references."""
from pathlib import Path
import tempfile, subprocess

def section(name, start, end):
    s=(Path(__file__).resolve().parents[1]/name).read_text()
    i=s.index(start)
    return s[i:s.index(end,i)]

code=r'''
#include <sys/param.h>
#include <stdio.h>
#include <stdlib.h>
#include <errno.h>
#include <stdint.h>
#include <stdbool.h>
#include <assert.h>
#include <string.h>
struct dma_fence {int refs, context, seq, done; unsigned long flags;};
struct dma_fence_array {struct dma_fence base; unsigned num_fences; struct dma_fence **fences; void *callbacks[];};
struct dma_fence_unwrap {struct dma_fence *chain;};
struct dma_resv {struct dma_fence **items; unsigned count; bool restart;};
struct dma_resv_iter {struct dma_resv *obj; unsigned index,num_fences; bool restarted;
    struct dma_fence *fence, **fences; unsigned usage, fence_usage;};
enum dma_resv_usage {ALL};
static int fail, calls, live;
static void *alloc(size_t n) {
    if (++calls==fail) return NULL;
    void *p=calloc(1,n); assert(p); ++live; return p;
}
static void drop(void *p){ if(p) {assert(--live>=0);free(p);} }
static struct dma_fence *dma_fence_get(struct dma_fence *p){assert(p && p->refs++>0);return p;}
static void dma_fence_put(struct dma_fence *p){if(p) assert(--p->refs>=1);}
static struct dma_fence stub={1};
static struct dma_fence *dma_fence_allocate_private_stub(int t){stub.seq=t;return dma_fence_get(&stub);}
static void dma_fence_array_init(struct dma_fence_array *a,unsigned n,struct dma_fence **f,int ctx,int seq,bool any){
    a->num_fences=n;a->fences=f;
}
static struct dma_fence_array *dma_fence_array_create(unsigned n,struct dma_fence **f,int ctx,int seq,bool any){
    struct dma_fence_array *a=alloc(sizeof(*a));
    if(a) dma_fence_array_init(a,n,f,ctx,seq,any);
    return a;
}
#define dma_fence_context_alloc(n) 1
#define dma_fence_timestamp(f) ((f)->seq)
#define dma_fence_is_later(a,b) ((a)->seq > (b)->seq)
#define dma_fence_is_signaled(f) ((f)->done)
#define dma_fence_unwrap_for_each(f,it,head) for ((f)=(it)->chain=dma_fence_get(head);(f);dma_fence_put(f),(f)=NULL)
#define dma_resv_iter_begin(c,o,u) (*(c)=(struct dma_resv_iter){.obj=(o),.num_fences=(o)->count})
#define dma_resv_iter_is_restarted(c) ((c)->restarted)
#define dma_resv_iter_end(c) ((void)0)
static struct dma_fence *next(struct dma_resv_iter *c){
    c->restarted=(c->index==0 || (c->index==c->num_fences && c->obj->restart));
    return c->index<c->num_fences? c->obj->items[c->index++] : NULL;
}
#define dma_resv_for_each_fence_unlocked(c,f) for(;(f=next(c)) != NULL;)
#define dma_fence_free(p) drop(p)
#define to_dma_fence_array(f) ((struct dma_fence_array *)(f))
#define malloc(n,t,m) alloc(n)
#define mallocarray(n,s,t,m) alloc((n)*(s))
#define free(p,t) drop(p)
#define ktime_t int
#define ns_to_ktime(t) (t)
#define ktime_after(a,b) ((a)>(b))
#define sort(a,n,s,cmp,u) qsort(a,n,s,cmp)
#define DMA_ARRAY_PACKED_BIT 3
#define set_bit(i,p) (*(p)|=1UL<<(i))
#define test_bit(i,p) (*(p)&(1UL<<(i)))
#define CTASSERT(e) _Static_assert((e),#e)
'''
code+=r'''
#define dma_resv_list_entry(list,i,obj,f,u) (*(f)=(list)[i],*(u)=0)
#define dma_resv_iter_restart_unlocked(c) abort()
#define dma_fence_get_rcu(f) dma_fence_get(f)
'''
code+=section("dma-resv.c","static void dma_resv_iter_walk_unlocked","/**\n * dma_resv_iter_first_unlocked")
code+=section("dma-fence-array.c","static void\ndma_fence_array_release","struct dma_fence *\ndma_fence_array_first")
code+=section("dma-fence-array.c","struct dma_fence_array *\ndma_fence_array_pack","/*\n * Create a custom fence array")
code+=section("dma-fence-unwrap.c","static int fence_cmp","EXPORT_SYMBOL_GPL(__dma_fence_unwrap_merge)")
code+=section("dma-resv.c","static int dma_resv_collect","/**\n * dma_resv_get_fences")
code+=section("dma-resv.c","int dma_resv_get_singleton","EXPORT_SYMBOL_GPL(dma_resv_get_singleton)")
code+=r'''
int main(void){
    struct dma_fence f[65], *v[65], *r;
    struct dma_fence_unwrap it[65];
    unsigned tests=0;
    f[0]=(struct dma_fence){.refs=2};
    struct dma_resv_iter empty={.fence=&f[0]};
    dma_resv_iter_walk_unlocked(&empty);
    assert(empty.fence==NULL && f[0].refs==1);
    for(int n=0;n<=65;n++) for(int kind=0;kind<5;kind++) for(fail=0;fail<=7;fail++){
        calls=0;
        for(int i=0;i<n;i++){f[i]=(struct dma_fence){1,kind==1?i%2:i,i,kind==2};v[i]=&f[i];}
        int count=kind==1?MIN(n,2):kind==2||kind==4?0:n;
        if(kind<3){
            r=__dma_fence_unwrap_merge(n,v,it);
            if(!count)assert(r==&stub && r->seq==MAX(0,n-1));
        }else{
            struct dma_resv o={v,n,kind==4};r=NULL;
            int err=dma_resv_get_singleton(&o,ALL,&r);
            assert(err==((fail && calls==fail)?-ENOMEM:0));
            if(!count)assert(!r);
        }
        if(!r && count)assert(fail && calls==fail);
        if(r && count<=1) {assert(r==(count?v[0]:&stub)); dma_fence_put(r);}
        if(r && count>1){
            struct dma_fence_array *a=(void *)r;assert(a->num_fences==(unsigned)count);
            for(int i=0;i<count;i++)assert(a->fences[i]==v[kind==1?i+2*((n-1-i)/2):i]);
            dma_fence_array_release(r);
        }
        assert(!live && stub.refs==1);
        for(int i=0;i<n;i++)assert(f[i].refs==1);
        ++tests;
    }
    printf("PASS %u merge and reservation tests\n",tests);
}
'''
with tempfile.TemporaryDirectory() as d:
    exe=Path(d)/'fences'
    subprocess.run(['cc','-x','c','-std=c11','-O2','-o',exe,'-'],input=code,text=True,check=True)
    subprocess.run([exe],check=True)
