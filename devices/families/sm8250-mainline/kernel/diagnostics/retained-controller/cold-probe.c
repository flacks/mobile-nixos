/* SPDX-License-Identifier: GPL-2.0-only */
/* Actual PCI probe/claim/hold functions with hardware/allocation boundary peers. */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <stdarg.h>
typedef uint16_t u16;typedef uint64_t u64;typedef unsigned long dma_addr_t;
#define READ_ONCE(x) (x)
#define WRITE_ONCE(x,y) ((x)=(y))
#define ARRAY_SIZE(x) (sizeof(x)/sizeof((x)[0]))
#define DMA_BIT_MASK(n) ((1ULL<<(n))-1)
#define PCI_IRQ_MSIX 1
#define PCI_IRQ_MSI 2
#define PCI_COMMAND 4
#define PCI_COMMAND_MASTER 4
#define PCI_COMMAND_MEMORY 2
#define PCI_D0 0
#define PCI_D3hot 3
#define RPM_ACTIVE 0
#define MHI_PM_DISABLE 1
#define IOMMU_DOMAIN_DMA 3
#define MHI_PCI_DEV_STARTED 0
#define HEALTH_CHECK_PERIOD 2
#define jiffies 0
#define GFP_KERNEL 0
#define THIS_MODULE NULL
#define IS_ERR(x) ((intptr_t)(x)<0)
#define PTR_ERR(x) ((intptr_t)(x))
#define spin_lock_irqsave(p,f) (assert(!*(p)),*(p)=1,(f)=0)
#define spin_unlock_irqrestore(p,f) (assert(*(p)),*(p)=0,(void)(f))
struct device_driver {const char *name;};
struct device {unsigned id;bool registered;void *data;struct device_driver *driver;struct {int runtime_status,runtime_error,lock;unsigned usage;} power;unsigned refs;};
struct list_head {bool singular;};
struct pci_bus {unsigned domain,number;struct list_head devices;};
struct pci_dev {struct device dev;struct pci_bus *bus;unsigned vendor,device,subsystem_vendor,subsystem_device,devfn;bool is_virtfn,is_busmaster;int current_state;};
struct pci_host_bridge {struct {struct device *parent;} dev;};
struct iommu_domain {unsigned type;};
struct event_config {unsigned irq;};
struct mhi_controller_config {int num_events;struct event_config *event_cfg;};
struct mhi_device {struct device dev;};
struct mhi_recovery_runtime;
struct mhi_controller {struct device *cntrl_dev;void *regs;size_t reg_len;dma_addr_t iova_start,iova_stop;void *fw_image,*edl_image,*sahara_fw;bool embedded_sbl,resume_wake_vote,sfr_support,diagnostic_probe_hold;void *read_reg,*write_reg,*status_cb,*runtime_get,*runtime_put,*edl_trigger,*wake_get,*wake_put,*wake_toggle;unsigned mru;const char *name;int pm_state,nr_irqs;int *irq;struct mhi_recovery_runtime *recovery;};
struct mhi_pci_dev_info {const char *name;const struct mhi_controller_config *config,*vf_config;unsigned vf_dma_data_width,dma_data_width,bar_num,mru_default;void *fw,*edl,*sahara_fw;bool poll_events,embedded_sbl,reset_on_remove,edl_trigger,sideband_wake,no_m3;};
struct pci_saved_state {int unused;};
struct mhi_pci_device {struct mhi_controller mhi_cntrl;const struct mhi_pci_dev_info *info;int retained_mmio_lock,recovery_work,poll_work,health_check_timer;bool reset_on_remove,retained_owned,recovery_private,probe_held,cold_pin;unsigned long status;struct pci_saved_state *pci_state;struct device *cold_pm_devs[3];unsigned cold_pm_held;};
struct pci_device_id {uintptr_t driver_data;};
static struct event_config events[3];
static const struct mhi_controller_config config={.num_events=3,.event_cfg=events};
static const struct mhi_pci_dev_info mhi_embedded_sdx55_info={.name="embedded",.config=&config,.dma_data_width=32,.no_m3=true,.poll_events=true};
static const struct mhi_pci_dev_info mhi_qcom_qdu100_info={.name="qdu100",.config=&config,.dma_data_width=32};
static int qdu100_sahara_fw;
static bool retained_diagnostic=true,retained_probe_hold=true,retained_diagnostic_consumed;
static bool retained_bootstrap,retained_transport;
static bool operational_recovery __attribute__((unused));
static int retained_diagnostic_lock;
static struct device_driver driver={.name="qcom-pcie"};
static struct device host={.id=0,.registered=true,.driver=&driver};
static struct pci_bus rbus={.domain=2,.devices={true}},bus={.domain=2,.number=1,.devices={true}};
static struct pci_dev root={.dev={.id=1,.registered=true},.bus=&rbus},ep={.dev={.id=2,.registered=true},.bus=&bus,.vendor=0x17cb,.device=0x0306,.subsystem_vendor=0x17cb,.subsystem_device=0x010c};
static struct pci_host_bridge bridge={.dev={.parent=&host}};
static struct iommu_domain domain={IOMMU_DOMAIN_DMA},other={IOMMU_DOMAIN_DMA};
static struct mhi_pci_device wrapper;
static struct pci_saved_state saved;
static const char *tc;
static unsigned work_inits, delayed_inits, timer_inits, raw_inits;
static u64 observed_dma_mask;
static unsigned locks,master_writes,clear_writes,registrations,unregistrations,starts,prepares,timers,polls,module_refs,domain_reads,irq_depth;
static bool injected;
static unsigned transport_teardown,power_changes;
static unsigned command_validations;
static u16 command=PCI_COMMAND_MASTER|PCI_COMMAND_MEMORY;
static bool is(const char *s){return !strcmp(tc,s);}
static bool fail(const char *s){return is(s);}
static struct pci_dev *to_pci_dev(struct device *d){assert(d==&ep.dev);return &ep;}
static struct device *get_device(struct device *d){d->refs++;return d;}
static void put_device(struct device *d){assert(d->refs);d->refs--;}
static void pm_runtime_get_noresume(struct device *d){if(!is("normal"))assert(d->power.lock);d->power.usage++;}
static void pm_runtime_put_noidle(struct device *d){assert(d->power.usage);d->power.usage--;}
static bool of_machine_is_compatible(const char *s){return !is("board");}
static bool mutex_trylock(int *p){if(is("serial"))return false;assert(!(locks&1));locks|=1;return true;}
static void mutex_unlock(int *p){assert(locks&1);locks&=~1U;}
static bool trylock_system_sleep(unsigned *f){if(is("sleep"))return false;*f=42;locks|=2;return true;}
static void unlock_system_sleep(unsigned f){assert(f==42&&(locks&2));locks&=~2U;}
static struct pci_host_bridge *pci_find_host_bridge(struct pci_bus *b){return &bridge;}
static struct pci_dev *pci_upstream_bridge(struct pci_dev *p){return &root;}
static bool device_trylock(struct device *d){assert(d==&host);if(is("host-lock"))return false;locks|=4;return true;}
static void device_unlock(struct device *d){assert(locks&4);locks&=~4U;}
static bool pci_trylock_rescan_remove(void){if(is("rescan"))return false;locks|=8;return true;}
static void pci_unlock_rescan_remove(void){assert(locks&8);locks&=~8U;}
static bool pci_dev_trylock(struct pci_dev *p){assert(p==&root);if(is("root-lock"))return false;locks|=16;return true;}
static void pci_dev_unlock(struct pci_dev *p){assert(locks&16);locks&=~16U;}
static bool device_is_registered(struct device *d){return d->registered;}
static unsigned pci_domain_nr(struct pci_bus *b){return b->domain;}
static bool list_is_singular(struct list_head *h){return h->singular;}
static struct iommu_domain *iommu_get_domain_for_dev(struct device *d){domain_reads++;if(is("domain-null"))return NULL;return is("domain-change")&&domain_reads>1?&other:&domain;}
static void *devm_kzalloc(struct device *d,size_t n,int g){assert(n==sizeof(wrapper));return is("wrapper")?NULL:&wrapper;}
static void raw_spin_lock_init(int *p){assert(p==&wrapper.retained_mmio_lock);raw_inits++;}
static void mhi_pci_recovery_work(void){}
static void mhi_pci_poll_worker(void){}
static void health_check(void){}
#define INIT_WORK(p,f) ((void)(p),(void)(f),work_inits++)
#define INIT_DELAYED_WORK(p,f) ((void)(p),(void)(f),delayed_inits++)
#define timer_setup(p,f,n) ((void)(p),(void)(f),(void)(n),timer_inits++)
static int mhi_pci_read_reg(void){return 0;}
static void mhi_pci_write_reg(void){}
static void mhi_pci_status_cb(void){}
static int mhi_pci_runtime_get(void){return 0;}
static void mhi_pci_runtime_put(void){}
static int mhi_pci_generic_edl_trigger(void){return 0;}
static void mhi_pci_wake_get_nop(void){}
static void mhi_pci_wake_put_nop(void){}
static void mhi_pci_wake_toggle_nop(void){}
static int pcim_enable_device(struct pci_dev *p){return is("enable")?-EIO:0;}
static void *pcim_iomap_region(struct pci_dev *p,unsigned n,const char *name){return is("map")?(void*)(intptr_t)-ENOMEM:(void*)0x1000;}
static const char *pci_name(struct pci_dev *p){return "endpoint";}
static size_t pci_resource_len(struct pci_dev *p,unsigned n){return 4096;}
static int dma_set_mask_and_coherent(struct device *d,u64 mask){observed_dma_mask=mask;return is("mask")?-EINVAL:0;}
static void pci_set_master(struct pci_dev *p){master_writes++;p->is_busmaster=true;command|=PCI_COMMAND_MASTER;}
static void pci_clear_master(struct pci_dev *p){clear_writes++;p->is_busmaster=false;if(!is("master"))command&=~PCI_COMMAND_MASTER;}
static int pci_read_config_word(struct pci_dev *p,unsigned reg,u16 *v){
 command_validations++;*v=is("all-ones")?0xffff:command;
 if(command_validations==2&&is("claim-master")){command|=PCI_COMMAND_MASTER;*v=command;}
 if(command_validations==2&&is("claim-all-ones"))*v=0xffff;
 if(registrations&&is("late-all-ones"))*v=0xffff;
 if(is("late-master")&&registrations&&!injected){injected=true;command|=PCI_COMMAND_MASTER;*v=command;}
 return is("command-read")||(command_validations==2&&is("claim-command-read"))||(registrations&&is("late-command-read"))?-EIO:0;
}
static int pci_alloc_irq_vectors(struct pci_dev *p,int min,int max,int flags){assert(flags==(PCI_IRQ_MSIX|PCI_IRQ_MSI));return is("vectors")?-ENOMEM:1;}
static int irq_array[1];
static void *devm_kcalloc(struct device *d,size_t n,size_t size,int gfp){assert(n==1&&size==sizeof(int));return is("irq-array")?NULL:irq_array;}
static int pci_irq_vector(struct pci_dev *p,int n){assert(n==0);return 10;}
static void pci_set_drvdata(struct pci_dev *p,void *d){p->dev.data=d;}
static int pci_save_state(struct pci_dev *p){return is("save")?-EIO:0;}
static struct pci_saved_state *pci_store_saved_state(struct pci_dev *p){return is("store")?NULL:&saved;}
static int pci_load_saved_state(struct pci_dev *p,struct pci_saved_state *s){return 0;}
static int mhi_register_controller(struct mhi_controller *c,const struct mhi_controller_config *cfg){
 registrations++;
 if(!strncmp(tc,"normal",6)){const struct mhi_pci_dev_info *i=wrapper.info;assert(cfg==(ep.is_virtfn&&i->vf_config?i->vf_config:i->config));}
 if(retained_probe_hold){assert(c->diagnostic_probe_hold&&wrapper.retained_owned&&c->pm_state==MHI_PM_DISABLE);assert(!(command&PCI_COMMAND_MASTER));assert(ep.dev.data==&wrapper);assert(locks==31);}
 if(is("registration"))return -EIO;
 irq_depth=4;return 0;
}
static void mhi_unregister_controller(struct mhi_controller *c){unregistrations++;assert(irq_depth==4);irq_depth=0;}
static bool mhi_pci_retained_offline(struct mhi_pci_device *p){return !is("not-offline");}
static int mhi_prepare_for_power_up(struct mhi_controller *c){prepares++;return 0;}
static int mhi_async_power_up(struct mhi_controller *c){starts++;return 0;}
static void mhi_unprepare_after_power_down(struct mhi_controller *c){}
static void set_bit(unsigned n,unsigned long *s){*s|=1UL<<n;}
static void mod_timer(int *p,unsigned t){timers++;}
static void mhi_pci_poll_start(struct mhi_pci_device *p){polls++;}
static bool pci_pme_capable(struct pci_dev *p,int state){return false;}
static void pm_runtime_set_autosuspend_delay(struct device *d,unsigned n){}
static void pm_runtime_use_autosuspend(struct device *d){}
static void pm_runtime_mark_last_busy(struct device *d){}
static void __module_get(void *m){module_refs++;}
static void module_put(void *m){assert(module_refs);module_refs--;}
static void kfree(void *p){assert(p==&saved);}
static char probe_log[160];
static unsigned probe_logs;
static void dev_info(struct device *d,const char *fmt,...){
 if(strncmp(fmt,"[retained-cold-probe] stage=",28))return;
 va_list ap;va_start(ap,fmt);vsnprintf(probe_log,sizeof(probe_log),fmt,ap);va_end(ap);probe_logs++;
}
#define dev_err dev_info
#define dev_warn dev_info
static void *pci_get_drvdata(struct pci_dev *p){return p->dev.data;}
/* These normal/diagnostic probe cases never instantiate an operational owner.
 * Its real close/remove chain is exercised by the operational teardown suite.
 */
static int mhi_pci_recovery_close(struct mhi_pci_device *p)
{ (void)p;assert(!"operational close entered a legacy-only probe test");return -EOPNOTSUPP; }
static void pm_runtime_forbid(struct device *d){transport_teardown++;}
static void pci_disable_sriov(struct pci_dev *p){transport_teardown++;}
static void timer_delete_sync(int *p){}
static void cancel_work_sync(int *p){}
static void mhi_pci_poll_stop(struct mhi_pci_device *p){}
static bool test_and_clear_bit(unsigned n,unsigned long *p){bool v=!!(*p&(1UL<<n));*p&=~(1UL<<n);return v;}
static void mhi_power_down(struct mhi_controller *c,bool graceful){transport_teardown++;}
static void mhi_soc_reset(struct mhi_controller *c){transport_teardown++;}
static int pci_set_power_state(struct pci_dev *p,int s){power_changes++;return 0;}
static const char *pci_power_name(int state){return "state";}
/* Operational selection is a separate composed suite; these leaves prohibit
 * an accidental mode change in existing disabled/generic/diagnostic cases.
 */
static void mhi_pci_recovery_requested(struct mhi_controller *c, u64 generation)
{ (void)c; (void)generation; assert(!"operational callback in legacy probe"); }
static int mhi_pci_recovery_probe(struct pci_dev *dev,const struct mhi_pci_dev_info *info,
 void (*request)(struct mhi_controller *,u64))
{ (void)dev;(void)info;(void)request;assert(!"operational constructor in legacy probe");return -EOPNOTSUPP; }
/* PROBE CODE */
int main(int argc,char **argv){
 struct pci_device_id id={.driver_data=(uintptr_t)&mhi_embedded_sdx55_info};assert(argc==2);tc=argv[1];
 if(!strncmp(tc,"transport",9))retained_transport=true;
 if(is("transport"))retained_bootstrap=true;
 if(is("transport-no-diagnostic")){retained_bootstrap=true;retained_diagnostic=false;}
 if(is("transport-no-hold")){retained_bootstrap=true;retained_probe_hold=false;}
 bool normal=!strncmp(tc,"normal",6);
 struct mhi_pci_dev_info info=mhi_embedded_sdx55_info;
 static struct mhi_controller_config vf_config;
 static int custom_sahara, custom_fw, custom_edl;
 if(normal){
  retained_probe_hold=false;
  if(!is("normal")){
   info.name="generic";info.fw=&custom_fw;info.edl=&custom_edl;
   info.embedded_sbl=true;info.reset_on_remove=true;info.mru_default=2112;
   info.dma_data_width=36;info.config=&config;id.driver_data=(uintptr_t)&info;
   if(is("normal-vf")){ep.is_virtfn=true;info.vf_config=&vf_config;info.vf_dma_data_width=40;}
   if(is("normal-vf-fallback"))ep.is_virtfn=true;
   if(is("normal-sideband"))info.sideband_wake=true;
   if(is("normal-edl"))info.edl_trigger=true;
   if(is("normal-no-poll"))info.poll_events=false;
   if(is("normal-sahara"))info.sahara_fw=&custom_sahara;
   if(is("normal-qdu100"))id.driver_data=(uintptr_t)&mhi_qcom_qdu100_info;
   if(is("normal-qdu100-name"))info.name="qcom-qdu100";
  }
 }
 if(is("disabled"))retained_diagnostic=false;
 if(is("consumed"))retained_diagnostic_consumed=true;
 if(is("generic"))id.driver_data=(uintptr_t)&mhi_qcom_qdu100_info;
 if(is("subsystem"))ep.subsystem_device=0;
 if(is("vf"))ep.is_virtfn=true;
 if(is("wrong-rc"))bus.domain=0;
 if(is("wrong-host"))driver.name="other";
 if(is("removed"))ep.dev.registered=false;
 if(is("extra-endpoint"))bus.devices.singular=false;
 if(is("domain-type"))domain.type=1;
 if(is("inactive-host"))host.power.runtime_status=1;
 if(is("inactive-root"))root.dev.power.runtime_status=1;
 if(is("transition-endpoint"))ep.dev.power.runtime_status=2;
 if(is("pm-error"))root.dev.power.runtime_error=-EIO;
 (void)retained_diagnostic_lock;int ret=mhi_pci_probe(&ep,&id);
 const char *expected_stage=NULL;
 if(is("master")||is("all-ones")||is("command-read"))expected_stage="command-before-claim";
 if(is("enable")||is("map")||is("mask")||is("claim-master")||is("claim-all-ones")||is("claim-command-read"))expected_stage="claim";
 if(is("vectors")||is("irq-array"))expected_stage="irqs";
 if(is("save"))expected_stage="save-state";
 if(is("store"))expected_stage="save-copy";
 if(is("registration"))expected_stage="register";
 if(is("not-offline"))expected_stage="offline";
 if(is("domain-change"))expected_stage="domain-final";
 if(is("late-master")||is("late-all-ones")||is("late-command-read"))expected_stage="command-final";
 if(expected_stage){char expected[160];snprintf(expected,sizeof(expected),"[retained-cold-probe] stage=%s result=%d\n",expected_stage,ret);assert(probe_logs==1);assert(!strcmp(probe_log,expected));}
 if(is("cold")||is("normal")||is("cold-remove")||is("cold-consumed-remove"))assert(!probe_logs);
 assert(probe_logs<=1);
 bool removing=is("cold-remove")||is("cold-consumed-remove");bool ok=is("cold")||is("transport")||normal||removing;assert((ret==0)==ok);assert(!locks);
 if(normal){
  struct mhi_controller *c=&wrapper.mhi_cntrl;
  const struct mhi_pci_dev_info *chosen=(void *)id.driver_data;
  assert(prepares==1&&starts==1&&master_writes==1&&timers==(unsigned)!ep.is_virtfn&&polls==1);
  assert(raw_inits==1&&work_inits==1&&timer_inits==(unsigned)!ep.is_virtfn);
  assert(delayed_inits==(unsigned)chosen->poll_events&&wrapper.info==chosen);
  assert(c->cntrl_dev==&ep.dev&&c->iova_start==0&&observed_dma_mask==c->iova_stop);
  unsigned width=(ep.is_virtfn&&chosen->vf_dma_data_width)?chosen->vf_dma_data_width:chosen->dma_data_width;
  assert(observed_dma_mask==DMA_BIT_MASK(width));
  assert(c->fw_image==chosen->fw&&c->edl_image==chosen->edl&&c->embedded_sbl==chosen->embedded_sbl);
  assert(c->resume_wake_vote==(chosen==&mhi_embedded_sdx55_info)&&c->sfr_support==c->resume_wake_vote);
  assert(c->read_reg==mhi_pci_read_reg&&c->write_reg==mhi_pci_write_reg&&c->status_cb==mhi_pci_status_cb);
  assert(c->runtime_get==mhi_pci_runtime_get&&c->runtime_put==mhi_pci_runtime_put);
  assert(c->mru==chosen->mru_default&&c->name==chosen->name);
  assert(wrapper.reset_on_remove==(!ep.is_virtfn&&chosen->reset_on_remove));
  assert(c->edl_trigger==(chosen->edl_trigger?(void *)mhi_pci_generic_edl_trigger:NULL));
  assert(c->wake_get==(chosen->sideband_wake?(void *)mhi_pci_wake_get_nop:NULL));
  assert(c->wake_put==(chosen->sideband_wake?(void *)mhi_pci_wake_put_nop:NULL));
  assert(c->wake_toggle==(chosen->sideband_wake?(void *)mhi_pci_wake_toggle_nop:NULL));
  void *sahara=chosen->sahara_fw;
  if(!sahara&&(chosen==&mhi_qcom_qdu100_info||!strcmp(chosen->name,"qcom-qdu100")))sahara=&qdu100_sahara_fw;
  assert(c->sahara_fw==sahara);
  printf("PASS: normal constructor %s\n",tc);return 0;
 }
 assert(!prepares&&!starts&&!master_writes&&!timers&&!polls&&!wrapper.status);
 if(ok){assert(wrapper.probe_held&&wrapper.retained_owned&&wrapper.mhi_cntrl.diagnostic_probe_hold);assert(module_refs==1&&irq_depth==4);assert(wrapper.cold_pm_held==3);for(unsigned i=0;i<3;i++){struct device *d=i==0?&host:i==1?&root.dev:&ep.dev;assert(d->refs==1&&d->power.usage==1);}}
 else{assert(!module_refs&&!irq_depth&&!wrapper.cold_pm_held);assert(!host.refs&&!root.dev.refs&&!ep.dev.refs);assert(!host.power.usage&&!root.dev.power.usage&&!ep.dev.power.usage);if(registrations&&!is("registration"))assert(unregistrations==1);}
 if(is("late-master"))assert(!(command&PCI_COMMAND_MASTER));
 if(removing){
  bool consumed=is("cold-consumed-remove");
  if(consumed){module_refs++;host.power.usage++;root.dev.power.usage++;ep.dev.power.usage++;}
  mhi_pci_remove(&ep);
  assert(!wrapper.probe_held&&!wrapper.cold_pm_held&&!wrapper.cold_pin&&!wrapper.pci_state);
  assert(!host.refs&&!root.dev.refs&&!ep.dev.refs&&!irq_depth);
  assert(module_refs==(unsigned)consumed&&host.power.usage==(unsigned)consumed&&root.dev.power.usage==(unsigned)consumed&&ep.dev.power.usage==(unsigned)consumed);
  assert(unregistrations==1&&!transport_teardown&&!power_changes&&!(command&PCI_COMMAND_MASTER));
 }
 printf("PASS: cold probe %s\n",tc);return 0;
}
