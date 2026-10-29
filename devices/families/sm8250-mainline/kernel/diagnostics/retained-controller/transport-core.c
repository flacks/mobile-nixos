/* SPDX-License-Identifier: GPL-2.0-only */
/* Transaction-private device peer for the real retained transport core.
 * Author: Jean Lucas <jean@4ray.co>.
 */
#define U32_MAX UINT32_MAX
#define ARRAY_SIZE(a) (sizeof(a)/sizeof((a)[0]))
#define FIELD_GET(m,v) (((u32)(v)&(m))>>__builtin_ctz(m))
#define upper_32_bits(v) ((u32)((u64)(v)>>32))
#define lower_32_bits(v) ((u32)(v))
#define le64_to_cpu(v) (v)
#define EXPORT_SYMBOL_GPL(n)
#define BUILD_BUG_ON(v) _Static_assert(!(v),"invalid ABI assumption")
/* CORE CONSTANTS AND API */
struct peer {
 const char *scenario;
 struct mhi_controller *c;
 struct mhi_retained_transport_result *result;
 u32 regs[1024];
 unsigned reads,writes,config_writes,doorbells,db_high_mask,db_low_mask;
 unsigned m0_requests,sleeps,producer_reads,payload_reads;
 unsigned write_seq,write_barrier_seq,read_seq,read_barrier_seq;
 unsigned write_barriers,read_barriers,forbidden;
 unsigned config_write_mask,config_ack_mask;
 unsigned write_error,bad_ack,read_error,ignore_write,doorbell_error,early_read_error;
 bool request_error,emit_pending;
 unsigned epoch_reads;
};
static struct peer hardware;
static void peer_event(unsigned type,unsigned state)
{
 struct peer *h=&hardware;struct mhi_ring *r=&h->c->mhi_event[0].ring;
 unsigned index=(unsigned)((le64_to_cpu(h->c->mhi_ctxt->er_ctxt[0].rp)-r->iommu_base)/16);
 assert(index<63);
 struct mhi_ring_element *t=r->base+index*16;
 t->dword[0]=cpu_to_le32(state<<24);t->dword[1]=cpu_to_le32(type<<16);
 h->c->mhi_ctxt->er_ctxt[0].rp=cpu_to_le64(r->iommu_base+(index+1)*16);
}
static void peer_publish_requested(struct peer *h)
{
  const char *n=h->scenario;
  unsigned type=MHI_PKT_TYPE_STATE_CHANGE_EVENT,state=MHI_STATE_M0,count=1;
  if(!strcmp(n,"wrong-event"))type=MHI_PKT_TYPE_TX_EVENT;
  if(!strcmp(n,"wrong-state"))state=MHI_STATE_M2;
  if(!strcmp(n,"wrong-event-EE")){type=MHI_PKT_TYPE_EE_EVENT;state=MHI_EE_AMSS;}
  if(!strcmp(n,"no-M0-event")||!strcmp(n,"producer-backward-post")||!strcmp(n,"delayed-event"))state=MHI_STATE_M1;
  if(!strcmp(n,"last-credit"))count=63;
  if(strcmp(n,"status-only") && strcmp(n,"stale-event") && strcmp(n,"last-poll") && strcmp(n,"ignored-request") && strcmp(n,"pre-request-gap")){
   for(unsigned i=0;i<count;i++)peer_event(i+1<count?MHI_PKT_TYPE_EE_EVENT:type,i+1<count?MHI_EE_SBL:state);
  }
  if(!strcmp(n,"M0-then-syserr-event"))peer_event(MHI_PKT_TYPE_STATE_CHANGE_EVENT,MHI_STATE_SYS_ERR);
  if(!strcmp(n,"M0-then-M1"))peer_event(MHI_PKT_TYPE_STATE_CHANGE_EVENT,MHI_STATE_M1);
  h->emit_pending=false;
}
static uintptr_t member_address(const void *context,size_t member)
{return (uintptr_t)context+member;}
static void model_read_once(const void *address,void *out,size_t size)
{
 struct mhi_controller *c=hardware.c;
 if(c && c->mhi_ctxt && c->mhi_ctxt->er_ctxt && c->mhi_event){
  uintptr_t a=(uintptr_t)address;
  uintptr_t rp=member_address(&c->mhi_ctxt->er_ctxt[0],offsetof(struct mhi_event_ctxt,rp));
  uintptr_t base=(uintptr_t)c->mhi_event[0].ring.base;
  if(a==rp || a==rp+4){
   assert(size==4 && !(a&3));hardware.producer_reads++;hardware.read_seq++;
  } else if(base && a>=base && a<base+c->mhi_event[0].ring.len){
   assert(size==4 && hardware.read_seq && hardware.read_barrier_seq==hardware.read_seq);
   hardware.payload_reads++;
  }
 }
 memcpy(out,address,size);
 if(c && c->mhi_ctxt && c->mhi_ctxt->er_ctxt && hardware.m0_requests && hardware.emit_pending &&
    hardware.producer_reads%5==0 && (uintptr_t)address==member_address(&c->mhi_ctxt->er_ctxt[0],offsetof(struct mhi_event_ctxt,rp))+4)
  peer_publish_requested(&hardware);

 if(c && c->mhi_ctxt && c->mhi_ctxt->er_ctxt && !hardware.m0_requests && hardware.producer_reads==5 &&
    (uintptr_t)address==member_address(&c->mhi_ctxt->er_ctxt[0],offsetof(struct mhi_event_ctxt,rp))+4 &&
    !strcmp(hardware.scenario,"pre-request-gap"))peer_event(MHI_PKT_TYPE_STATE_CHANGE_EVENT,MHI_STATE_M0);

 if(c && c->mhi_ctxt && c->mhi_ctxt->er_ctxt && size==4){
  uintptr_t rp=member_address(&c->mhi_ctxt->er_ctxt[0],offsetof(struct mhi_event_ctxt,rp));
  const char *n=hardware.scenario;unsigned k=hardware.producer_reads;
  u32 v=0,base=lower_32_bits(c->mhi_event[0].ring.iommu_base);bool override=false;
  if((uintptr_t)address==rp+4){
   if((!strcmp(n,"producer-high-first") && k==1)||(!strcmp(n,"producer-high-middle") && k==3)||(!strcmp(n,"producer-high-last") && k==5)){v=1;override=true;}
  }else if((uintptr_t)address==rp){
   if(!strcmp(n,"post-request-unstable") && hardware.m0_requests && k==9){v=base+16;override=true;}
   if(!strcmp(n,"producer-below")){v=base-16;override=true;}
   if(!strcmp(n,"producer-outside")){v=base+1024;override=true;}
   if(!strcmp(n,"producer-unaligned-second") && k==4){v=base+1;override=true;}
   if(!strcmp(n,"producer-advancing") && !hardware.m0_requests && k==2){v=base;override=true;}
   if(!strcmp(n,"baseline-budget")){v=base+(k%5==2?0:16);override=true;}
  }
  if(override)memcpy(out,&v,sizeof(v));
 }
 if(c && c->mhi_ctxt && c->mhi_ctxt->er_ctxt && size==4 &&
    hardware.scenario && !hardware.m0_requests && (uintptr_t)address==
     member_address(&c->mhi_ctxt->er_ctxt[0],offsetof(struct mhi_event_ctxt,rp))){
  u32 base=lower_32_bits(c->mhi_event[0].ring.iommu_base);
  if(!strcmp(hardware.scenario,"producer-unaligned-first") && hardware.producer_reads==2){
   u32 bad=base+1;memcpy(out,&bad,sizeof(bad));
  }
  if((!strcmp(hardware.scenario,"producer-backward-pair") && hardware.producer_reads==2) ||
     (!strcmp(hardware.scenario,"producer-backward-sample") && hardware.producer_reads==4)){
   u32 bad=base+16;memcpy(out,&bad,sizeof(bad));
  }
 }
}
static void model_write_once(void *address,const void *value,size_t size)
{
 struct mhi_controller *c=hardware.c;
 if(c && c->mhi_ctxt && c->mhi_ctxt->er_ctxt && c->mhi_event){
  uintptr_t a=(uintptr_t)address;
  for(unsigned i=0;i<4;i++){
   uintptr_t wp=member_address(&c->mhi_ctxt->er_ctxt[i],offsetof(struct mhi_event_ctxt,wp));
   if(a==wp || a==wp+4){assert(size==4 && !(a&3));hardware.write_seq++;}
  }
 }
 memcpy(address,value,size);
}
static void dma_wmb(void)
{hardware.write_barriers++;hardware.write_barrier_seq=hardware.write_seq;}
static void dma_rmb(void)
{hardware.read_barriers++;hardware.read_barrier_seq=hardware.read_seq;}
static void usleep_range(unsigned low,unsigned high)
{
 assert(low==10000 && high==12000);hardware.sleeps++;assert(hardware.sleeps<=200);
 if(!strcmp(hardware.scenario,"producer-backward-post") && hardware.payload_reads)hardware.c->mhi_ctxt->er_ctxt[0].rp=cpu_to_le64(hardware.c->mhi_event[0].ring.iommu_base);
 if(!strcmp(hardware.scenario,"delayed-event") && hardware.sleeps==1)peer_event(MHI_PKT_TYPE_STATE_CHANGE_EVENT,MHI_STATE_M0);
 if(!strcmp(hardware.scenario,"last-poll") && hardware.sleeps==198)
  peer_event(MHI_PKT_TYPE_STATE_CHANGE_EVENT,MHI_STATE_M0);
}
static void enable_irq(int irq){(void)irq;hardware.forbidden++;}
static bool context_offset(u32 off)
{return off>=CCABAP_LOWER && off<=CRCBAP_HIGHER && !(off&3);}
static bool window_offset(u32 off)
{return off==MHICTRLBASE_HIGHER || off==MHICTRLBASE_LOWER || off==MHICTRLLIMIT_HIGHER || off==MHICTRLLIMIT_LOWER || off==MHIDATABASE_HIGHER || off==MHIDATABASE_LOWER || off==MHIDATALIMIT_HIGHER || off==MHIDATALIMIT_LOWER;}
static unsigned config_index(u32 off)
{
 const u32 offsets[]={CCABAP_HIGHER,CCABAP_LOWER,ECABAP_HIGHER,ECABAP_LOWER,CRCBAP_HIGHER,CRCBAP_LOWER,
  MHICTRLBASE_HIGHER,MHICTRLBASE_LOWER,MHIDATABASE_HIGHER,MHIDATABASE_LOWER,
  MHICTRLLIMIT_HIGHER,MHICTRLLIMIT_LOWER,MHIDATALIMIT_HIGHER,MHIDATALIMIT_LOWER,MHICFG};
 for(unsigned i=0;i<ARRAY_SIZE(offsets);i++)if(offsets[i]==off)return i+1;
 return 0;
}
static unsigned fault_index(const char *scenario,const char *prefix,unsigned limit)
{
 if(strncmp(scenario,prefix,strlen(prefix)))return 0;
 unsigned n=(unsigned)atoi(scenario+strlen(prefix));assert(n && n<=limit);return n;
}
static void configuration_acknowledged(struct peer *h)
{
 assert(h->regs[CCABAP_HIGHER/4]==0 && h->regs[CCABAP_LOWER/4]==0x120040);
 assert(h->regs[ECABAP_HIGHER/4]==0 && h->regs[ECABAP_LOWER/4]==0x140040);
 assert(h->regs[CRCBAP_HIGHER/4]==0 && h->regs[CRCBAP_LOWER/4]==0x220040);
 assert(!h->regs[MHICTRLBASE_LOWER/4] && !h->regs[MHICTRLBASE_HIGHER/4]);
 assert(!h->regs[MHIDATABASE_LOWER/4] && !h->regs[MHIDATABASE_HIGHER/4]);
 assert(h->regs[MHICTRLLIMIT_LOWER/4]==U32_MAX && !h->regs[MHICTRLLIMIT_HIGHER/4]);
 assert(h->regs[MHIDATALIMIT_LOWER/4]==U32_MAX && !h->regs[MHIDATALIMIT_HIGHER/4]);
 assert(h->regs[MHICFG/4]==0x02060055);
 assert(h->result->configuration_acked);
 assert(h->config_write_mask==0x7fff && h->config_ack_mask==0x7fff);
}
static int peer_read(void *opaque,u32 off,u32 *out)
{
 struct peer *h=opaque;assert(h==&hardware && off<4096 && !(off&3));
 h->reads++;
 if(h->early_read_error==h->reads)return -EIO;
 if(off==MHICTRL){
  h->epoch_reads++;
  if(h->m0_requests && h->payload_reads && !strcmp(h->scenario,"late-reset"))h->regs[MHICTRL/4]|=MHICTRL_RESET_MASK;
  if(h->m0_requests && h->payload_reads && !strcmp(h->scenario,"late-syserr"))h->regs[MHISTATUS/4]|=MHISTATUS_SYSERR_MASK;
  if(h->m0_requests && h->payload_reads && !strcmp(h->scenario,"late-EE"))h->regs[(h->regs[BHIOFF/4]+BHI_EXECENV)/4]=MHI_EE_AMSS;
 }
 unsigned epoch=0,word=0;
 if(sscanf(h->scenario,"epoch-read-%u-%u",&epoch,&word)==2 && h->epoch_reads==epoch){
  const u32 offsets[]={MHICTRL,MHISTATUS,h->regs[BHIOFF/4]+BHI_EXECENV};
  if(off==offsets[word])return -EIO;
 }
 *out=h->regs[off/4];
 unsigned index=config_index(off);
 if(index && (h->config_write_mask&BIT(index-1))){
  if(h->read_error==index)return -EIO;
  if(h->bad_ack==index){*out^=1;return 0;}
  h->config_ack_mask|=BIT(index-1);
 }
 return 0;
}
static int peer_write(void *opaque,u32 off,u32 value)
{
 struct peer *h=opaque;assert(h==&hardware && off<4096 && !(off&3));h->writes++;
 assert(h->c->diagnostic_probe_hold && h->c->diagnostic_context_retained);
 assert(h->result->contexts_published && !dma_frees && !heap_frees);
 if(context_offset(off)||window_offset(off)||off==MHICFG){
  assert(h->write_barriers && !h->m0_requests);h->config_writes++;
  unsigned index=config_index(off);assert(index);
  assert(!(h->config_write_mask&BIT(index-1)));h->config_write_mask|=BIT(index-1);
  if(h->ignore_write==index)return 0;
  if(h->write_error==index){h->regs[off/4]=value;return -EIO;}
 } else if(off>=h->regs[ERDBOFF/4] && off<h->regs[ERDBOFF/4]+32){
  unsigned i=(off-h->regs[ERDBOFF/4])/8;assert(i<4);
  configuration_acknowledged(h);
  assert(h->write_seq && h->write_barrier_seq==h->write_seq);
  assert(h->write_barriers>=2);
  if((off&7)==4){assert(!value && !(h->db_high_mask&BIT(i)));h->db_high_mask|=BIT(i);}
  else {
   assert(h->db_high_mask&BIT(i));assert(!(h->db_low_mask&BIT(i)));
   assert(value==h->c->mhi_event[i].ring.iommu_base+(h->c->mhi_event[i].ring.elements-1)*16);
   assert(le64_to_cpu(h->c->mhi_ctxt->er_ctxt[i].wp)==value);
   h->db_low_mask|=BIT(i);
  }
  h->doorbells++;
  if(h->doorbells==8 && (!strcmp(h->scenario,"stale-event")||!strcmp(h->scenario,"fresh-after-prefix")||!strcmp(h->scenario,"producer-advancing")))
   peer_event(MHI_PKT_TYPE_STATE_CHANGE_EVENT,MHI_STATE_M0);
  if(h->doorbell_error==h->doorbells){h->regs[off/4]=value;return -EIO;}
 } else {
  assert(off==MHICTRL && !(value&MHICTRL_RESET_MASK));
  assert(FIELD_GET(MHICTRL_MHISTATE_MASK,value)==MHI_STATE_M0);
  assert(h->db_high_mask==15 && h->db_low_mask==15 && h->doorbells==8);
  assert(h->result->m0_requested && !h->m0_requests);
  configuration_acknowledged(h);h->m0_requests++;
  const char *n=h->scenario;
  if(!strcmp(n,"immediate-M0"))peer_publish_requested(h);
  else h->emit_pending=true;
  unsigned raw=!strcmp(n,"current-M1")?MHI_STATE_M1:MHI_STATE_M0;
  if(!strcmp(n,"current-READY")||!strcmp(n,"ignored-request"))raw=MHI_STATE_READY;
  h->regs[MHISTATUS/4]=FIELD_PREP(MHISTATUS_MHISTATE_MASK,raw)|MHISTATUS_READY_MASK;
  if(!strcmp(n,"post-reset"))h->regs[MHICTRL/4]|=MHICTRL_RESET_MASK;
  if(!strcmp(n,"post-syserr"))h->regs[MHISTATUS/4]|=MHISTATUS_SYSERR_MASK;
  if(!strcmp(n,"post-EE"))h->regs[(h->regs[BHIOFF/4]+BHI_EXECENV)/4]=MHI_EE_AMSS;
  if(h->request_error){h->regs[off/4]=value;return -EIO;}
 }
 if(!(off==MHICTRL && !strcmp(h->scenario,"post-reset")))h->regs[off/4]=value;
 return 0;
}
/* ACTUAL TRANSPORT CORE */
int main(int argc,char **argv)
{
 assert(argc==2);
 const char *scenario=argv[1];
 hardware.scenario=scenario;
 struct mhi_chan channels[128]={0};struct mhi_event events[6]={0};struct mhi_cmd commands[1]={0};
 const size_t elements[]={64,256,64,64,1024,2048};
 for(unsigned i=0;i<6;i++){
  events[i].ring.elements=elements[i];events[i].hw_ring=i>=4;
  events[i].data_type=i?MHI_ER_DATA:MHI_ER_CTRL;events[i].er_index=i;
 }
 channels[80].offload_ch=true;
 struct mhi_controller c={.cntrl_dev=&endpoint,.mhi_chan=channels,.mhi_event=events,
  .mhi_cmd=commands,.max_chan=128,.total_ev_rings=6,.hw_ev_rings=2,.pm_mutex=1,
  .pm_state=MHI_PM_DISABLE,.diagnostic_probe_hold=true,.embedded_sbl=true,
  .reg_len=4096,.iova_start=0,.iova_stop=U32_MAX};
 struct mhi_retained_transport_result result={0};
 hardware.c=&c;hardware.result=&result;
 hardware.regs[MHIREGLEN/4]=0x100;hardware.regs[BHIOFF/4]=0x100;
 hardware.regs[CHDBOFF/4]=0x400;hardware.regs[ERDBOFF/4]=0x800;
 hardware.regs[MHICFG/4]=0x55;
 hardware.regs[MHICTRL/4]=FIELD_PREP(MHICTRL_MHISTATE_MASK,MHI_STATE_READY);
 hardware.regs[MHISTATUS/4]=FIELD_PREP(MHISTATUS_MHISTATE_MASK,MHI_STATE_READY)|MHISTATUS_READY_MASK;
 int want=0;
 unsigned expected_events=1,expected_polls=3,expected_prefix=0;
 bool expect_allocation=true,expect_attempt=true,expect_publication=false,expect_ack=false,expect_request=false;
 struct mhi_ctxt old_context={0};
 u32 initial_ee=MHI_EE_SBL;
 if(!strcmp(scenario,"success")){}
 else if(!strcmp(scenario,"pre-request-gap")||!strcmp(scenario,"immediate-M0")||!strcmp(scenario,"post-request-unstable")){want=-EAGAIN;expect_publication=expect_ack=expect_request=true;}
 else if(!strcmp(scenario,"current-M1")){}
 else if(!strcmp(scenario,"delayed-event")){expected_events=2;expected_polls=3;}
 else if(!strcmp(scenario,"producer-backward-post")){want=-EIO;expect_publication=expect_ack=expect_request=true;}
 else if(!strcmp(scenario,"M0-then-M1"))expected_events=2;
 else if(!strcmp(scenario,"last-credit"))expected_events=63;
 else if(!strcmp(scenario,"last-poll"))expected_polls=200;
 else if(!strcmp(scenario,"fresh-after-prefix"))expected_prefix=1;
 else if(!strcmp(scenario,"producer-advancing")){expected_prefix=1;expected_polls=4;}
 else if(!strcmp(scenario,"wrong-event")||!strcmp(scenario,"wrong-state")||!strcmp(scenario,"wrong-event-EE")||!strcmp(scenario,"M0-then-syserr-event")||!strcmp(scenario,"current-READY")){want=-EPROTO;expect_publication=expect_ack=expect_request=true;}
 else if(!strcmp(scenario,"status-only")||!strcmp(scenario,"stale-event")||!strcmp(scenario,"ignored-request")||!strcmp(scenario,"no-M0-event")){want=-ETIMEDOUT;expect_publication=expect_ack=expect_request=true;}
 else if(!strcmp(scenario,"baseline-budget")){want=-EIO;expect_publication=expect_ack=true;}
 else if(!strncmp(scenario,"producer-high-",14)){want=-EIO;expect_publication=expect_ack=true;}
 else if(!strcmp(scenario,"producer-below")||!strcmp(scenario,"producer-outside")||!strcmp(scenario,"producer-unaligned-second")){want=-ERANGE;expect_publication=expect_ack=true;}
 else if(!strncmp(scenario,"post-",5)||!strncmp(scenario,"late-",5)){want=-EIO;expect_publication=expect_ack=expect_request=true;}
 else if(!strncmp(scenario,"epoch-read-",11)){unsigned e=0,word=0;assert(sscanf(scenario,"epoch-read-%u-%u",&e,&word)==2 && e>=2 && e<=4 && word<3);want=-EIO;expect_publication=expect_ack=true;expect_request=e>=3;}
 else if(!strcmp(scenario,"no-hold")){c.diagnostic_probe_hold=false;want=-ESHUTDOWN;expect_allocation=expect_attempt=false;}
 else if(!strcmp(scenario,"not-embedded")){c.embedded_sbl=false;want=-ESHUTDOWN;expect_allocation=expect_attempt=false;}
 else if(!strcmp(scenario,"active-core")){c.pm_state=MHI_PM_POR;want=-ESHUTDOWN;expect_allocation=expect_attempt=false;}
 else if(!strcmp(scenario,"old-context")){c.mhi_ctxt=&old_context;want=-ESHUTDOWN;expect_allocation=expect_attempt=false;}
 else if(!strcmp(scenario,"already-retained")){c.diagnostic_context_retained=true;want=-ESHUTDOWN;expect_allocation=expect_attempt=false;}
 else if(!strcmp(scenario,"attempt-consumed")){c.diagnostic_transport_attempted=true;want=-ESHUTDOWN;expect_allocation=false;}
 else if(!strcmp(scenario,"bad-channels")){c.max_chan=127;want=-EINVAL;expect_allocation=expect_attempt=false;}
 else if(!strcmp(scenario,"bad-events")){c.total_ev_rings=5;want=-EINVAL;expect_allocation=expect_attempt=false;}
 else if(!strcmp(scenario,"bad-hw-count")){c.hw_ev_rings=1;want=-EINVAL;expect_allocation=expect_attempt=false;}
 else if(!strcmp(scenario,"dma64")){c.iova_stop=UINT64_MAX;want=-EINVAL;expect_allocation=expect_attempt=false;}
 else if(!strcmp(scenario,"empty-window")){c.iova_start=UINT64_MAX;want=-EINVAL;expect_allocation=expect_attempt=false;}
 else if(!strcmp(scenario,"missing-voice-offload")){channels[80].offload_ch=false;want=-EINVAL;expect_allocation=expect_attempt=false;}
 else if(!strcmp(scenario,"fbc-mode")){c.fbc_download=true;want=-EINVAL;expect_allocation=expect_attempt=false;}
 else if(!strcmp(scenario,"rddm-mode")){c.rddm_size=4096;want=-EINVAL;expect_allocation=expect_attempt=false;}
 else if(!strcmp(scenario,"segmented-mode")){c.seg_len=4096;want=-EINVAL;expect_allocation=expect_attempt=false;}
 else if(!strcmp(scenario,"no-channel-metadata")){c.mhi_chan=NULL;want=-EINVAL;expect_allocation=expect_attempt=false;}
 else if(!strcmp(scenario,"no-event-metadata")){c.mhi_event=NULL;want=-EINVAL;expect_allocation=expect_attempt=false;}
 else if(!strcmp(scenario,"no-command-metadata")){c.mhi_cmd=NULL;want=-EINVAL;expect_allocation=expect_attempt=false;}
 else if(!strncmp(scenario,"ring-elements-",14)){unsigned i=(unsigned)atoi(scenario+14);assert(i<6);events[i].ring.elements--;want=-EINVAL;expect_allocation=expect_attempt=false;}
 else if(!strncmp(scenario,"ring-offload-",13)){unsigned i=(unsigned)atoi(scenario+13);assert(i<6);events[i].offload_ev=true;want=-EINVAL;expect_allocation=expect_attempt=false;}
 else if(!strncmp(scenario,"ring-hw-",8)){unsigned i=(unsigned)atoi(scenario+8);assert(i<6);events[i].hw_ring=!events[i].hw_ring;want=-EINVAL;expect_allocation=expect_attempt=false;}
 else if(!strncmp(scenario,"ring-index-",11)){unsigned i=(unsigned)atoi(scenario+11);assert(i<6);events[i].er_index=6;want=-EINVAL;expect_allocation=expect_attempt=false;}
 else if(!strncmp(scenario,"ring-type-",10)){unsigned i=(unsigned)atoi(scenario+10);assert(i<6);events[i].data_type=events[i].data_type==MHI_ER_CTRL?MHI_ER_DATA:MHI_ER_CTRL;want=-EINVAL;expect_allocation=expect_attempt=false;}
 else if(!strncmp(scenario,"allocation-",11)){fail_call=(unsigned)atoi(scenario+11);assert(fail_call>=1 && fail_call<=11);want=-ENOMEM;expect_allocation=false;}
 else if(!strncmp(scenario,"overflow-",9)){dma_overflow_call=(unsigned)atoi(scenario+9);assert(dma_overflow_call>=2 && dma_overflow_call<=11);want=-ERANGE;}
 else if(!strcmp(scenario,"short-BAR")){c.reg_len=0xa4;want=-ERANGE;}
 else if(!strcmp(scenario,"short-MHIREGLEN")){hardware.regs[MHIREGLEN/4]=0xa4;want=-ERANGE;}
 else if(!strcmp(scenario,"unaligned-MHIREGLEN")){hardware.regs[MHIREGLEN/4]=0x101;want=-ERANGE;}
 else if(!strcmp(scenario,"oversize-MHIREGLEN")){hardware.regs[MHIREGLEN/4]=0x1004;want=-ERANGE;}
 else if(!strcmp(scenario,"invalid-MHIREGLEN")){hardware.regs[MHIREGLEN/4]=U32_MAX;want=-ERANGE;}
 else if(!strcmp(scenario,"BHI-inside-registers")){hardware.regs[BHIOFF/4]=0x80;want=-ERANGE;}
 else if(!strcmp(scenario,"BHI-unaligned")){hardware.regs[BHIOFF/4]=0x101;want=-ERANGE;}
 else if(!strcmp(scenario,"BHI-outside")){hardware.regs[BHIOFF/4]=0xff0;want=-ERANGE;}
 else if(!strcmp(scenario,"BHI-last"))hardware.regs[BHIOFF/4]=4096-BHI_STATUS-4;
 else if(!strcmp(scenario,"BHIE-valid"))hardware.regs[BHIEOFF/4]=0x200;
 else if(!strcmp(scenario,"BHIE-last"))hardware.regs[BHIEOFF/4]=4096-BHIE_RXVECSTATUS_OFFS-4;
 else if(!strcmp(scenario,"BHIE-inside-registers")){hardware.regs[BHIEOFF/4]=0x80;want=-ERANGE;}
 else if(!strcmp(scenario,"BHIE-unaligned")){hardware.regs[BHIEOFF/4]=0x201;want=-ERANGE;}
 else if(!strcmp(scenario,"BHIE-outside")){hardware.regs[BHIEOFF/4]=0x1000;want=-ERANGE;}
 else if(!strcmp(scenario,"BHIE-overlap")){hardware.regs[BHIEOFF/4]=0x110;want=-ERANGE;}
 else if(!strcmp(scenario,"channel-db-inside-registers")){hardware.regs[CHDBOFF/4]=0x80;want=-ERANGE;}
 else if(!strcmp(scenario,"channel-db-overlap-BHI")){hardware.regs[CHDBOFF/4]=0x100;want=-ERANGE;}
 else if(!strcmp(scenario,"channel-db-unaligned")){hardware.regs[CHDBOFF/4]=0x404;want=-ERANGE;}
 else if(!strcmp(scenario,"channel-db-outside")){hardware.regs[CHDBOFF/4]=0xc08;want=-ERANGE;}
 else if(!strcmp(scenario,"channel-db-last"))hardware.regs[CHDBOFF/4]=0xc00;
 else if(!strcmp(scenario,"event-db-inside-registers")){hardware.regs[ERDBOFF/4]=0x80;want=-ERANGE;}
 else if(!strcmp(scenario,"event-db-overlap-BHI")){hardware.regs[ERDBOFF/4]=0x100;want=-ERANGE;}
 else if(!strcmp(scenario,"event-db-overlap-channel")){hardware.regs[ERDBOFF/4]=0x600;want=-ERANGE;}
 else if(!strcmp(scenario,"event-db-unaligned")){hardware.regs[ERDBOFF/4]=0x804;want=-ERANGE;}
 else if(!strcmp(scenario,"event-db-outside")){hardware.regs[ERDBOFF/4]=0xfd8;want=-ERANGE;}
 else if(!strcmp(scenario,"event-db-last"))hardware.regs[ERDBOFF/4]=0xfd0;
 else if(!strcmp(scenario,"wrong-EE")){initial_ee=MHI_EE_PBL;want=-EIO;}
 else if(!strcmp(scenario,"pre-reset")){hardware.regs[MHICTRL/4]|=MHICTRL_RESET_MASK;want=-EIO;}
 else if(!strcmp(scenario,"pre-syserr")){hardware.regs[MHISTATUS/4]|=MHISTATUS_SYSERR_MASK;want=-EIO;}
 else if(!strcmp(scenario,"pre-M0")){hardware.regs[MHISTATUS/4]=FIELD_PREP(MHISTATUS_MHISTATE_MASK,MHI_STATE_M0)|MHISTATUS_READY_MASK;want=-EIO;}
 else if(!strcmp(scenario,"pre-no-ready")){hardware.regs[MHISTATUS/4]&=~MHISTATUS_READY_MASK;want=-EIO;}
 else if(!strcmp(scenario,"pre-invalid-control")){hardware.regs[MHICTRL/4]=U32_MAX;want=-EIO;}
 else if(!strcmp(scenario,"pre-invalid-status")){hardware.regs[MHISTATUS/4]=U32_MAX;want=-EIO;}
 else if(!strcmp(scenario,"producer-unaligned-first")){want=-ERANGE;expect_publication=expect_ack=true;}
 else if(!strcmp(scenario,"producer-backward-pair")||!strcmp(scenario,"producer-backward-sample")){want=-EIO;expect_publication=expect_ack=true;}
 else if((hardware.early_read_error=fault_index(scenario,"early-read-error-",9)))want=-EIO;
 else if((hardware.write_error=fault_index(scenario,"config-write-error-",15))){want=-EIO;expect_publication=true;}
 else if((hardware.bad_ack=fault_index(scenario,"config-bad-ack-",15))){want=-EIO;expect_publication=true;}
 else if((hardware.read_error=fault_index(scenario,"config-read-error-",15))){want=-EIO;expect_publication=true;}
 else if((hardware.ignore_write=fault_index(scenario,"config-ignore-",15))){want=-EIO;expect_publication=true;}
 else if((hardware.doorbell_error=fault_index(scenario,"doorbell-error-",8))){want=-EIO;expect_publication=expect_ack=true;}
 else if(!strcmp(scenario,"request-error")){hardware.request_error=true;want=-EIO;expect_publication=expect_ack=expect_request=true;}
 else assert(!"unknown scenario");
 u32 bhi=hardware.regs[BHIOFF/4];
 if(bhi<4096-BHI_EXECENV)hardware.regs[(bhi+BHI_EXECENV)/4]=initial_ee;
 const struct mhi_retained_io io={.opaque=&hardware,.read=peer_read,.write=peer_write};
 int ret=mhi_retained_transport(&c,&io,&result);
 if(!strcmp(scenario,"short-BAR"))assert(result.geometry.guard==MHI_RETAINED_G_BAR && !result.geometry.sampled);
 if(!strcmp(scenario,"short-MHIREGLEN"))assert(result.geometry.guard==MHI_RETAINED_G_LENGTH && result.geometry.sampled==1 && result.geometry.length==0xa4);
 if(!strcmp(scenario,"BHI-unaligned"))assert(result.geometry.guard==MHI_RETAINED_G_BHI && result.geometry.sampled==3 && result.geometry.bhi==0x101);
 if(!strcmp(scenario,"BHIE-overlap"))assert(result.geometry.guard==MHI_RETAINED_G_BHIE && result.geometry.sampled==7);
 if(!strcmp(scenario,"channel-db-unaligned"))assert(result.geometry.guard==MHI_RETAINED_G_CHANNEL_DB && result.geometry.sampled==15);
 if(!strcmp(scenario,"event-db-unaligned"))assert(result.geometry.guard==MHI_RETAINED_G_EVENT_DB && result.geometry.sampled==31);
 if(!strcmp(scenario,"event-db-overlap-channel"))assert(result.geometry.guard==MHI_RETAINED_G_OVERLAP && result.geometry.sampled==31);
 if(hardware.early_read_error && hardware.early_read_error<=5)assert(result.geometry.sampled==BIT(hardware.early_read_error-1)-1);
 if(!want)assert(result.geometry.guard==MHI_RETAINED_G_NONE && result.geometry.sampled==31);
 assert(ret==want && result.result==want && !hardware.forbidden);
 assert(c.diagnostic_transport_attempted==expect_attempt);
 if(!want){
  assert(result.contexts_allocated && result.contexts_retained);
  assert(result.contexts_published && result.configuration_acked && result.m0_requested && result.post_request_quiet && result.m0_event);
  assert(result.events==expected_events && result.polls==expected_polls && result.pre_m0_events==expected_prefix);
  assert(hardware.payload_reads==2*expected_events && hardware.producer_reads>=10);
  assert(hardware.m0_requests==1 && hardware.db_high_mask==15 && hardware.db_low_mask==15);
  assert(c.diagnostic_probe_hold && c.pm_state==MHI_PM_DISABLE);
  assert(!c.dev_wake && !c.pending_pkts && !c.bhi && !c.bhie);
 } else {
  assert(hardware.m0_requests==(unsigned)expect_request && result.m0_requested==expect_request);
  assert(result.contexts_published==expect_publication && result.configuration_acked==expect_ack);
  if(expect_publication)assert(hardware.writes);
  else assert(!hardware.writes);
  if(!expect_allocation){
   assert(!result.contexts_allocated && !result.contexts_retained && !live_count() && !hardware.reads);
   assert(alloc_calls==fail_call);
  }
 }
 if(!strncmp(scenario,"epoch-read-",11)){
  unsigned e=0,word=0;assert(sscanf(scenario,"epoch-read-%u-%u",&e,&word)==2);
  assert(result.sampled==BIT(word)-1);
 }
 if(want==-EAGAIN)assert(!result.post_request_quiet&&!result.m0_event&&result.polls==2);
 if(want==-ETIMEDOUT)assert(result.polls==200 && hardware.sleeps==199 && !result.m0_event);
 if(!strcmp(scenario,"wrong-event"))assert(result.event_sampled && result.events==0);
 if(c.mhi_ctxt && expect_allocation){
  assert(c.mhi_event[0].ring.rp==c.mhi_event[0].ring.base);
  assert(c.mhi_event[0].ring.wp==c.mhi_event[0].ring.base+c.mhi_event[0].ring.len-16 || !result.configuration_acked);
 }
 if(expect_allocation){
  assert(c.diagnostic_context_retained && live_count()==11 && !dma_frees && !heap_frees);
  mhi_deinit_dev_ctxt(&c);assert(live_count()==11 && !dma_frees && !heap_frees);
 }
 printf("PASS: retained-core-%s result=%d polls=%u events=%u doorbells=%u retained=%u\n",scenario,ret,result.polls,result.events,hardware.doorbells,live_count());
 for(unsigned i=0;i<32;i++)if(allocations[i].live)free(allocations[i].ptr);
 return 0;
}
