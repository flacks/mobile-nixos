/* SPDX-License-Identifier: GPL-2.0-only */
/* Actual PCI/BHI/core composition; synthetic firmware, controller and MMIO leaves.
 * Author: Jean Lucas <jean@4ray.co>.
 */
#include <stdarg.h>
#define THIS_MODULE NULL
#define MHI_RANDOM_U32_NONZERO(m) 7U
#define container_of(p,t,m) ((t *)((char *)(p)-offsetof(t,m)))
#define IOMMU_DOMAIN_DMA 1
#define raw_spin_lock_irqsave(l,f) ((void)(l),(f)=0)
#define raw_spin_unlock_irqrestore(l,f) ((void)(l),(void)(f))
struct task_struct {int token;};
struct iommu_domain {int type;};
struct pci_dev {int token;};
struct firmware {const u8 *data;size_t size;};
struct device_attribute {int unused;};
struct mhi_pci_device {
 struct mhi_controller mhi_cntrl;
 void *info;
 bool retained_owned,probe_held,cold_pin;
 struct iommu_domain *retained_transport_domain;
 struct mhi_retained_transport_result retained_transport_result;
 int retained_mmio_lock;
 bool retained_reset_seen,retained_ready_seen,retained_bhi_prepared;
 bool retained_bhi_grant_attempted,retained_bhi_submitted,retained_bhi_complete;
 unsigned retained_bhi_stage,retained_bhi_polls,retained_ready_polls;
 u32 retained_bhi_status,retained_bhi_ee;
 int retained_result,retained_abort_result,retained_bhi_revoke_result;
};
static bool retained_diagnostic=true,retained_probe_hold=true,retained_bootstrap=true,retained_transport=true;
static bool retained_diagnostic_consumed,master;
static struct task_struct task,foreign_task,*current=&task;
static unsigned interrupt_context,controller_calls,grant_calls,revoke_calls,abort_calls,bhi_calls,irq_depth,module_refs;
static unsigned hardware_reads,hardware_writes,terminal_logs;
static struct iommu_domain domain={IOMMU_DOMAIN_DMA},other_domain={IOMMU_DOMAIN_DMA},*active_domain=&domain;
static struct pci_dev ep;
static int mhi_embedded_sdx55_info,generic_info,retained_diagnostic_lock;
static struct mhi_pci_device *active_owner;
static const char *testcase;
static bool is(const char *n){return !strcmp(testcase,n);}
static bool in_interrupt(void){return interrupt_context!=0;}
static void *dev_get_drvdata(struct device *d){return d->data;}
static struct iommu_domain *iommu_get_domain_for_dev(struct device *d){return active_domain;}
static struct pci_dev *to_pci_dev(struct device *d){assert(d==&endpoint);return &ep;}
static bool mutex_trylock(int *p){if(*p)return false;*p=1;return true;}
static void mutex_unlock(int *p){assert(*p);*p=0;}
static int sysfs_emit(char *out,const char *fmt,...)
{va_list args;va_start(args,fmt);int n=vsnprintf(out,4096,fmt,args);va_end(args);assert(n>0&&n<4096);return n;}
static void dev_info(struct device *d,const char *fmt,...){terminal_logs++;assert(d==&endpoint);}
static void disable_irq(int irq){irq_depth++;}
static void enable_irq(int irq){assert(is("controller-refuses")&&irq_depth);irq_depth--;}
static void __module_get(void *m){module_refs++;}
static void module_put(void *m){assert(module_refs);module_refs--;}
/* The inherited fixture's ordinary enable_irq hook deliberately fails if used
 * after a consumed operation. Controller-refusal cleanup is the sole exception. */
static int mhi_pci_retained_bhi_image(struct mhi_pci_device *p,const struct firmware **fw)
{static const u8 bytes[64]={1};static const struct firmware image={bytes,64};*fw=&image;return 0;}
static void release_firmware(const struct firmware *fw){assert(fw&&fw->size==64);}
static int qcom_pcie_retained_diagnostic(struct pci_dev *p,bool *attempted)
{
 assert(p==&ep&&!controller_calls++&&!master);*attempted=!is("controller-refuses");
 return is("controller-refuses")||is("controller-fails")?-EIO:0;
}
static int mhi_pci_retained_restore(struct mhi_pci_device *p){return is("restore-fails")?-EIO:0;}
static int qcom_pcie_retained_bhi_prepare(struct pci_dev *p,const u8 *data,size_t size,dma_addr_t *dma)
{assert(p==&ep&&size==64&&data&&!bhi_calls++&&!master);*dma=0x30000000;return 0;}
static int qcom_pcie_retained_bhi_dma(struct pci_dev *p,bool enable)
{
 assert(p==&ep&&!abort_calls);
 if(enable){assert(!grant_calls++&&!master&&bhi_calls==1);master=true;}
 else{
  assert(master&&grant_calls==1&&!revoke_calls++);
  if(active_owner->retained_transport_result.contexts_allocated)
   assert(active_owner->mhi_cntrl.diagnostic_context_retained&&live_count()==11&&!dma_frees&&!heap_frees);
  if(is("revoke-fails"))return -EIO;
  master=false;
 }
 return 0;
}
static int qcom_pcie_retained_abort(struct pci_dev *p)
{assert(p==&ep&&!abort_calls++);master=false;return is("abort-fails")?-EIO:0;}
static u32 readl(void *address)
{
 unsigned off=(unsigned)((u8*)address-(u8*)hardware.regs);assert(off<4096&&!(off&3));hardware_reads++;
 if(active_owner->retained_transport_result.contexts_allocated){u32 v;int r=peer_read(&hardware,off,&v);return r?U32_MAX:v;}
 if(active_owner->retained_bhi_submitted){
  if(off==0x100+BHI_STATUS)return is("BHI-fails")?(u32)BHI_STATUS_ERROR<<30:(u32)BHI_STATUS_SUCCESS<<30;
  if(off==0x100+BHI_EXECENV)return hardware.regs[off/4]=MHI_EE_SBL;
  if(off==MHISTATUS)return hardware.regs[off/4]=FIELD_PREP(MHISTATUS_MHISTATE_MASK,MHI_STATE_READY)|MHISTATUS_READY_MASK;
 }
 return hardware.regs[off/4];
}
static void writel(u32 value,void *address)
{
 unsigned off=(unsigned)((u8*)address-(u8*)hardware.regs);assert(off<4096&&!(off&3));hardware_writes++;
 if(active_owner->retained_transport_result.contexts_allocated){assert(master&&grant_calls==1&&!revoke_calls&&!abort_calls);(void)peer_write(&hardware,off,value);return;}
 assert(!alloc_calls&&!active_owner->retained_transport_result.contexts_published);
 if(off==0x100+BHI_IMGTXDB)assert(master&&grant_calls==1&&!revoke_calls);
 hardware.regs[off/4]=value;
}
/* EXACT PCI CAPABILITY */
/* EXACT PCI OPERATIONS */
static void check_capability(struct mhi_pci_device *p,const char *n)
{
 retained_diagnostic_consumed=true;
 p->retained_bhi_prepared=p->retained_bhi_grant_attempted=p->retained_bhi_submitted=p->retained_bhi_complete=p->retained_ready_seen=true;
 struct mhi_pci_retained_io cap={p,&task,&endpoint,&domain,hardware.regs,4096,true};
 u32 off=MHIREGLEN,value=0;
 if(!strcmp(n,"inactive"))cap.active=false;
 else if(!strcmp(n,"task"))current=&foreign_task;
 else if(!strcmp(n,"irq"))interrupt_context=1;
 else if(!strcmp(n,"softirq"))interrupt_context=2;
 else if(!strcmp(n,"disabled"))retained_diagnostic=false;
 else if(!strcmp(n,"no-bootstrap"))retained_bootstrap=false;
 else if(!strcmp(n,"no-mode"))retained_transport=false;
 else if(!strcmp(n,"no-probe-mode"))retained_probe_hold=false;
 else if(!strcmp(n,"no-consumption"))retained_diagnostic_consumed=false;
 else if(!strcmp(n,"no-owner"))p->retained_owned=false;
 else if(!strcmp(n,"no-provenance"))p->probe_held=false;
 else if(!strcmp(n,"no-pin"))p->cold_pin=false;
 else if(!strcmp(n,"no-core-hold"))p->mhi_cntrl.diagnostic_probe_hold=false;
 else if(!strcmp(n,"active-core"))p->mhi_cntrl.pm_state=MHI_PM_POR;
 else if(!strcmp(n,"generic"))p->info=&generic_info;
 else if(!strcmp(n,"endpoint"))cap.endpoint=NULL;
 else if(!strcmp(n,"drvdata"))endpoint.data=NULL;
 else if(!strcmp(n,"regs"))p->mhi_cntrl.regs=(u8*)hardware.regs+4;
 else if(!strcmp(n,"length"))p->mhi_cntrl.reg_len--;
 else if(!strcmp(n,"null-regs"))cap.regs=p->mhi_cntrl.regs=NULL;
 else if(!strcmp(n,"domain-null"))cap.domain=NULL;
 else if(!strcmp(n,"domain-type"))domain.type=0;
 else if(!strcmp(n,"domain-mismatch"))active_domain=&other_domain;
 else if(!strcmp(n,"captured-domain"))p->retained_transport_domain=&other_domain;
 else if(!strcmp(n,"no-prepared"))p->retained_bhi_prepared=false;
 else if(!strcmp(n,"no-grant"))p->retained_bhi_grant_attempted=false;
 else if(!strcmp(n,"no-submit"))p->retained_bhi_submitted=false;
 else if(!strcmp(n,"no-complete"))p->retained_bhi_complete=false;
 else if(!strcmp(n,"no-ready"))p->retained_ready_seen=false;
 else if(!strcmp(n,"already-revoked"))p->retained_bhi_revoke_result=0;
 else if(!strcmp(n,"unaligned"))off=1;
 else if(!strcmp(n,"outside"))off=4096;
 else if(!strcmp(n,"last-overflow"))off=U32_MAX-3;
 else assert(!strcmp(n,"valid"));
 int a=mhi_pci_retained_io_read(&cap,off,&value),b=mhi_pci_retained_io_write(&cap,off,0x100);
 if(strcmp(n,"valid"))assert(a==-ESHUTDOWN&&b==-ESHUTDOWN&&!hardware_reads&&!hardware_writes&&!alloc_calls);
 else assert(!a&&!b&&hardware_reads==1&&hardware_writes==1);
}
int main(int argc,char **argv)
{
 assert(argc==2);testcase=argv[1];
 struct mhi_chan channels[128]={0};struct mhi_event events[6]={0};struct mhi_cmd commands[1]={0};
 const size_t elements[]={64,256,64,64,1024,2048};
 for(unsigned i=0;i<6;i++){events[i].ring.elements=elements[i];events[i].hw_ring=i>=4;events[i].data_type=i?MHI_ER_DATA:MHI_ER_CTRL;events[i].er_index=i;}
 channels[80].offload_ch=true;
 struct mhi_pci_device p={.info=&mhi_embedded_sdx55_info,.retained_owned=true,.probe_held=true,.cold_pin=true,
  .retained_transport_domain=&domain,.retained_bhi_revoke_result=-ENODATA,
  .mhi_cntrl={.cntrl_dev=&endpoint,.mhi_chan=channels,.mhi_event=events,.mhi_cmd=commands,.max_chan=128,.total_ev_rings=6,.hw_ev_rings=2,.pm_mutex=1,.pm_state=MHI_PM_DISABLE,.diagnostic_probe_hold=true,.embedded_sbl=true,.regs=hardware.regs,.reg_len=4096,.iova_stop=U32_MAX}};
 active_owner=&p;endpoint.data=&p;hardware.c=&p.mhi_cntrl;hardware.result=&p.retained_transport_result;hardware.scenario=is("current-M1")?"current-M1":"success";
 hardware.regs[MHIREGLEN/4]=0x100;hardware.regs[BHIOFF/4]=0x100;hardware.regs[CHDBOFF/4]=0x400;hardware.regs[ERDBOFF/4]=0x800;hardware.regs[MHICFG/4]=0x55;
 if(!strncmp(testcase,"cap-",4)){check_capability(&p,testcase+4);goto finish;}
 if(is("legacy-fences")){
  u32 v=0;unsigned before=hardware_reads;
  assert(mhi_pci_read_reg(&p.mhi_cntrl,p.mhi_cntrl.regs,&v)==-ESHUTDOWN);
  mhi_pci_write_reg(&p.mhi_cntrl,p.mhi_cntrl.regs,0xdead);
  assert(v==U32_MAX&&hardware_reads==before&&!hardware_writes&&!alloc_calls);goto finish;
 }
 if(is("core-fails"))hardware.bad_ack=2;
 bool attempted=false;int ret=mhi_pci_retained_bootstrap_run(&p,&attempted);
 bool before=is("controller-refuses")||is("controller-fails")||is("restore-fails");
 if(is("controller-refuses")){assert(!attempted&&!retained_diagnostic_consumed&&!grant_calls&&!revoke_calls&&!abort_calls&&!irq_depth&&!module_refs);goto finish;}
 assert(attempted&&retained_diagnostic_consumed&&controller_calls==1&&irq_depth==1&&module_refs==1);
 if(!is("controller-fails"))assert(abort_calls==1);
 if(!before)assert(grant_calls==1&&revoke_calls==1&&bhi_calls==1);
 assert(!master);
 if(!before&&!is("BHI-fails")){
  assert(p.retained_transport_result.contexts_retained&&p.mhi_cntrl.diagnostic_context_retained&&live_count()==11);
  assert(p.retained_transport_result.m0_event==!is("core-fails"));
 }
 assert((ret==0)==(is("success")||is("current-M1")||is("replay")||is("readback-busy")));
 if(is("replay")){
  unsigned reads=hardware_reads,writes=hardware_writes;
  assert(mhi_pci_retained_transport_run(&p)==-ESHUTDOWN);
  assert(hardware_reads==reads&&hardware_writes==writes&&alloc_calls==11);
 }
 char text[4096];unsigned before_read=hardware_reads;
 if(is("readback-busy")){retained_diagnostic_lock=1;assert(retained_transport_once_show(&endpoint,NULL,text)==-EBUSY);retained_diagnostic_lock=0;}
 assert(retained_transport_once_show(&endpoint,NULL,text)>0&&hardware_reads==before_read);
 assert(strstr(text,"version=1 mode=transport ")&&strstr(text,"clients_available=0 terminal_quarantine=1"));
 if(is("current-M1"))assert(strstr(text,"m0_event=1")&&strstr(text,"status=0x301"));
 if(is("revoke-fails"))assert(strstr(text,"revoke=-5")&&strstr(text,"m0_event=1"));
 char expected[32];snprintf(expected,sizeof(expected),"m0_event=%u",p.retained_transport_result.m0_event);assert(strstr(text,expected));
 assert(!dma_frees&&!heap_frees);
finish:
 printf("PASS: retained-integration-%s\n",testcase);
 for(unsigned i=0;i<32;i++)if(allocations[i].live)free(allocations[i].ptr);
 return 0;
}
