/* SPDX-License-Identifier: GPL-2.0-only */
/* Actual MHI core functions; only leaf hardware/allocation peers are synthetic. */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <stddef.h>
#include <stdlib.h>
typedef uint32_t u32;
typedef uint64_t u64;
typedef uint64_t dma_addr_t;
typedef int irqreturn_t;
#define READ_ONCE(x) (x)
#define WRITE_ONCE(x,v) ((x)=(v))
#define IRQ_HANDLED 1
#define IRQ_WAKE_THREAD 2
#define IRQF_SHARED 1
#define IRQF_NO_SUSPEND 2
#define MHI_PM_DISABLE 1
#define MHI_PM_POR 2
#define MHI_PM_M2 4
#define MHI_PM_SYS_ERR_DETECT 8
#define MHI_REG_ACCESS_VALID(x) ((x)!=MHI_PM_DISABLE)
#define BHIOFF 0x28
#define BHIEOFF 0x2c
#define BHIE_RXVECADDR_LOW_OFFS 0
#define BHIE_RXVECSTATUS_OFFS 8
#define BHI_INTVEC 0x20
#define MHICTRL 0x38
#define MHICTRL_RESET_MASK 2
#define MHI_POWER_UP_CAPABLE(x) ((x)==MHI_EE_PBL)
#define MHI_IN_PBL(x) ((x)==MHI_EE_PBL)
#define TO_MHI_EXEC_STR(x) "ee"
#define write_lock_irq(p) ((void)(p))
#define write_unlock_irq(p) ((void)(p))
#define spin_lock_bh(p) ((void)(p))
#define spin_unlock_bh(p) ((void)(p))
#define le64_to_cpu(x) (x)
/* PRODUCTION MHI STATE */
enum mhi_pm_state {dummy_pm};
enum mhi_ee_type {MHI_EE_PBL,MHI_EE_SBL,MHI_EE_RDDM,MHI_EE_EDL,MHI_EE_PTHRU,MHI_EE_MAX};
enum dev_st_transition {DEV_ST_TRANSITION_PBL,DEV_ST_TRANSITION_READY};
enum {MHI_CB_PENDING_DATA,MHI_CB_EE_RDDM,MHI_CB_FATAL_ERROR};
enum child_kind {WAKEUP_CHILD=1,TRANSPORT_CHILD=2,FOREIGN_CHILD=4};
struct device {int dummy;int kobj;bool registered,wake;unsigned children;const void *bus,*class;};
struct mhi_controller;
struct mhi_recovery_runtime;
struct mhi_device {struct device dev;struct mhi_controller *mhi_cntrl;int dev_type,dev_wake;const char *name;};
struct mhi_ring {void *rp;};
struct mhi_event_ctxt {dma_addr_t rp;};
struct mhi_chan {struct mhi_device *mhi_dev;int mutex,completion,lock;unsigned er_index,intmod;};
struct mhi_cmd {int lock;};
struct list_head {int dummy;};
struct mhi_controller;
struct mhi_event {struct mhi_controller *mhi_cntrl;struct mhi_ring ring;unsigned er_index,irq,intmod;int data_type,lock;bool cl_manage,offload_ev;struct mhi_chan *mhi_chan;int task;};
struct mhi_controller {
 struct mhi_recovery_runtime *recovery; /* Legacy/cold cases keep this disabled. */
 bool diagnostic_probe_hold,embedded_sbl,mission_mode_done,fbc_download,bounce_buf;
 struct mhi_device *mhi_dev; struct mhi_event *mhi_event;struct device *cntrl_dev;
 struct {struct mhi_event_ctxt *er_ctxt;} *mhi_ctxt;
 int pm_lock,pm_mutex,state_event,pm_state,db_access;int *irq;int transition_lock,wlock,st_worker,index;struct list_head transition_list;
 struct mhi_cmd *mhi_cmd;struct mhi_chan *mhi_chan;unsigned max_chan;void *hiprio_wq,*map_single,*unmap_single,*debugfs_dentry,*edl_trigger;enum mhi_ee_type ee;
 u32 total_ev_rings,nr_irqs;unsigned long irq_flags;unsigned timeout_ms;size_t reg_len,rddm_size,seg_len;
 char *regs,*bhi,*bhie;void *rddm_image,*fbc_image,*sfr;int dev_wake,pending_pkts;
 void (*wake_get)(struct mhi_controller*,bool);
 void (*wake_put)(struct mhi_controller*,bool);
 void (*wake_toggle)(struct mhi_controller*);
 void (*status_cb)(struct mhi_controller*,int);void *runtime_get,*runtime_put,*read_reg,*write_reg;
};
typedef int spinlock_t;
typedef int wait_queue_head_t;
struct srcu_struct { int unused; };
struct mutex { int held; };
struct iommu_domain { int unused; };
#define spin_lock_irqsave(p,f) do {(void)(p);(f)=0;}while(0)
#define spin_unlock_irqrestore(p,f) do {(void)(p);(void)(f);}while(0)
/* PRODUCTION OPERATION API */
/* These compatibility cases never publish an operational runtime. */
int mhi_recovery_operation_get(struct mhi_controller *c)
{
 assert(c);
#ifdef COLD_HAS_RECOVERY_RUNTIME
 if(c->recovery){if(c->recovery->detached)return -ESHUTDOWN;c->recovery->operations.unused++;return 1;}
#endif
 return 0;
}
void mhi_recovery_operation_put(struct mhi_controller *c, int token)
{
 assert(c);
#ifdef COLD_HAS_RECOVERY_RUNTIME
 if(c->recovery&&token>0){assert(token==1&&c->recovery->operations.unused>0);c->recovery->operations.unused--;return;}
#endif
 assert(token<=0);
}
#define MHI_PCI_DEV_STARTED 0
#define MHI_PCI_DEV_SUSPENDED 1
struct mhi_pci_device {struct mhi_controller mhi_cntrl;struct {bool active;} fast_state;unsigned long status;};
static int test_bit(unsigned bit,const unsigned long *status){return !!(*status&(1UL<<bit));}
static int atomic_read(int *value){return *value;}
static int mhi_bus_type,wakeup_class,foreign_bus;
static int device_for_each_child(struct device *parent,void *data,int (*fn)(struct device*,void*)){
 for(unsigned kind=WAKEUP_CHILD;kind<=FOREIGN_CHILD;kind<<=1){
  if(!(parent->children&kind))continue;
  struct device child={.bus=kind==TRANSPORT_CHILD?&mhi_bus_type:kind==FOREIGN_CHILD?&foreign_bus:NULL,
                       .class=kind==WAKEUP_CHILD?&wakeup_class:NULL};
  int ret=fn(&child,data);if(ret)return ret;
 }
 return 0;
}
static unsigned waiter_wakes,mmio,allocations,scheduled,irq_enables,notifications;
static bool mhi_fast_resume_pending(struct mhi_controller *c){return false;}
static void wake_up_all(int *q){waiter_wakes++;}
static bool is_valid_ring_ptr(struct mhi_ring *r,dma_addr_t ptr){return true;}
static void *mhi_to_virtual(struct mhi_ring *r,dma_addr_t ptr){return (void*)(uintptr_t)ptr;}
static void mhi_notify(struct mhi_device *d,int cb){notifications++;}
static void tasklet_schedule(int *t){scheduled++;}
/* Evaluate the device argument, so a moved guard cannot hide a null dereference. */
static void dev_dbg(struct device *d,const char *fmt,...){assert(d);}
#define dev_info dev_dbg
#define dev_err dev_dbg
static enum mhi_state mhi_get_mhi_state(struct mhi_controller *c){mmio++;return MHI_STATE_READY;}
static enum mhi_ee_type mhi_get_exec_env(struct mhi_controller *c){mmio++;return MHI_EE_MAX;}
static void trace_mhi_intvec_states(struct mhi_controller *c,int ee,int state){}
static enum mhi_pm_state mhi_tryset_pm_state(struct mhi_controller *c,int state){return (enum mhi_pm_state)state;}
static bool mhi_is_active(struct mhi_controller *c){return false;}
static void mhi_uevent_notify(struct mhi_controller *c,int ee){notifications++;}
static void mhi_pm_sys_err_handler(struct mhi_controller *c){scheduled++;}
static void cold_mutex_lock(int *p){assert(!*p);*p=1;}
static void cold_mutex_unlock(int *p){assert(*p);*p=0;}
static void cold_runtime_lock(struct mutex *p){assert(!p->held);p->held=1;}
static void cold_runtime_unlock(struct mutex *p){assert(p->held);p->held=0;}
#define mutex_lock(p) _Generic((p), int *: cold_mutex_lock, struct mutex *: cold_runtime_lock)(p)
#define mutex_unlock(p) _Generic((p), int *: cold_mutex_unlock, struct mutex *: cold_runtime_unlock)(p)
static int mhi_init_dev_ctxt(struct mhi_controller *c){allocations++;return -ENOMEM;}
static void mhi_deinit_dev_ctxt(struct mhi_controller *c){}
static void mhi_sfr_prepare(struct mhi_controller *c){}
static int mhi_read_reg(struct mhi_controller *c,void *base,int off,u32 *v){mmio++;*v=0;return 0;}
static void memset_io(void *p,int value,size_t n){mmio++;}
static void mhi_alloc_bhie_table(struct mhi_controller *c,void **p,size_t n){allocations++;}
static int mhi_rddm_prepare(struct mhi_controller *c,void *p){return 0;}
static void mhi_free_bhie_table(struct mhi_controller *c,void *p){}
static void mhi_assert_dev_wake(struct mhi_controller *c,bool force){}
static void mhi_deassert_dev_wake(struct mhi_controller *c,bool force){}
static void mhi_toggle_dev_wake_nop(struct mhi_controller *c){}
static void mhi_toggle_dev_wake(struct mhi_controller *c){}
static void mhi_write_reg(struct mhi_controller *c,void *base,int off,u32 v){mmio++;}
static void mhi_set_mhi_state(struct mhi_controller *c,enum mhi_state s){mmio++;}
static int mhi_poll_reg_field(struct mhi_controller *c,void *base,int off,u32 mask,u32 v,u32 interval,unsigned timeout){mmio++;return 0;}
static const char *mhi_state_str(enum mhi_state s){return "state";}
static void enable_irq(int irq){irq_enables++;}
/* PRODUCTION QUEUE API */
int mhi_queue_state_transition(struct mhi_controller *c,enum dev_st_transition next){scheduled++;return 0;}
typedef unsigned short umode_t;
struct kobject {struct device *dev;};
struct attribute {umode_t mode;};
struct device_attribute {struct attribute attr;};
struct attribute_group {struct attribute **attrs;umode_t (*is_visible)(struct kobject*,struct attribute*,int);};
static struct device_attribute dev_attr_serial_number={.attr={0444}},dev_attr_oem_pk_hash={.attr={0444}},dev_attr_soc_reset={.attr={0200}},dev_attr_trigger_edl={.attr={0200}};
static struct device *kobj_to_dev(struct kobject *k){return k->dev;}
#define container_of(ptr,type,member) ((type*)((char*)(ptr)-offsetof(type,member)))
/* MHI DEVICE MACRO */
#define ATTRIBUTE_GROUPS(name) static const struct attribute_group name##_group={.attrs=name##_attrs};static const struct attribute_group *name##_groups[]={&name##_group,NULL}
static unsigned requests,irq_depth,irq_owners;
static bool request_failure;
static unsigned fail_request;
irqreturn_t mhi_intvec_handler(int irq,void *data);
irqreturn_t mhi_intvec_threaded_handler(int irq,void *data);
irqreturn_t mhi_irq_handler(int irq,void *data);
static int request_threaded_irq(int irq,irqreturn_t (*top)(int,void*),irqreturn_t (*thread)(int,void*),unsigned long flags,const char *name,void *data){
 assert(flags==(IRQF_SHARED|IRQF_NO_SUSPEND));requests++;if(requests==fail_request)return -EIO;irq_owners++;
 if(((struct mhi_controller*)data)->diagnostic_probe_hold&&top(irq,data)==IRQ_WAKE_THREAD){thread(irq,data);}return 0;
}
static int request_irq(int irq,irqreturn_t (*handler)(int,void*),unsigned long flags,const char *name,void *data){
 assert(flags==(IRQF_SHARED|IRQF_NO_SUSPEND));requests++;
 if((request_failure&&requests==3)||requests==fail_request)return -EIO;
 irq_owners++;if(((struct mhi_event*)data)->mhi_cntrl->diagnostic_probe_hold)handler(irq,data);return 0;
}
static void disable_irq(int irq){irq_depth++;}
static void free_irq(int irq,void *data){assert(irq_owners);if(--irq_owners==0)irq_depth=0;}
#define NR_OF_CMD_RINGS 1
#define WQ_HIGHPRI 1
#define MHI_ER_CTRL 1
#define MHI_DEVICE_CONTROLLER 1
#define GFP_KERNEL 0
#define IS_ERR(p) ((intptr_t)(p)<0)
#define PTR_ERR(p) ((intptr_t)(p))
typedef unsigned long ulong;
struct mhi_controller_config {int dummy;};
static int mhi_controller_ida;
static unsigned metadata,device_objects,wake_sources,ida_entries,debugfs_creates,edl_creates,edl_removes;
static const char *reg_case;
static bool reg_is(const char *s){return reg_case&&!strcmp(reg_case,s);}
static void *meta_alloc(size_t n){metadata++;void *p=calloc(1,n);assert(p);return p;}
static void kfree(void *p){if(p){assert(metadata);metadata--;free(p);}}
#define vfree kfree
static int parse_config(struct mhi_controller *c,const struct mhi_controller_config *cfg){
 if(reg_is("register-parse"))return -ENOMEM;
 c->max_chan=1;c->total_ev_rings=3;c->nr_irqs=1;
 c->mhi_event=meta_alloc(3*sizeof(*c->mhi_event));c->mhi_chan=meta_alloc(sizeof(*c->mhi_chan));return 0;
}
static void *cmd_alloc(size_t n){return reg_is("register-command")?NULL:meta_alloc(n);}
#define kzalloc_objs(obj,n) cmd_alloc(sizeof(obj)*(n))
#define INIT_LIST_HEAD(p) ((void)(p))
#define mutex_init(p) (*(p)=0)
#define rwlock_init(p) (*(p)=0)
#define spin_lock_init(p) (*(p)=0)
#define INIT_WORK(p,fn) ((void)(p),(void)(fn))
#define init_waitqueue_head(p) (*(p)=0)
#define init_completion(p) (*(p)=0)
static void mhi_pm_st_worker(void){}
static void mhi_ctrl_ev_task(ulong data){}
static void mhi_ev_task(ulong data){}
static void tasklet_init(int *task,void (*fn)(ulong),ulong data){}
static void *alloc_ordered_workqueue(const char *name,int flags){return reg_is("register-workqueue")?NULL:meta_alloc(1);}
static void destroy_workqueue(void *p){kfree(p);}
static void mhi_map_single_use_bb(void){}
static void mhi_unmap_single_use_bb(void){}
static void mhi_map_single_no_bb(void){}
static void mhi_unmap_single_no_bb(void){}
static int ida_alloc(int *ida,int gfp){if(reg_is("register-ida"))return -ENOMEM;ida_entries++;return 1;}
static void ida_free(int *ida,int id){assert(ida_entries);ida_entries--;}
static struct mhi_device *mhi_alloc_device(struct mhi_controller *c){
 if(reg_is("register-device"))return (void*)(intptr_t)-ENOMEM;
 struct mhi_device *d=calloc(1,sizeof(*d));assert(d);d->mhi_cntrl=c;device_objects++;return d;
}
static void dev_set_name(struct device *d,const char *fmt,int index){}
static const char *dev_name(struct device *d){return "mhi-test";}
static int device_wakeup_disable(struct device *d){
 if(d->wake){assert(wake_sources);wake_sources--;if(d->registered){assert(d->children&WAKEUP_CHILD);d->children&=~WAKEUP_CHILD;}d->wake=false;}return 0;
}
static int device_init_wakeup(struct device *d,bool enable){if(enable){wake_sources++;d->wake=true;return 0;}return device_wakeup_disable(d);}
/* dpm_sysfs_add adds a pending wakeup_source as a child during device_add.
 * Model that device-core boundary, so real registration reaches real offline
 * admission with the same bookkeeping child as CONFIG_PM_SLEEP=y kernels. */
static int device_add(struct device *d){if(reg_is("register-device-add"))return -EIO;d->registered=true;if(d->wake)d->children|=WAKEUP_CHILD;return 0;}
static void device_del(struct device *d){assert(d->registered);device_wakeup_disable(d);d->registered=false;assert(!d->children);}
static void put_device(struct device *d){assert(!d->registered&&device_objects);device_objects--;free((char*)d - offsetof(struct mhi_device,dev));}
/* Real macro requires identifier 'dev'; use a typed expression for fixture release. */
static int sysfs_create_file(void *k,struct attribute *attr){if(reg_is("register-sysfs"))return -EIO;edl_creates++;return 0;}
static void sysfs_remove_file(void *k,struct attribute *attr){edl_removes++;}
static void mhi_create_debugfs(struct mhi_controller *c){debugfs_creates++;c->debugfs_dentry=(void*)1;}
static void mhi_destroy_debugfs(struct mhi_controller *c){c->debugfs_dentry=NULL;}
/* ATTRIBUTE CODE */
int mhi_recovery_irq_enable(struct mhi_controller *c)
{
 (void)c;
 assert(!"legacy/cold source must not enter the operational IRQ owner");
 return -EOPNOTSUPP;
}
int mhi_recovery_irq_detach(struct mhi_controller *c)
{
#ifdef COLD_HAS_RECOVERY_RUNTIME
 assert(c->recovery&&!c->recovery->operations.unused);
 c->recovery->detached=c->recovery->blocked=true;
 if(c->recovery->irqs_registered){
  for(unsigned int i=0;i<c->total_ev_rings;i++)if(!c->mhi_event[i].offload_ev)free_irq(c->irq[c->mhi_event[i].irq],&c->mhi_event[i]);
  free_irq(c->irq[0],c);c->recovery->irqs_registered=false;
 }
 c->recovery->irqs_enabled=false;return 0;
#else
 (void)c;
 assert(!"legacy/cold source must not detach an operational IRQ owner");
 return -EOPNOTSUPP;
#endif
}
bool mhi_recovery_blocked(struct mhi_controller *c)
{
#ifdef COLD_HAS_RECOVERY_RUNTIME
 if(c->recovery)return c->recovery->blocked || c->recovery->detached
#ifdef COLD_HAS_INITIAL_CONSTRUCTION
  ||c->recovery->initializing
#endif
  ;
#else
 assert(!c->recovery);
#endif
 return false;
}

/* Disabled-owner peers only; the operational suites execute actual owners. */
u64 mhi_recovery_context_generation(struct mhi_controller *c)
{ assert(!c->recovery); return 0; }
int mhi_recovery_power_up_begin(struct mhi_controller *c,u64 generation)
{ assert(!c->recovery && !generation); return 0; }
int mhi_recovery_request_generation(struct mhi_controller *c,u64 generation)
{ (void)c; (void)generation; assert(!"legacy code must not request an operational generation"); return -EOPNOTSUPP; }

/* CORE CODE */
/* OFFLINE CODE */
int main(int argc,char **argv){
 int vectors[1]={0};struct mhi_controller c={.irq=vectors,.diagnostic_probe_hold=true,.pm_state=MHI_PM_DISABLE};
 struct mhi_event ev={.mhi_cntrl=&c};
 struct mhi_device dev={0};
 assert(argc==2);assert(mhi_dev_groups[0]==&mhi_dev_group);
#ifdef COLD_HAS_INITIAL_CONSTRUCTION
 if(!strncmp(argv[1],"operational-",12)){
  struct iommu_domain domain={0};
  struct mhi_recovery_runtime runtime={.initializing=true,.blocked=true,.context_generation=1,
   .epoch={.phase=MHI_RECOVERY_BOOTING,.generation=1,.endpoint=&dev.dev,.domain=&domain}};
  struct mhi_controller_config cfg={0};c.recovery=&runtime;c.diagnostic_probe_hold=false;
  c.cntrl_dev=&dev.dev;c.regs=(void*)0x1000;c.reg_len=4096;c.nr_irqs=1;c.edl_trigger=(void*)1;
  c.runtime_get=(void*)1;c.runtime_put=(void*)1;c.status_cb=(void*)1;c.read_reg=(void*)1;c.write_reg=(void*)1;
  reg_case=!strcmp(argv[1],"operational-register-fails")?"register-device":
   !strcmp(argv[1],"operational-add-fails")?"register-device-add":
   !strcmp(argv[1],"operational-sysfs-fails")?"register-sysfs":"register-normal";
  int ret=mhi_register_controller(&c,&cfg);
  if(strstr(argv[1],"fails")){
   assert(ret<0&&!runtime.core_registered&&!irq_owners&&!metadata&&!device_objects&&!ida_entries&&!wake_sources);return 0;
  }
  assert(!ret&&runtime.initializing&&runtime.blocked&&runtime.core_registered&&runtime.irqs_registered);
  if(!strcmp(argv[1],"operational-publish")){
   assert(!mhi_recovery_publish_initial(&c)&&!runtime.initializing&&!runtime.blocked);
  }
  bool retain=!strcmp(argv[1],"operational-publish")||!strcmp(argv[1],"operational-live-context");
  if(!strcmp(argv[1],"operational-live-context"))c.mhi_ctxt=(void*)&dev;
  unsigned before=metadata;struct mhi_device *original=c.mhi_dev;
  mhi_unregister_controller(&c);
  if(retain){
   assert(runtime.detached&&runtime.core_registered&&metadata==before&&c.mhi_dev==original&&!irq_owners);
   /* Host-only disposal after proving refusal; never a production reopen. */
   runtime.initializing=true;c.mhi_ctxt=NULL;mhi_unregister_controller(&c);
  }
  assert(!runtime.core_registered&&!metadata&&!device_objects&&!ida_entries&&!irq_owners);
  assert(!c.mhi_dev&&!c.mhi_cmd&&!c.mhi_event&&!c.mhi_chan);
  mhi_unregister_controller(&c);assert(!metadata&&!device_objects&&!ida_entries&&!irq_owners);return 0;
 }
#endif
 if(!strncmp(argv[1],"register-",9)){
  reg_case=argv[1];struct mhi_controller_config cfg={0};
  c.cntrl_dev=&dev.dev;c.regs=(void*)0x1000;c.reg_len=4096;c.nr_irqs=1;c.edl_trigger=(void*)1;
  c.runtime_get=(void*)1;c.runtime_put=(void*)1;c.status_cb=(void*)1;c.read_reg=(void*)1;c.write_reg=(void*)1;
  bool normal=reg_is("register-normal");c.diagnostic_probe_hold=!normal;
  if(reg_is("register-primary-irq"))fail_request=1;
  if(reg_is("register-event-irq"))fail_request=3;
  int ret=mhi_register_controller(&c,&cfg);
  bool ok=reg_is("register-held")||normal||reg_is("register-held-offline")||reg_is("register-held-transport-child")||reg_is("register-held-foreign-child");
  assert((ret==0)==ok);
  if(ok){
   struct mhi_pci_device pci={.mhi_cntrl=c};
   bool injected_child=reg_is("register-held-transport-child")||reg_is("register-held-foreign-child");
   unsigned kind=reg_is("register-held-transport-child")?TRANSPORT_CHILD:FOREIGN_CHILD;
   if(injected_child)c.mhi_dev->dev.children|=kind;
   bool offline=mhi_pci_retained_offline(&pci);
   if(offline!=(!normal&&!injected_child))fprintf(stderr,"registration-to-offline: case=%s offline=%d wake_sources=%u children=%u\n",reg_case,offline,wake_sources,c.mhi_dev->dev.children);
   assert(offline==(!normal&&!injected_child));
   if(injected_child)c.mhi_dev->dev.children&=~kind;
   assert(c.mhi_dev&&wake_sources==(unsigned)normal&&c.mhi_dev->dev.children==(unsigned)normal&&irq_owners==4&&irq_depth==4);
   assert(debugfs_creates==(unsigned)normal&&edl_creates==(unsigned)normal);
   mhi_unregister_controller(&c);assert(edl_removes==(unsigned)normal);
   assert(!mmio&&!waiter_wakes&&!scheduled&&!allocations&&!irq_enables&&!notifications);
  }
  if(metadata||device_objects||wake_sources||ida_entries||irq_owners||irq_depth)fprintf(stderr,"registration resources: metadata=%u devices=%u wake=%u ida=%u irq=%u depth=%u\n",metadata,device_objects,wake_sources,ida_entries,irq_owners,irq_depth);
  assert(!metadata&&!device_objects&&!wake_sources&&!ida_entries&&!irq_owners&&!irq_depth);return 0;
 }
 else if(!strcmp(argv[1],"irq-setup")||!strcmp(argv[1],"irq-setup-error")){
  struct mhi_event events[3]={{.mhi_cntrl=&c},{.mhi_cntrl=&c},{.mhi_cntrl=&c}};
  c.cntrl_dev=&dev.dev;c.total_ev_rings=3;c.nr_irqs=1;c.mhi_event=events;request_failure=!strcmp(argv[1],"irq-setup-error");
  int ret=mhi_init_irq_setup(&c);
  if(request_failure){assert(ret==-EIO&&!irq_owners&&!irq_depth);}
  else{assert(!ret&&requests==4&&irq_owners==4&&irq_depth==4);mhi_deinit_free_irq(&c);assert(!irq_owners&&!irq_depth);}
  assert(!mmio&&!waiter_wakes&&!scheduled&&!allocations&&!irq_enables);return 0;
 }
 else if(!strcmp(argv[1],"visibility")||!strcmp(argv[1],"normal-visibility")){
  dev.mhi_cntrl=&c;struct kobject k={.dev=&dev.dev};bool held=!strcmp(argv[1],"visibility");c.diagnostic_probe_hold=held;
  for(int i=0;mhi_dev_attrs[i];i++){umode_t mode=mhi_dev_group.is_visible?mhi_dev_group.is_visible(&k,mhi_dev_attrs[i],i):mhi_dev_attrs[i]->mode;assert(mode==(held?0:mhi_dev_attrs[i]->mode));}return 0;
 }
#ifdef COLD_HAS_RECOVERY_RUNTIME
 else if(!strncmp(argv[1],"unregistered-",13)||!strncmp(argv[1],"blocked-irq-",12)){
  struct mhi_recovery_runtime runtime={0};c.recovery=&runtime;c.diagnostic_probe_hold=false;
  bool blocked=!strncmp(argv[1],"blocked-irq-",12);
  runtime.irqs_registered=blocked;runtime.blocked=blocked;
  const char *kind=argv[1]+(blocked?12:13);
  if(!strcmp(kind,"primary"))assert(mhi_intvec_handler(1,&c)==IRQ_HANDLED);
  else if(!strcmp(kind,"threaded"))assert(mhi_intvec_threaded_handler(1,&c)==IRQ_HANDLED);
  else{assert(!strcmp(kind,"event"));assert(mhi_irq_handler(1,&ev)==IRQ_HANDLED);}
  assert(!waiter_wakes&&!mmio&&!scheduled&&!allocations&&!irq_enables&&!notifications);
  return 0;
 }
#endif
 else if(!strcmp(argv[1],"primary"))assert(mhi_intvec_handler(1,&c)==IRQ_HANDLED);
 else if(!strcmp(argv[1],"threaded"))assert(mhi_intvec_threaded_handler(1,&c)==IRQ_HANDLED);
 else if(!strcmp(argv[1],"event"))assert(mhi_irq_handler(1,&ev)==IRQ_HANDLED);
 else if(!strcmp(argv[1],"prepare"))assert(mhi_prepare_for_power_up(&c)==-ESHUTDOWN);
 else if(!strcmp(argv[1],"start"))assert(mhi_async_power_up(&c)==-ESHUTDOWN);
 else if(!strcmp(argv[1],"normal-primary")){c.diagnostic_probe_hold=false;c.mhi_dev=&dev;assert(mhi_intvec_handler(1,&c)==IRQ_WAKE_THREAD);assert(waiter_wakes==1);return 0;}
 else if(!strcmp(argv[1],"normal-prepare")){c.diagnostic_probe_hold=false;c.mhi_dev=&dev;assert(mhi_prepare_for_power_up(&c)==-ENOMEM);assert(allocations==1);return 0;}
 else if(!strcmp(argv[1],"normal-start")){c.diagnostic_probe_hold=false;c.mhi_dev=&dev;assert(mhi_async_power_up(&c)==-EIO);assert(mmio==2);return 0;}
 else assert(!"unknown test");
 assert(!waiter_wakes&&!mmio&&!allocations&&!scheduled&&!irq_enables&&!notifications);
 assert(!c.mhi_dev&&!c.mhi_ctxt&&!c.pm_mutex&&c.pm_state==MHI_PM_DISABLE);
 printf("PASS: cold core %s\n",argv[1]);return 0;
}
