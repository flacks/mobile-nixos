/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Jean Lucas <jean@4ray.co> */
/* Real constructor, original keeper, frames, UAPI, generation startup/reset/
 * retirement. Protocol/core allocation/destructor/sysfs leaves remain explicit;
 * no real modem/firmware/service readiness is asserted by this host composition.
 */
#include <stdarg.h>
#include <stddef.h>
#include <sys/types.h>
#define CAP_SYS_ADMIN 21
#define PAGE_SIZE 4096
#define ERR_PTR(v) ((void *)(intptr_t)(v))
#define IS_ERR(v) ((intptr_t)(v) < 0)
#define PTR_ERR(v) ((intptr_t)(v))
#define container_of(v,t,m) ((t *)((char *)(v)-offsetof(t,m)))
#define MHI_PCI_DEV_STARTED 0
#define MHI_PCI_DEV_SUSPENDED 1
#define MHI_PCI_DEV_MISSION_QUEUED 2
#define HEALTH_CHECK_PERIOD 10
#define set_bit(b,p) (*(p) |= 1UL << (b))
#define clear_bit(b,p) (*(p) &= ~(1UL << (b)))
static unsigned long jiffies;
struct device_attribute { int unused; };
struct pci_device_id { uintptr_t driver_data; };
/* ACTUAL_CONSTANTS */
/* ACTUAL_TYPES */
/* ACTUAL_FEATURE */
struct instantnoodle_sdx55_reset;
static int instantnoodle_sdx55_reset_get(struct pci_dev *ep, u64 source, u64 target,
					struct instantnoodle_sdx55_reset **out)
{ REQUIRE(false); return -EOPNOTSUPP; }
static int instantnoodle_sdx55_reset_apply(struct instantnoodle_sdx55_reset *reset,
					  struct pci_dev *ep, u64 source, u64 target)
{ REQUIRE(false); return -EOPNOTSUPP; }
static int instantnoodle_sdx55_reset_put(struct instantnoodle_sdx55_reset *reset)
{ REQUIRE(false); return -EOPNOTSUPP; }
static bool retained_diagnostic_consumed;
static struct kernfs_node directory_node = { 1 }, status_node = { 1 };
static unsigned lookups, notices, prepares, grants, startups, resets, retirements, handoffs;
static bool probe_complete, control_active, fail_startup, ambiguous_reset, missing_observer, controller_owned;
static u64 controller_generation;
#define PCI_VENDOR_ID 0
/* ACTUAL_ENDPOINT_RESET_CONSTANTS */
static unsigned soc_resets, reset_flushes, reset_waits;
static bool *controller_attempt;
static int pci_read_config_dword(struct pci_dev *dev, unsigned offset, u32 *value)
{ all_locked(); REQUIRE(dev == &endpoint && !offset); *value = 0x030617cb; return 0; }
static void writel(u32 value, void *address)
{
 all_locked(); struct mhi_pci_device *p = private_owner();
 REQUIRE(!spin_owner && controller_attempt && *controller_attempt);
 REQUIRE(p->recovery_runtime.blocked && p->retained_owned && !p->recovery_runtime.irqs_enabled);
 REQUIRE(p->recovery_runtime.epoch.effect_consumed && p->mhi_cntrl.mhi_ctxt);
 REQUIRE(value == 1 && address == registers + 0xb0 && soc_resets == resets && reset_waits == resets);
 soc_resets++;
}
static u32 readl(void *address)
{
 all_locked(); REQUIRE(!spin_owner && address == registers + 0xb0);
 REQUIRE(controller_attempt && *controller_attempt && soc_resets == resets + 1);
 REQUIRE(reset_flushes == resets && reset_waits == resets);
 reset_flushes++; return 1;
}
static void msleep(unsigned milliseconds)
{ all_locked(); REQUIRE(!spin_owner && milliseconds == 2000 && soc_resets == resets + 1 && reset_flushes == soc_resets && reset_waits == resets); reset_waits++; }
static void *dev_get_drvdata(struct device *dev) { return dev->data; }
static bool capable(int cap) { REQUIRE(cap == CAP_SYS_ADMIN); return true; }
static int sysfs_emit(char *buf,const char *fmt,...)
{ va_list ap;va_start(ap,fmt);int n=vsnprintf(buf,PAGE_SIZE,fmt,ap);va_end(ap);REQUIRE(n>=0&&n<PAGE_SIZE);return n; }
static struct kernfs_node *sysfs_get_dirent(struct kernfs_node *parent,const char *name)
{
 REQUIRE(probe_complete&&control_active&&!spin_owner&&parent==&directory_node&&!strcmp(name,"operational_recovery_status"));
 for(unsigned i=0;i<6;i++)REQUIRE(!locks[i]);
 lookups++;if(missing_observer)return NULL;status_node.refs++;return &status_node;
}
static void sysfs_put(struct kernfs_node *node)
{ REQUIRE(node==&status_node&&!spin_owner&&status_node.refs>1);status_node.refs--; }
static void sysfs_notify_dirent(struct kernfs_node *node)
{ REQUIRE(node==&status_node&&node->refs==2&&!spin_owner);REQUIRE(control_active||private_owner()->recovery_runtime.operations.readers>0);notices++; }
static struct work_struct *current_work(void) { return NULL; }
static int mhi_pci_recovery_fresh_pbl(struct mhi_pci_device *p)
{ all_locked();REQUIRE(p==private_owner()&&!(command&PCI_COMMAND_MASTER)&&!p->mhi_cntrl.mhi_ctxt);return 0; }
static int mhi_prepare_for_power_up(struct mhi_controller *c)
{
 all_locked();struct mhi_recovery_runtime *r=c->recovery;
 REQUIRE(c==&private_owner()->mhi_cntrl&&!(command&PCI_COMMAND_MASTER)&&!c->mhi_ctxt);
 REQUIRE(!r->blocked&&r->operations.readers>0&&!private_owner()->retained_owned);
 c->mhi_ctxt=malloc(64);REQUIRE(c->mhi_ctxt);prepares++;return 0;
}
static void pci_set_master(struct pci_dev *dev)
{
 all_locked();struct mhi_pci_device *p=private_owner();struct mhi_recovery_runtime *r=p->mhi_cntrl.recovery;
 REQUIRE(dev==&endpoint&&p->mhi_cntrl.mhi_ctxt&&r->operations.readers>0&&!r->blocked&&!p->retained_owned);
 REQUIRE(p->recovery_start_generation==r->context_generation&&p->recovery_start_attempted);
 REQUIRE(!(command&PCI_COMMAND_MASTER));command|=PCI_COMMAND_MASTER;grants++;
}
static int mhi_async_power_up(struct mhi_controller *c)
{
 REQUIRE(locks[0]&&locks[1]);for(unsigned i=2;i<6;i++)REQUIRE(!locks[i]);
 struct mhi_recovery_runtime *r=c->recovery;
 REQUIRE(r->operations.readers>0&&c->mhi_ctxt&&(command&PCI_COMMAND_MASTER));
 REQUIRE(!mhi_recovery_power_up_begin(c,r->context_generation));startups++;
 if(fail_startup)return -EIO;
 r->irqs_enabled=true;return 0;
}
int mhi_recovery_irq_quiesce(struct mhi_controller *c)
{ REQUIRE(c->recovery->blocked);c->recovery->irqs_enabled=false;return 0; }
static void mhi_pci_poll_start(struct mhi_pci_device *p)
{ REQUIRE(p==private_owner()&&!p->retained_owned&&!p->mhi_cntrl.recovery->blocked&&p->mhi_cntrl.recovery->operations.readers>0); }
static void mod_timer(struct timer_list *timer,unsigned long expires)
{ REQUIRE(timer==&private_owner()->health_check_timer&&expires==jiffies+HEALTH_CHECK_PERIOD); }
static int mhi_pci_recovery_quiesce(struct mhi_pci_device *p,struct mhi_recovery_quiescence *q)
{
 all_locked();struct mhi_recovery_runtime *r=p->mhi_cntrl.recovery;
 REQUIRE(r->epoch.phase==MHI_RECOVERY_QUIESCING&&!r->operations.readers&&p->mhi_cntrl.mhi_ctxt);
 r->blocked=p->retained_owned=true;r->irqs_enabled=false;clear_bit(MHI_PCI_DEV_STARTED,&p->status);
 p->mhi_cntrl.mission_mode_done=false;
 *q=(struct mhi_recovery_quiescence){.endpoint=&endpoint.dev,.domain=&domain,.generation=r->context_generation,
 .submissions_blocked=true,.mmio_drained=true,.irqs_drained=true};return 0;
}
static int qcom_pcie_recovery_begin(struct pci_dev *dev,struct iommu_domain *dom,u64 generation,
 int (*before)(void *),void (*apply)(void *),int (*offline)(void *),void *data,bool *attempted)
{
 REQUIRE(!offline);
 all_locked();REQUIRE(dev==&endpoint&&dom==&domain&&!controller_owned&&generation==private_owner()->recovery_runtime.context_generation+1);
 *attempted=false;controller_attempt=attempted;int ret=before(data);if(ret)return ret;
 REQUIRE(soc_resets==resets&&reset_waits==resets);apply(data);
 REQUIRE(soc_resets==resets+1&&reset_waits==resets+1);
 REQUIRE(private_owner()->recovery_runtime.epoch.effect_consumed&&private_owner()->mhi_cntrl.mhi_ctxt);
 *attempted=controller_owned=true;controller_generation=generation;resets++;command&=~PCI_COMMAND_MASTER;
 return ambiguous_reset?-ETIMEDOUT:0;
}
static int qcom_pcie_recovery_check(struct pci_dev *dev,struct iommu_domain *dom,u64 generation)
{ all_locked();REQUIRE(dev==&endpoint&&dom==&domain&&controller_owned&&generation==controller_generation&&!(command&PCI_COMMAND_MASTER));return 0; }
static int qcom_pcie_recovery_abort(struct pci_dev *dev,u64 generation)
{ all_locked();REQUIRE(dev==&endpoint&&controller_owned&&generation==controller_generation);return 0; }
static int mhi_pci_recovery_dma_fence(struct mhi_pci_device *p)
{
 all_locked();struct mhi_recovery_runtime *r=p->mhi_cntrl.recovery;
 REQUIRE(controller_owned&&!(command&PCI_COMMAND_MASTER)&&p->mhi_cntrl.mhi_ctxt&&r->epoch.effect_consumed);
 r->witness=(struct mhi_recovery_witness){.endpoint=&endpoint.dev,.domain=&domain,
 .generation=r->epoch.generation,.source_generation=r->context_generation,
 .reset_asserted=true,.reset_hold_complete=true,.link_restored=true,.master_clear=true,.pbl_fresh=true,.contexts_cleared=true};
 return mhi_recovery_record_dma_fence(&r->epoch,&r->witness);
}
int mhi_recovery_drain_old_users(struct mhi_controller *c,u64 generation)
{
 all_locked();struct mhi_recovery_runtime *r=c->recovery;
 REQUIRE(generation==r->context_generation&&mhi_recovery_can_return_buffer(&r->epoch,generation));
 REQUIRE(!r->users.readers&&!r->operations.readers);r->draining=r->users_drained=true;r->joined_generation=generation;return 0;
}
int mhi_recovery_retire_contexts(struct mhi_controller *c,u64 generation)
{
 all_locked();struct mhi_recovery_runtime *r=c->recovery;
 REQUIRE(generation==r->context_generation&&r->joined_generation==generation&&mhi_recovery_can_retire(&r->epoch,generation));
 REQUIRE(c->mhi_ctxt);free(c->mhi_ctxt);c->mhi_ctxt=NULL;retirements++;
 REQUIRE(!mhi_recovery_retired(&r->epoch));r->retired_generation=generation;return 0;
}
static int qcom_pcie_recovery_handoff(struct pci_dev *dev,u64 generation)
{
 all_locked();struct mhi_recovery_runtime *r=private_owner()->mhi_cntrl.recovery;
 REQUIRE(dev==&endpoint&&generation==controller_generation&&controller_owned&&r->epoch.old_retired&&!private_owner()->mhi_cntrl.mhi_ctxt);
 REQUIRE(!(command&PCI_COMMAND_MASTER));controller_owned=false;handoffs++;return 0;
}
/* Generic fallback must never be used by this operational composition. */
static void *devm_kzalloc(struct device *d,size_t n,int f) { REQUIRE(false);return NULL; }
static int mhi_pci_probe_hold(struct mhi_pci_device *p,const struct mhi_controller_config *cfg,u64 mask) { REQUIRE(false);return -EOPNOTSUPP; }
static int mhi_pci_claim(struct mhi_controller *c,unsigned bar,u64 mask) { REQUIRE(false);return -EIO; }
static int mhi_pci_get_irqs(struct mhi_controller *c,const struct mhi_controller_config *cfg) { REQUIRE(false);return -EIO; }
static void mhi_unprepare_after_power_down(struct mhi_controller *c) { REQUIRE(false); }
static bool pci_pme_capable(struct pci_dev *d,int state) { return false; }
static void pm_runtime_set_autosuspend_delay(struct device *d,unsigned delay) { REQUIRE(false); }
static void pm_runtime_use_autosuspend(struct device *d) { REQUIRE(false); }
static void pm_runtime_mark_last_busy(struct device *d) { REQUIRE(false); }
#define PCI_D3hot 3
#define dev_info(...) ((void)0)
#define dev_err(...) ((void)0)
/* ACTUAL_CHAIN */
static ssize_t issue(const char *text)
{ control_active=true;ssize_t ret=operational_recovery_control_store(&endpoint.dev,NULL,text,strlen(text));control_active=false;return ret; }
static void mission(struct mhi_controller *c)
{ c->ee=MHI_EE_AMSS;c->pm_state=MHI_PM_M0;c->mission_mode_done=true;REQUIRE(!mhi_recovery_mission_ready(c,c->recovery->context_generation)); }
int main(int argc,char **argv)
{
 REQUIRE(argc==2);const char *scenario=argv[1];mode="success";probe_mode=true;locks[5]=true;operational_recovery=true;
 endpoint.dev.driver=&mhi_pci_driver.driver;mhi_pci_driver.driver.owner=&module;endpoint.dev.kobj.sd=&directory_node;
 struct pci_device_id id={ (uintptr_t)&mhi_embedded_sdx55_info };
 REQUIRE(!mhi_pci_probe(&endpoint,(const void *)&id));probe_complete=true;locks[5]=false;probe_mode=false;
 struct mhi_pci_device *p=private_owner();struct mhi_controller *c=&p->mhi_cntrl;struct mhi_recovery_runtime *r=c->recovery;
 REQUIRE(p->recovery_private&&p->recovery_resources.published&&!c->mhi_ctxt&&!r->power_up_generation&&p->recovery_pm_held==3);
 REQUIRE(r->request==mhi_pci_recovery_requested&&!notices&&!lookups&&module.refs==1&&srcu_live==2);
 if(!strcmp(scenario,"missing-observer")){
  missing_observer=true;REQUIRE(issue("v1 start 1\n")==-ENOENT);
  REQUIRE(!prepares&&!grants&&!startups&&!p->recovery_start_generation&&!p->recovery_status_node);
  missing_observer=false;
 }
 fail_startup=!strcmp(scenario,"failed-first");
 ssize_t first=issue("v1 start 1\n");REQUIRE((first<0)==fail_startup);
 REQUIRE(prepares==1&&grants==1&&startups==1&&r->context_generation==1&&status_node.refs==2);
 unsigned before=grants;REQUIRE(issue("v1 start 1\n")==first&&grants==before&&startups==1);
 if(!fail_startup)mission(c);
 REQUIRE(!mhi_recovery_request_generation(c,1)&&r->blocked&&r->requested);
 REQUIRE(issue("v1 recover 2\n")==-ESTALE&&!resets&&grants==1);
 ambiguous_reset=!strcmp(scenario,"ambiguous-reset");
 ssize_t recovered=issue("v1 recover 1\n");
 if(ambiguous_reset){
  REQUIRE(recovered<0&&resets==1&&!retirements&&c->mhi_ctxt&&r->epoch.phase==MHI_RECOVERY_UNAVAILABLE);
  REQUIRE(issue("v1 recover 1\n")<0&&issue("v1 start 2\n")<0&&resets==1&&grants==1&&p->recovery_pm_held==3);
 }else{
  REQUIRE(recovered>0&&resets==1&&retirements==1&&handoffs==1&&!c->mhi_ctxt&&r->context_generation==1&&r->epoch.generation==2);
  REQUIRE(issue("v1 recover 1\n")==recovered&&resets==1&&retirements==1);
  REQUIRE(issue("v1 start 1\n")<0&&grants==1);
  fail_startup=false;REQUIRE(issue("v1 start 2\n")>0);mission(c);
  REQUIRE(prepares==2&&grants==2&&startups==2&&r->context_generation==2&&r->epoch.phase==MHI_RECOVERY_TRANSPORT_READY);
  if(!strcmp(scenario,"two-cycles")){
   REQUIRE(!mhi_recovery_request_generation(c,2)&&issue("v1 recover 2\n")>0&&issue("v1 start 3\n")>0);mission(c);
   REQUIRE(r->context_generation==3&&resets==2&&retirements==2&&handoffs==2&&prepares==3&&grants==3);
  }
  REQUIRE(pm_gets==pm_puts&&dev_gets-dev_puts==3&&!p->recovery_pm_held);
 }
 REQUIRE(lookups==(!strcmp(scenario,"missing-observer")?2u:1u)&&status_node.refs==2);
 REQUIRE(module.refs==1&&pin_owned&&pin_published&&mhi_pci_recovery_owner.pci==p&&!r->operations.readers);
 for(unsigned i=0;i<6;i++)REQUIRE(!locks[i]);
 /* Host-only raw heap disposal after assertions. Published kernel owners and
  * real DMA memory are never disposed by this test-only process teardown. */
 if(c->mhi_ctxt)free(c->mhi_ctxt);
 for(unsigned i=0;i<allocations;i++)if(!memory[i].freed)free(memory[i].pointer);
 return 0;
}
