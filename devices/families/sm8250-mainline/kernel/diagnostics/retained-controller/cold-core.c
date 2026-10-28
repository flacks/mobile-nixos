/* SPDX-License-Identifier: GPL-2.0-only */
/* Actual MHI core functions; only leaf hardware/allocation peers are synthetic. */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <stddef.h>
typedef uint32_t u32;
typedef uint64_t dma_addr_t;
typedef int irqreturn_t;
#define READ_ONCE(x) (x)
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
enum mhi_state {MHI_STATE_RESET,MHI_STATE_READY,MHI_STATE_SYS_ERR};
enum mhi_pm_state {dummy_pm};
enum mhi_ee_type {MHI_EE_PBL,MHI_EE_SBL,MHI_EE_RDDM,MHI_EE_EDL,MHI_EE_PTHRU,MHI_EE_MAX};
enum dev_st_transition {DEV_ST_TRANSITION_PBL,DEV_ST_TRANSITION_READY};
enum {MHI_CB_PENDING_DATA,MHI_CB_EE_RDDM,MHI_CB_FATAL_ERROR};
struct device {int dummy;};
struct mhi_controller;
struct mhi_device {struct device dev;struct mhi_controller *mhi_cntrl;};
struct mhi_ring {void *rp;};
struct mhi_event_ctxt {dma_addr_t rp;};
struct mhi_chan {struct mhi_device *mhi_dev;};
struct mhi_controller;
struct mhi_event {struct mhi_controller *mhi_cntrl;struct mhi_ring ring;unsigned er_index,irq;bool cl_manage,offload_ev;struct mhi_chan *mhi_chan;int task;};
struct mhi_controller {
 bool diagnostic_probe_hold,embedded_sbl,mission_mode_done,fbc_download;
 struct mhi_device *mhi_dev; struct mhi_event *mhi_event;struct device *cntrl_dev;
 struct {struct mhi_event_ctxt *er_ctxt;} *mhi_ctxt;
 int pm_lock,pm_mutex,state_event,pm_state,irq[1],db_access;enum mhi_ee_type ee;
 u32 total_ev_rings,nr_irqs;unsigned long irq_flags;unsigned timeout_ms;size_t reg_len,rddm_size,seg_len;
 char *regs,*bhi,*bhie;void *rddm_image;
 void (*wake_get)(struct mhi_controller*,bool);
 void (*wake_put)(struct mhi_controller*,bool);
 void (*wake_toggle)(struct mhi_controller*);
 void (*status_cb)(struct mhi_controller*,int);
};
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
static void mutex_lock(int *p){assert(!*p);*p=1;}
static void mutex_unlock(int *p){assert(*p);*p=0;}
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
static void mhi_queue_state_transition(struct mhi_controller *c,enum dev_st_transition next){scheduled++;}
typedef unsigned short umode_t;
struct kobject {struct device *dev;};
struct attribute {umode_t mode;};
struct device_attribute {struct attribute attr;};
struct attribute_group {struct attribute **attrs;umode_t (*is_visible)(struct kobject*,struct attribute*,int);};
static struct device_attribute dev_attr_serial_number={.attr={0444}},dev_attr_oem_pk_hash={.attr={0444}},dev_attr_soc_reset={.attr={0200}};
static struct device *kobj_to_dev(struct kobject *k){return k->dev;}
static struct mhi_device *to_mhi_device(struct device *d){return (void*)((char*)d - offsetof(struct mhi_device,dev));}
#define ATTRIBUTE_GROUPS(name) static const struct attribute_group name##_group={.attrs=name##_attrs};static const struct attribute_group *name##_groups[]={&name##_group,NULL}
static unsigned requests,irq_depth,irq_owners;
static bool request_failure;
irqreturn_t mhi_intvec_handler(int irq,void *data);
irqreturn_t mhi_intvec_threaded_handler(int irq,void *data);
irqreturn_t mhi_irq_handler(int irq,void *data);
static int request_threaded_irq(int irq,irqreturn_t (*top)(int,void*),irqreturn_t (*thread)(int,void*),unsigned long flags,const char *name,void *data){
 assert(flags==(IRQF_SHARED|IRQF_NO_SUSPEND));requests++;irq_owners++;
 if(top(irq,data)==IRQ_WAKE_THREAD){thread(irq,data);}return 0;
}
static int request_irq(int irq,irqreturn_t (*handler)(int,void*),unsigned long flags,const char *name,void *data){
 assert(flags==(IRQF_SHARED|IRQF_NO_SUSPEND));requests++;
 if(request_failure&&requests==3)return -EIO;
 irq_owners++;handler(irq,data);return 0;
}
static void disable_irq(int irq){irq_depth++;}
static void free_irq(int irq,void *data){assert(irq_owners);if(--irq_owners==0)irq_depth=0;}
/* ATTRIBUTE CODE */
/* CORE CODE */
int main(int argc,char **argv){
 struct mhi_controller c={.diagnostic_probe_hold=true,.pm_state=MHI_PM_DISABLE};
 struct mhi_event ev={.mhi_cntrl=&c};
 struct mhi_device dev={0};
 assert(argc==2);assert(mhi_dev_groups[0]==&mhi_dev_group);
 if(!strcmp(argv[1],"irq-setup")||!strcmp(argv[1],"irq-setup-error")){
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
