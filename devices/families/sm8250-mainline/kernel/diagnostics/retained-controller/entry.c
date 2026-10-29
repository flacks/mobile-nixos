/* SPDX-License-Identifier: GPL-2.0-only */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <sys/types.h>
typedef uint16_t u16;
#define READ_ONCE(x) (x)
#define WRITE_ONCE(x,y) ((x)=(y))
#define ARRAY_SIZE(x) (sizeof(x)/sizeof((x)[0]))
#define CAP_SYS_ADMIN 1
#define IOMMU_DOMAIN_DMA 3
#define PCI_D0 0
#define RPM_ACTIVE 0
#define THIS_MODULE NULL
#define PCI_COMMAND 4
#define PCI_COMMAND_MASTER 4
#define MHI_PCI_DEV_STARTED 0
#define HEALTH_CHECK_PERIOD 2
#define jiffies 0
#define raw_spin_lock_irqsave(lock,flags) ((void)(lock),(flags)=0)
#define raw_spin_unlock_irqrestore(lock,flags) ((void)(lock),(void)(flags))
struct list_head { bool singular, empty; };
struct device_driver { const char *name; };
struct device { int id; bool registered; void *data; struct device_driver *driver; struct { int runtime_status; } power; };
struct pci_bus { int number, domain; struct list_head devices; };
struct pci_dev { struct device dev; struct pci_bus *bus; unsigned vendor,device,devfn; bool is_virtfn,is_busmaster; int current_state; };
struct pci_host_bridge { struct { struct device *parent; } dev; };
struct iommu_domain { int type; };
struct mhi_device { struct device dev; };
struct mhi_controller { struct device *cntrl_dev; struct mhi_device *mhi_dev; bool diagnostic_probe_hold;int irq[1],pm_mutex,transition_lock,st_worker;struct list_head transition_list; };
struct mhi_pci_device {struct iommu_domain *retained_transport_domain;struct mhi_controller mhi_cntrl; void *info,*pci_state; bool retained_owned,retained_reset_seen,retained_ready_seen,probe_held;int retained_mmio_lock,retained_result,retained_abort_result;unsigned retained_phase;unsigned long status;int health_check_timer,recovery_work;};
struct device_attribute {};
static bool retained_diagnostic=true,retained_diagnostic_consumed;
static bool retained_bootstrap,retained_probe_hold,retained_transport;
static int retained_diagnostic_lock,mhi_embedded_sdx55_info;
static struct device host={.id=0,.registered=true};
static struct pci_dev root={.dev={.id=1,.registered=true}},ep={.dev={.id=2,.registered=true}};
static struct pci_bus rbus={.domain=2,.devices={true}},bus={.number=1,.domain=2,.devices={true}};
static struct pci_host_bridge bridge={.dev={.parent=&host}};
static struct iommu_domain domain={IOMMU_DOMAIN_DMA},other={IOMMU_DOMAIN_DMA};
static const char *testcase;
static bool locks[7],cap=true,board=true,offline=true;
static unsigned effects,holds,disabled,irqs,module_refs,wakes,worker_restores,domain_calls;
static int err_restore,err_epoch;
static bool is(const char *c) {return !strcmp(testcase,c);}
static void *dev_get_drvdata(struct device *d) {return d->data;}
static struct pci_dev *to_pci_dev(struct device *d) {return d==&ep.dev?&ep:&root;}
static bool capable(int c) {return cap;}
static bool sysfs_streq(const char *a,const char *b) {return !strcmp(a,b);}
static bool of_machine_is_compatible(const char *s) {return board;}
static bool mutex_trylock(int *p) {
 int n=p==&retained_diagnostic_lock?0:6;
 if((n==0&&is("lock-serial"))||(n==6&&is("lock-mhi")))return false;
 assert(!locks[n]);locks[n]=true;return true;
}
static void mutex_unlock(int *p) {int n=p==&retained_diagnostic_lock?0:6;assert(locks[n]);locks[n]=false;}
static bool trylock_system_sleep(unsigned *f) {if(is("lock-sleep"))return false;*f=42;locks[1]=true;return true;}
static void unlock_system_sleep(unsigned f) {assert(f==42&&locks[1]);locks[1]=false;}
static struct pci_host_bridge *pci_find_host_bridge(struct pci_bus *b) {return &bridge;}
static struct pci_dev *pci_upstream_bridge(struct pci_dev *p) {return &root;}
static bool device_trylock(struct device *d) {assert(d==&host);if(is("lock-host"))return false;locks[2]=true;return true;}
static void device_unlock(struct device *d) {assert(locks[2]);locks[2]=false;}
static bool pci_trylock_rescan_remove(void) {if(is("lock-rescan"))return false;locks[3]=true;return true;}
static void pci_unlock_rescan_remove(void) {assert(locks[3]);locks[3]=false;}
static bool pci_dev_trylock(struct pci_dev *p) {int i=p==&root?4:5;if((i==4&&is("lock-root"))||(i==5&&is("lock-endpoint")))return false;locks[i]=true;return true;}
static void pci_dev_unlock(struct pci_dev *p) {int i=p==&root?4:5;assert(locks[i]);locks[i]=false;}
static bool device_is_registered(struct device *d) {return d->registered;}
static int pci_domain_nr(struct pci_bus *b) {return b->domain;}
static bool list_is_singular(struct list_head *l) {return l->singular;}
static bool list_empty(struct list_head *l) {return l->empty;}
static struct iommu_domain *iommu_get_domain_for_dev(struct device *d) {
 domain_calls++;if(is("domain-null"))return NULL;if(is("domain-change")&&domain_calls>1)return &other;return &domain;
}
static bool mhi_pci_retained_offline(struct mhi_pci_device *p) {return offline;}
static void pm_runtime_get_noresume(struct device *d) {holds++;}
static void __pm_runtime_disable(struct device *d,bool resume) {assert(!resume);disabled++;}
static void pm_runtime_enable(struct device *d) {assert(disabled);disabled--;}
static void pm_runtime_put_noidle(struct device *d) {assert(holds);holds--;}
static void timer_delete_sync(int *t) {}
static void mhi_pci_poll_stop(struct mhi_pci_device *p) {}
static void mhi_pci_poll_start(struct mhi_pci_device *p) {worker_restores++;}
static void cancel_work_sync(int *w) {if(is("worker-restarted")){offline=false;((struct mhi_pci_device*)ep.dev.data)->status=1;}}
#define spin_lock_irqsave(l,f) ((void)(l),(f)=0)
static void spin_unlock_irqrestore(int *l,unsigned long f) {}
static bool work_busy(int *w) {return is("pending-worker");}
static void pm_stay_awake(struct device *d) {wakes++;}
static void pm_relax(struct device *d) {assert(wakes);wakes--;}
static void disable_irq(int irq) {irqs++;}
static void enable_irq(int irq) {assert(irqs);irqs--;}
static void __module_get(void *m) {module_refs++;}
static void module_put(void *m) {assert(module_refs);module_refs--;}
static int qcom_pcie_retained_diagnostic(struct pci_dev *p,bool *attempted) {
 for(int i=0;i<7;i++)assert(locks[i]);
 assert(holds==(is("cold-controller-refusal")?6U:3U)&&disabled==3&&irqs==(is("cold-controller-refusal")?5U:1U)&&module_refs==(is("cold-controller-refusal")?2U:1U));
 if(is("controller-refusal")||is("cold-controller-refusal")){*attempted=false;return -EINVAL;}
 *attempted=true;effects++;return is("controller-failure")?-EIO:0;
}
static int qcom_pcie_retained_abort(struct pci_dev *p) {return is("abort-failure")?-EIO:0;}
static int mhi_pci_retained_restore(struct mhi_pci_device *p) {return err_restore;}
static int mhi_pci_retained_epoch(struct mhi_pci_device *p) {return err_epoch;}
static int pci_read_config_word(struct pci_dev *p,int where,u16 *c) {*c=is("late-master")?4:2;return 0;}
static void dev_info(struct device *d,const char *fmt,...) {}
static int test_bit(unsigned b,const unsigned long *s) {return !!(*s&(1UL<<b));}
static void mod_timer(int *t,unsigned time) {}
static int mhi_pci_retained_run(struct mhi_pci_device *p,bool *attempted);
static unsigned bootstrap_runs;
static int mhi_pci_retained_bootstrap_run(struct mhi_pci_device *p,bool *attempted)
{ bootstrap_runs++;return mhi_pci_retained_run(p,attempted); }
/* ENTRY CODE */
int main(int argc,char **argv) {
 struct mhi_device md={0};struct mhi_pci_device p={.info=&mhi_embedded_sdx55_info,.pci_state=&ep,.mhi_cntrl={.cntrl_dev=&ep.dev,.mhi_dev=&md,.transition_list={.empty=true}}};
 struct device_driver driver={.name="qcom-pcie"};ssize_t ret;bool consumed;
 assert(argc==2);bool transport=!strncmp(argv[1],"transport-",10);bool bootstrap=transport||!strncmp(argv[1],"bootstrap-",10);testcase=argv[1]+(bootstrap?10:0);host.driver=&driver;ep.dev.data=&p;ep.bus=&bus;root.bus=&rbus;ep.vendor=0x17cb;ep.device=0x0306;
 if(bootstrap){
  retained_bootstrap=retained_probe_hold=p.probe_held=p.mhi_cntrl.diagnostic_probe_hold=true;
  p.retained_owned=true;
  if(is("no-flag"))retained_bootstrap=false;
  if(is("no-hold"))retained_probe_hold=false;
  if(is("no-provenance"))p.probe_held=false;
  if(is("no-core-hold"))p.mhi_cntrl.diagnostic_probe_hold=false;
  if(is("no-owner"))p.retained_owned=false;
 }
 if(transport){retained_transport=true;if(is("no-mode"))retained_transport=false;if(is("no-bootstrap"))retained_bootstrap=false;}
 if(is("disabled"))retained_diagnostic=false;
 if(is("no-cap"))cap=false;
 if(is("wrong-board"))board=false;
 if(is("wrong-host"))driver.name="other";
 if(is("wrong-device"))ep.device=0;
 if(is("removed"))ep.dev.registered=false;
 if(is("extra-endpoint"))bus.devices.singular=false;
 if(is("wrong-domain"))domain.type=1;
 if(is("wrong-rc"))bus.domain=0;
 if(is("active"))offline=false;
 if(is("no-baseline"))p.pci_state=NULL;
 if(is("bad-pm"))ep.dev.power.runtime_status=1;
 if(is("pending-transition"))p.mhi_cntrl.transition_list.empty=false;
 if(is("repeat"))retained_diagnostic_consumed=true;
 if(is("restore-failure"))err_restore=-EIO;
 if(is("epoch-failure")||is("abort-failure"))err_epoch=-ETIMEDOUT;
 if(is("cold-controller-refusal")){p.retained_owned=true;holds=3;irqs=4;module_refs=1;}
 ret=transport&&!is("legacy-bootstrap")&&!is("legacy-diagnostic")?retained_transport_once_store(&ep.dev,NULL,is("bad-command")?"2":"1",1):bootstrap&&!is("legacy-diagnostic")?retained_bootstrap_once_store(&ep.dev,NULL,is("bad-command")?"2":"1",1):retained_diagnostic_once_store(&ep.dev,NULL,is("bad-command")?"2":"1",1);
 consumed=is("success")||is("controller-failure")||is("restore-failure")||is("epoch-failure")||is("abort-failure")||is("late-master");
 assert(effects==(unsigned)consumed);assert(p.retained_owned==(consumed||is("cold-controller-refusal")||(bootstrap&&!is("no-owner"))));assert(irqs==(is("cold-controller-refusal")?4U:(unsigned)consumed)&&module_refs==(is("cold-controller-refusal")?1U:(unsigned)consumed));
 assert(disabled==(consumed?3U:0U)&&holds==(is("cold-controller-refusal")?3U:consumed?3U:0U));assert(!wakes);
 for(int i=0;i<7;i++)assert(!locks[i]);
 if(consumed){assert(retained_diagnostic_consumed);assert((ret==1)==is("success"));}
 else assert(ret<0);
 if(is("worker-restarted"))assert(worker_restores==1);
 if(is("abort-failure"))assert(p.retained_abort_result==-EIO);
 if(is("controller-refusal"))assert(p.retained_result==-EINVAL);
 assert(bootstrap_runs==(unsigned)(bootstrap&&(consumed||is("controller-refusal")||is("cold-controller-refusal"))));
 printf("PASS: entry-%s\n",testcase);return 0;
}
