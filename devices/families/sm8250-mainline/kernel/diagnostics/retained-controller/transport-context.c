/* SPDX-License-Identifier: GPL-2.0-only */
/* Real context functions; synthetic allocation/device leaves only.
 * Author: Jean Lucas <jean@4ray.co>.
 */
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef uint8_t u8;
typedef uint32_t u32;
typedef uint64_t u64;
typedef uint32_t __le32;
typedef uint64_t __le64;
typedef uint64_t dma_addr_t;
#define __iomem
#define __packed __attribute__((packed))
#define __aligned(n) __attribute__((aligned(n)))
#define BIT(n) (1UL << (n))
#define GENMASK(h,l) ((UINT32_MAX >> (31-(h))) & (UINT32_MAX << (l)))
#define FIELD_PREP(m,v) (((u32)(v) << __builtin_ctz(m)) & (m))
#define cpu_to_le32(v) (v)
#define le32_to_cpu(v) (v)
#define cpu_to_le64(v) (v)
#define GFP_KERNEL 0
#ifdef TRANSPORT_CORE_FIXTURE
static void model_read_once(const void *,void *,size_t);
static void model_write_once(void *,const void *,size_t);
#define READ_ONCE(v) ({typeof(v) value;model_read_once(&(v),&value,sizeof(value));value;})
#define WRITE_ONCE(p,v) ({typeof(p) value=(v);model_write_once(&(p),&value,sizeof(value));value;})
#else
#define READ_ONCE(v) (v)
#define WRITE_ONCE(p,v) ((p)=(v))
#endif
#define lockdep_assert_held(p) assert(*(p))
/* EXACT LAYOUTS AND CONSTANTS */
struct device { int unused; void *data; };
struct db_cfg { unsigned brstmode,pollcfg; bool db_mode; };
struct mhi_chan {
 bool offload_ch;
 struct db_cfg db_cfg;
 unsigned type,er_index,ch_state;
 struct mhi_ring tre_ring;
};
struct mhi_event {
 bool offload_ev,hw_ring;
 unsigned intmod,irq,data_type,er_index;
 struct db_cfg db_cfg;
 struct mhi_ring ring;
};
struct mhi_cmd { struct mhi_ring ring; };
struct mhi_controller {
 void *recovery; /* Diagnostic fixtures never activate the operational owner. */
 struct device *cntrl_dev;
 struct mhi_ctxt *mhi_ctxt;
 struct mhi_chan *mhi_chan;
 struct mhi_event *mhi_event;
 struct mhi_cmd *mhi_cmd;
 unsigned max_chan,total_ev_rings,hw_ev_rings;
 int dev_wake,pending_pkts,pm_mutex,pm_state;
 bool diagnostic_probe_hold,embedded_sbl,diagnostic_context_retained;
 bool diagnostic_transport_attempted;
 bool fbc_download;
 size_t rddm_size,seg_len;
 void *bhi,*bhie,*fbc_image,*rddm_image;
 void *regs; int irq[1]; const char *fw_image;
 size_t reg_len;
 dma_addr_t iova_start,iova_stop;
};
/* PRODUCTION OPERATION API */
int mhi_recovery_operation_get(struct mhi_controller *c)
{assert(c && !c->recovery);return 0;}
void mhi_recovery_operation_put(struct mhi_controller *c,int token)
{assert(c && !c->recovery && token==0);}
static bool mhi_recovery_blocked(struct mhi_controller *c)
{assert(!c->recovery);return false;}
struct allocation {void *ptr;size_t size;dma_addr_t dma;bool coherent,live;};
static struct allocation allocations[32];
static unsigned alloc_calls,dma_frees,heap_frees,fail_call;
static unsigned dma_overflow_call;
static unsigned release_order[32],release_count;
static struct device endpoint;
static void *allocate(size_t size,bool coherent,dma_addr_t *dma)
{
 unsigned index=alloc_calls++;
 assert(index<32 && size);
 if(fail_call==alloc_calls)return NULL;
 void *p=calloc(1,size);assert(p);
 allocations[index]=(struct allocation){p,size,0x100040ULL+index*0x20000ULL,coherent,true};
 if(coherent && dma_overflow_call==alloc_calls)allocations[index].dma=UINT32_MAX-15;
 if(dma)*dma=allocations[index].dma;
 return p;
}
#define kzalloc_obj(obj) allocate(sizeof(obj),false,NULL)
static void *dma_alloc_coherent(struct device *d,size_t size,dma_addr_t *dma,int flags)
{assert(d==&endpoint);return allocate(size,true,dma);}
static void release(void *ptr,size_t size,dma_addr_t dma,bool coherent)
{
 for(unsigned i=0;i<32;i++)if(allocations[i].live && allocations[i].ptr==ptr){
  assert(allocations[i].coherent==coherent);
  if(coherent)assert(allocations[i].size==size && allocations[i].dma==dma);
  release_order[release_count++]=i;
  allocations[i].live=false;free(ptr);return;
 }
 assert(!"free of unknown/already-freed allocation or aligned alias");
}
static void dma_free_coherent(struct device *d,size_t size,void *ptr,dma_addr_t dma)
{assert(d==&endpoint);dma_frees++;release(ptr,size,dma,true);}
static void kfree(void *ptr){heap_frees++;release(ptr,0,0,false);}
static void atomic_set(int *ptr,int value){*ptr=value;}
static void mhi_sfr_free(struct mhi_controller *c){(void)c;}
static unsigned live_count(void)
{unsigned n=0;for(unsigned i=0;i<32;i++)n+=allocations[i].live;return n;}
/* ACTUAL CONTEXT FUNCTIONS */
int main(int argc,char **argv)
{
 assert(argc==2);
 const char *scenario=argv[1];
 struct mhi_chan channels[128]={0};
 struct mhi_event events[6]={0};
 struct mhi_cmd commands[1]={0};
 const size_t elements[]={64,256,64,64,1024,2048};
 for(unsigned i=0;i<6;i++)events[i].ring.elements=elements[i];
 channels[80].offload_ch=true;
 struct mhi_controller c={.cntrl_dev=&endpoint,.mhi_chan=channels,.mhi_event=events,
  .mhi_cmd=commands,.max_chan=128,.total_ev_rings=6,.hw_ev_rings=2,.pm_mutex=1,
  .pm_state=MHI_PM_DISABLE,.diagnostic_probe_hold=true,.embedded_sbl=true};
 struct mhi_ctxt old_context={0};
 bool refused=true;
 bool failed_allocation=!strncmp(scenario,"allocation-",11);
 bool normal=!strcmp(scenario,"normal-destroy");
 bool repeat=!strcmp(scenario,"repeat");
 if(!strcmp(scenario,"no-hold"))c.diagnostic_probe_hold=false;
 else if(!strcmp(scenario,"not-embedded"))c.embedded_sbl=false;
 else if(!strcmp(scenario,"active-core"))c.pm_state=MHI_PM_POR;
 else if(!strcmp(scenario,"old-context"))c.mhi_ctxt=&old_context;
 else if(!strcmp(scenario,"already-retained"))c.diagnostic_context_retained=true;
 else {
  assert(!strcmp(scenario,"success")||failed_allocation||normal||repeat);
  refused=false;
 }
 if(failed_allocation){fail_call=(unsigned)atoi(scenario+11);assert(fail_call>=1 && fail_call<=11);}
 struct mhi_ctxt *initial_context=c.mhi_ctxt;
 bool initial_retained=c.diagnostic_context_retained;
 int ret=normal?mhi_init_dev_ctxt(&c):mhi_retained_alloc_contexts(&c);
 if(refused) {
  assert(ret==-ESHUTDOWN && !alloc_calls && c.mhi_ctxt==initial_context && c.diagnostic_context_retained==initial_retained);
 } else if(failed_allocation) {
  assert(ret==-ENOMEM && alloc_calls==fail_call && !live_count());
  assert(!c.mhi_ctxt && !c.diagnostic_context_retained);
  assert(dma_frees==(fail_call>1?fail_call-2:0));
  assert(heap_frees==(fail_call>1?1:0));
  assert(release_count==fail_call-1);
  for(unsigned i=0;i<release_count;i++)assert(release_order[i]==fail_call-2-i);
 } else if(normal) {
  assert(!ret && c.mhi_ctxt && !c.diagnostic_context_retained);
  mhi_deinit_dev_ctxt(&c);
  assert(!c.mhi_ctxt && !live_count() && dma_frees==10 && heap_frees==1);
 } else {
  assert(!ret && c.mhi_ctxt && c.diagnostic_context_retained);
  assert(alloc_calls==11 && live_count()==11 && !dma_frees && !heap_frees);
  struct mhi_ctxt *before=c.mhi_ctxt;
  mhi_deinit_dev_ctxt(&c);
  assert(c.mhi_ctxt==before && live_count()==11 && !dma_frees && !heap_frees);
  if(repeat){
   ret=mhi_retained_alloc_contexts(&c);
   assert(ret==-ESHUTDOWN && alloc_calls==11 && c.mhi_ctxt==before);
  }
 }
 printf("PASS: retained-context-%s allocations=%u dma_frees=%u retained=%u\n",scenario,alloc_calls,dma_frees,live_count());
 /* Test-process disposal only, after all production lifetime assertions. */
 for(unsigned i=0;i<32;i++)if(allocations[i].live)free(allocations[i].ptr);
 return 0;
}
