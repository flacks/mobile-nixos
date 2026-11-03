/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Jean Lucas <jean@4ray.co> */
#include <stddef.h>
#include <stdarg.h>
typedef uint32_t u32;
typedef uint16_t u16;
typedef int pci_power_t;
struct pci_dev;
#define __maybe_unused
#define U32_MAX UINT32_MAX
#define HZ 100
#define PCI_VENDOR_ID 0
/* ACTUAL_POLICY_HEADER */
/* ACTUAL_RUNTIME_HEADER */
/* ACTUAL_PRODUCER_TYPES */
/* CLOSE_AVAILABLE */
/* TEARDOWN_AVAILABLE */
struct work_struct { int unused; };
struct delayed_work { struct work_struct work; };
struct timer_list { int unused; };
struct mhi_event { bool offload_ev; unsigned int irq; int task; };
struct mhi_chan { bool configured; pthread_rwlock_t lock; int ccs, completion; };
struct mhi_pci_dev_info { bool poll_events; };
struct pci_dev { struct device dev; bool is_virtfn; void *data; int current_state; };
struct mhi_pci_device {
    struct mhi_controller mhi_cntrl;
    const struct mhi_pci_dev_info *info;
    struct delayed_work poll_work;
    struct work_struct recovery_work;
    struct timer_list health_check_timer;
    unsigned long status;
    unsigned int poll_count;
    bool retained_owned;
    bool recovery_private;
    spinlock_t retained_mmio_lock;
    void *pci_state;
    bool probe_held, reset_on_remove;
};
static struct mhi_pci_device p;
static struct mhi_recovery_runtime r;
static struct pci_dev endpoint;
static struct mhi_pci_dev_info info={.poll_events=true};
static struct mhi_event event={.irq=1};
static struct iommu_domain domain;
static int irqs[2]={0,1};
static char registers[65536];
static const char *mode;
static atomic_int entered,release_action,closed,pending,worker_running,health_running;
static atomic_int reads,polls,missions,enqueues,cancels,pm_changes,lookups,timer_shutdown,timer_stopped,timer_arms;
static atomic_int recovery_enqueues;
static int liveness_logs, liveness_read, liveness_result, liveness_blocked, liveness_initializing;
static unsigned int liveness_vendor, liveness_ee, liveness_pm;
static unsigned long long liveness_generation;
static int irq_disables,irq_frees,task_kills;
static _Thread_local int pm_depth;
static _Thread_local struct work_struct *this_work;
static bool interrupt_context;
static bool quiescing;
static bool teardown_entry;
static unsigned long jiffies=17;
static void *system_long_wq=&p;
static bool is(const char *s) { return !strcmp(mode+(quiescing?8:0),s); }
static void mutex_lock(struct mutex *m) { REQUIRE(!pthread_mutex_lock(&m->lock)); }
static void mutex_unlock(struct mutex *m) { REQUIRE(!pthread_mutex_unlock(&m->lock)); }
#define lockdep_assert_held(m) ((void)(m))
#define container_of(ptr,type,member) ((type *)((char *)(ptr)-offsetof(type,member)))
#define timer_container_of(var,ptr,member) container_of(ptr,typeof(*(var)),member)
#define to_pci_dev(ptr) container_of(ptr,struct pci_dev,dev)
static int readers(void);
static void log_message(struct device *dev,const char *format,...)
{
    REQUIRE(dev&&format);
    if (!strncmp(format,"PCI liveness check:",19)) {
        REQUIRE(readers()>0);
        va_list args;va_start(args,format);
        liveness_generation=va_arg(args,unsigned long long);
        liveness_read=va_arg(args,int);liveness_result=va_arg(args,int);
        liveness_vendor=va_arg(args,unsigned int);liveness_ee=va_arg(args,unsigned int);
        liveness_pm=va_arg(args,unsigned int);liveness_blocked=va_arg(args,int);
        liveness_initializing=va_arg(args,int);va_end(args);liveness_logs++;
    }
}
#define dev_info log_message
#define dev_err log_message
#define dev_warn log_message
#define read_lock_bh(lock) do { REQUIRE(!pthread_rwlock_rdlock(lock));pm_depth++; } while(0)
#define read_unlock_bh(lock) do { pm_depth--;REQUIRE(!pthread_rwlock_unlock(lock)); } while(0)
#define write_lock_irq(lock) do { REQUIRE(!pthread_rwlock_wrlock(lock));pm_depth++; } while(0)
#define write_unlock_irq(lock) do { pm_depth--;REQUIRE(!pthread_rwlock_unlock(lock)); } while(0)
#define raw_spin_lock_irqsave(lock,f) spin_lock_irqsave(lock,f)
#define raw_spin_unlock_irqrestore(lock,f) spin_unlock_irqrestore(lock,f)
static bool test_bit(unsigned bit,const unsigned long *value) { return !!(READ_ONCE(*value)&(1UL<<bit)); }
static void set_bit(unsigned bit,unsigned long *value) { __atomic_fetch_or(value,1UL<<bit,__ATOMIC_ACQ_REL); }
static void clear_bit(unsigned bit,unsigned long *value) { __atomic_fetch_and(value,~(1UL<<bit),__ATOMIC_ACQ_REL); }
static bool test_and_set_bit(unsigned bit,unsigned long *value) { return !!(__atomic_fetch_or(value,1UL<<bit,__ATOMIC_ACQ_REL)&(1UL<<bit)); }
static bool test_and_clear_bit(unsigned bit,unsigned long *value) { return !!(__atomic_fetch_and(value,~(1UL<<bit),__ATOMIC_ACQ_REL)&(1UL<<bit)); }
static int readers(void)
{ REQUIRE(!pthread_mutex_lock(&r.operations.lock));int n=r.operations.readers;REQUIRE(!pthread_mutex_unlock(&r.operations.lock));return n; }
static void lease(void) { REQUIRE(!p.mhi_cntrl.recovery||readers()>0); }
static void hold(void)
{ entered=1;while(!atomic_load(&release_action))usleep(1000); }
static bool schedule_delayed_work(struct delayed_work *work,unsigned delay)
{ lease();REQUIRE(work==&p.poll_work&&delay==MHI_PCI_POLL_INTERVAL_MS&&!closed);enqueues++;pending=1;if(is("held-start")||is("held-rearm"))hold();return true; }
static bool cancel_delayed_work_sync(struct delayed_work *work)
{ REQUIRE(work==&p.poll_work&&!pm_depth);cancels++;while(worker_running)usleep(1000);pending=0;return true; }
static unsigned msecs_to_jiffies(unsigned ms) { return ms; }
static struct pci_dev *pci_physfn(struct pci_dev *dev) { lease();REQUIRE(dev==&endpoint);return dev; }
static int pci_read_config_word(const struct pci_dev *dev,int where,u16 *value)
{
    lease();REQUIRE(dev==&endpoint&&where==PCI_VENDOR_ID);reads++;
    if (strstr(mode,"read-error-unset"))return 0x86;
    *value=(is("alive-dead")||is("health-dead")||is("held-health"))?0:
        strstr(mode,"all-ones")?0xffff:0x17cb;
    return strstr(mode,"read-error")?0x86:0;
}
static void *pci_get_drvdata(struct pci_dev *dev)
{ if(!teardown_entry)lease();REQUIRE(dev==&endpoint);lookups++;return dev->data; }
static int read_reg(struct mhi_controller *c,void *address,u32 *value)
{ lease();REQUIRE(c==&p.mhi_cntrl&&address&&pm_depth);reads++;*value=0;return 0; }
void mhi_poll_event_rings(struct mhi_controller *c)
{ lease();REQUIRE(c==&p.mhi_cntrl&&pm_depth==1);polls++;if(is("held-worker"))hold(); }
enum mhi_ee_type mhi_get_exec_env(struct mhi_controller *c)
{ lease();REQUIRE(c==&p.mhi_cntrl);return MHI_EE_AMSS; }
void mhi_queue_mission_mode(struct mhi_controller *c)
{ lease();REQUIRE(c==&p.mhi_cntrl&&!pm_depth);missions++; }
static void pm_runtime_allow(struct device *d)
{ lease();REQUIRE(d==&endpoint.dev&&!pm_depth);pm_changes++;if(is("held-status"))hold(); }
static void pm_runtime_forbid(struct device *d) { pm_runtime_allow(d); }
static bool queue_work(void *queue,struct work_struct *work)
{ lease();REQUIRE(queue==system_long_wq&&work==&p.recovery_work);recovery_enqueues++;if(is("held-health"))hold();return true; }
static int mod_timer(struct timer_list *timer,unsigned long expiry)
{ lease();REQUIRE(timer==&p.health_check_timer&&expiry==jiffies+HEALTH_CHECK_PERIOD);if(timer_shutdown)return 0;timer_arms++;if(is("held-health-rearm"))hold();return 1; }
static void timer_shutdown_sync(struct timer_list *timer)
{ REQUIRE(timer==&p.health_check_timer&&!pm_depth&&!readers());timer_shutdown=1;while(health_running)usleep(1000); }
static int timer_delete_sync(struct timer_list *timer)
{ REQUIRE(timer==&p.health_check_timer&&!pm_depth&&!readers());timer_stopped=1;while(health_running)usleep(1000);return 1; }
static bool cancel_work_sync(struct work_struct *work)
{ REQUIRE(work==&p.recovery_work&&!pm_depth);if(p.mhi_cntrl.recovery)REQUIRE((quiescing?timer_stopped:timer_shutdown)&&cancels>0);return true; }
static struct work_struct *current_work(void) { return this_work; }
static bool in_interrupt(void) { return interrupt_context; }
static bool irqs_disabled(void) { return false; }
static void disable_irq(int irq) { REQUIRE(r.blocked&&(quiescing?readers()==1:r.detached&&!readers()&&timer_shutdown)&&cancels>0&&(irq==0||irq==1));irq_disables++; }
static void tasklet_kill(int *task) { REQUIRE(task==&event.task&&r.blocked&&(quiescing?readers()==1:r.detached&&!readers()));task_kills++; }
static void free_irq(int irq,void *data) { REQUIRE(r.detached&&!readers()&&((irq==0&&data==&p.mhi_cntrl)||(irq==1&&data==&event)));irq_frees++; }
static struct iommu_domain *iommu_get_domain_for_dev(struct device *dev) { REQUIRE(dev==&endpoint.dev);return &domain; }
static void complete_all(int *completion) { REQUIRE(completion); }
/* TEARDOWN_PEERS */
/* ACTUAL_FUNCTIONS */
static void *actor(void *unused)
{
    (void)unused;
    if(is("held-start"))mhi_pci_poll_start(&p);
    else if(is("held-status"))mhi_pci_status_cb(&p.mhi_cntrl,MHI_CB_EE_MISSION_MODE);
    else if(is("held-health")||is("held-health-rearm")){health_running=1;health_check(&p.health_check_timer);health_running=0;}
    else{worker_running=1;mhi_pci_poll_worker(&p.poll_work.work);worker_running=0;}
    return NULL;
}
static void *closer(void *unused)
{
    (void)unused;
    if(quiescing){
        struct mhi_recovery_quiescence proof;
        REQUIRE(!mhi_pci_recovery_quiesce(&p,&proof));
        REQUIRE(proof.submissions_blocked&&proof.mmio_drained&&proof.irqs_drained&&!r.detached);
        closed=1;return NULL;
    }
#ifdef HAVE_CLOSE
    REQUIRE(!mhi_pci_recovery_close(&p));
#else
    REQUIRE(!mhi_recovery_detach(&p.mhi_cntrl));
#endif
    closed=1;return NULL;
}
int main(int argc,char **argv)
{
    REQUIRE(argc==2);mode=argv[1];quiescing=!strncmp(mode,"quiesce-",8);p.info=&info;endpoint.data=&p;
    struct mhi_controller *c=&p.mhi_cntrl;c->recovery=&r;c->cntrl_dev=&endpoint.dev;
    c->regs=registers;c->bhi=registers+0x100;c->bhie=registers+0x4000;c->pm_state=MHI_PM_M0;c->ee=MHI_EE_AMSS;c->read_reg=read_reg;
    c->mhi_event=&event;c->irq=irqs;c->total_ev_rings=1;
    c->embedded_sbl=true;r.epoch.endpoint=&endpoint.dev;r.epoch.domain=&domain;
    r.epoch.generation=r.context_generation=r.epoch.source_generation=1;
    if (strstr(mode,"starting")){r.epoch.generation=r.context_generation=3;c->ee=MHI_EE_SBL;}
    if(quiescing)r.epoch.phase=MHI_RECOVERY_QUIESCING;
    REQUIRE(!init_srcu_struct(&r.operations));spin_lock_init(&r.lock);mutex_init(&r.irq_lock);spin_lock_init(&p.retained_mmio_lock);REQUIRE(!pthread_rwlock_init(&c->pm_lock,NULL));
    init_waitqueue_head(&c->state_event);
    set_bit(MHI_PCI_DEV_STARTED,&p.status);set_bit(MHI_PCI_DEV_POLL_ENABLED,&p.status);
    if(strstr(mode,"legacy"))c->recovery=NULL;
    if(strstr(mode,"private")){c->recovery=NULL;p.recovery_private=true;}
    if(strstr(mode,"blocked"))r.blocked=true;
    if(strstr(mode,"initializing"))r.initializing=true;
    if(strstr(mode,"detached"))REQUIRE(!mhi_recovery_detach(c));
    if(strstr(mode,"owned"))p.retained_owned=true;
    if(is("start-disabled"))info.poll_events=false;
    if(strstr(mode,"not-started"))clear_bit(MHI_PCI_DEV_STARTED,&p.status);
    if(is("worker-disabled"))clear_bit(MHI_PCI_DEV_POLL_ENABLED,&p.status);
    if(is("health-suspended"))set_bit(MHI_PCI_DEV_SUSPENDED,&p.status);
    if(is("worker-error"))c->pm_state=MHI_PM_SYS_ERR_DETECT;
    if(is("worker-mission"))c->ee=MHI_EE_SBL;
    if(is("status-no-data"))endpoint.data=NULL;
#ifdef HAVE_TEARDOWN
    if(!strncmp(mode,"remove",6)||!strncmp(mode,"shutdown",8)){
        c->mhi_ctxt=c;c->sfr=c;p.pci_state=&info;r.core_registered=true;
        if(is("remove-initializing")){c->mhi_ctxt=NULL;c->sfr=NULL;r.core_registered=false;}
        void *context=c->mhi_ctxt,*sfr=c->sfr;
        if(strstr(mode,"no-data"))endpoint.data=NULL;
        else if(c->recovery)r.irqs_registered=r.irqs_enabled=true;
        /* Driver-core owns the endpoint lock for this metadata lookup; the
         * close entry cannot hold a short operation which it must join.
         */
        teardown_entry=true;
        if(!strncmp(mode,"remove",6))mhi_pci_remove(&endpoint);else mhi_pci_shutdown(&endpoint);
        teardown_entry=false;
        if(is("shutdown"))REQUIRE(qualified_shutdown_calls==1);
        if(strstr(mode,"no-data"))REQUIRE(!r.detached&&!legacy_releases&&!power_changes&&!cancels);
        else if(p.recovery_private&&!c->recovery)REQUIRE(!legacy_releases&&!power_changes&&!r.detached&&!cancels&&c->mhi_ctxt==context&&c->sfr==sfr);
        else if(!c->recovery)REQUIRE(legacy_releases==4&&power_changes==(int)is("shutdown-legacy")&&!r.detached);
        else{
            REQUIRE(r.detached&&r.blocked&&p.retained_owned&&timer_shutdown);
            REQUIRE(c->mhi_ctxt==context&&c->sfr==sfr&&p.pci_state==&info);
            REQUIRE(r.core_registered==!is("remove-initializing")&&!legacy_releases&&!power_changes);
            REQUIRE(irq_disables==2&&irq_frees==2&&task_kills==1&&!r.epoch.dma_fenced);
            if(is("remove-duplicate")){teardown_entry=true;mhi_pci_remove(&endpoint);teardown_entry=false;REQUIRE(irq_disables==2&&irq_frees==2&&task_kills==1);}
        }
    }else
#endif
    if(quiescing||!strncmp(mode,"held-",5)){
        pthread_t run,close;
        if(is("held-start"))clear_bit(MHI_PCI_DEV_POLL_ENABLED,&p.status);
        REQUIRE(!pthread_create(&run,NULL,actor,NULL));
        for(int i=0;i<1000&&!atomic_load(&entered);i++)usleep(1000);
        REQUIRE(entered);
        REQUIRE(!pthread_create(&close,NULL,closer,NULL));
        for(int i=0;i<1000&&!(quiescing?READ_ONCE(r.blocked):READ_ONCE(r.detached));i++)usleep(1000);
        REQUIRE(quiescing?READ_ONCE(r.blocked):READ_ONCE(r.detached));
        usleep(20000);REQUIRE(!closed&&readers()==1);release_action=1;
        REQUIRE(!pthread_join(run,NULL)&&!pthread_join(close,NULL));
        int before=enqueues;mhi_pci_poll_start(&p);mhi_pci_poll_worker(&p.poll_work.work);mhi_pci_status_cb(c,MHI_CB_EE_MISSION_MODE);health_check(&p.health_check_timer);REQUIRE(enqueues==before);
    }else if(!strncmp(mode,"alive",5)){
        bool active=!strstr(mode,"blocked")&&!strstr(mode,"detached")&&!strstr(mode,"initializing");
        bool failed=is("alive-dead")||strstr(mode,"all-ones")||strstr(mode,"read-error");
        REQUIRE(mhi_pci_is_alive(c)==(active&&!failed));
        REQUIRE(reads==(int)active);
        if (c->recovery && !r.detached && (!active || failed)) {
            REQUIRE(liveness_logs==1 && liveness_generation==r.context_generation);
            REQUIRE(liveness_read==(int)active);
            REQUIRE(liveness_result==(!active?-ESHUTDOWN:strstr(mode,"read-error")?0x86:0));
            REQUIRE(liveness_vendor==(!active||is("alive-dead")||strstr(mode,"read-error-unset")?0:strstr(mode,"all-ones")?0xffff:0x17cb));
            REQUIRE(liveness_ee==(unsigned int)c->ee && liveness_pm==MHI_PM_M0);
            REQUIRE(liveness_blocked==(int)r.blocked && liveness_initializing==(int)r.initializing);
        } else REQUIRE(!liveness_logs);
    }else if(!strncmp(mode,"start",5)){
        clear_bit(MHI_PCI_DEV_POLL_ENABLED,&p.status);mhi_pci_poll_start(&p);
        bool active=!strstr(mode,"blocked")&&!strstr(mode,"detached")&&!strstr(mode,"owned")&&!strstr(mode,"disabled")&&!strstr(mode,"not-started")&&!strstr(mode,"initializing");
        REQUIRE(enqueues==(int)active);
        if(is("start-duplicate")){mhi_pci_poll_start(&p);REQUIRE(enqueues==1);}
    }else if(!strncmp(mode,"worker",6)){
        mhi_pci_poll_worker(&p.poll_work.work);
        bool active=!strstr(mode,"blocked")&&!strstr(mode,"detached")&&!strstr(mode,"owned")&&!strstr(mode,"disabled")&&!strstr(mode,"not-started")&&!strstr(mode,"initializing");
        REQUIRE(polls==(int)(active&&!is("worker-error"))&&enqueues==(int)active);
        REQUIRE(missions==(int)is("worker-mission"));
    }else if(!strncmp(mode,"status",6)){
        mhi_pci_status_cb(c,is("status-fatal")?MHI_CB_FATAL_ERROR:is("status-error")?MHI_CB_SYS_ERROR:is("status-ignored")?MHI_CB_LPM_ENTER:MHI_CB_EE_MISSION_MODE);
        REQUIRE(pm_changes==(int)(!strstr(mode,"blocked")&&!strstr(mode,"detached")&&!strstr(mode,"owned")&&!strstr(mode,"initializing")&&!is("status-no-data")&&!is("status-ignored")));
    }else if(!strncmp(mode,"health",6)){
        health_check(&p.health_check_timer);
        bool active=!strstr(mode,"blocked")&&!strstr(mode,"detached")&&!strstr(mode,"owned")&&!strstr(mode,"initializing")&&!is("health-suspended")&&!is("health-not-started");
        bool failed=is("health-dead")||strstr(mode,"all-ones")||strstr(mode,"read-error");
        REQUIRE(timer_arms==(int)(active&&!failed));
        REQUIRE(recovery_enqueues==(int)(active&&failed));
        REQUIRE(reads==(int)active);
        REQUIRE(liveness_logs==(int)(active&&failed&&c->recovery));
#ifdef HAVE_CLOSE
    }else if(!strncmp(mode,"close",5)){
        c->mhi_ctxt=c;c->sfr=c;r.irqs_registered=r.irqs_enabled=true;
        if(is("close-poll-context"))this_work=&p.poll_work.work;
        if(is("close-recovery-context"))this_work=&p.recovery_work;
        if(is("close-interrupt"))interrupt_context=true;
        int ret=mhi_pci_recovery_close(&p);
        if(this_work||interrupt_context)REQUIRE(ret<0&&!r.detached&&!timer_shutdown&&!cancels&&!irq_frees);
        else{
            REQUIRE(!ret&&r.detached&&r.blocked&&p.retained_owned&&timer_shutdown&&cancels==1);
            REQUIRE(irq_disables==2&&irq_frees==2&&task_kills==1&&!r.irqs_registered&&!r.irqs_enabled);
            REQUIRE(c->mhi_ctxt==c&&c->sfr==c&&!r.epoch.dma_fenced&&!r.retired_generation);
            if(is("close-duplicate")){REQUIRE(!mhi_pci_recovery_close(&p));REQUIRE(irq_frees==2&&irq_disables==2&&task_kills==1);}
        }
#endif
    }else REQUIRE(false);
    REQUIRE(!readers()&&!spin_depth&&!pm_depth);cleanup_srcu_struct(&r.operations);
    REQUIRE(!pthread_mutex_destroy(&r.lock)&&!pthread_mutex_destroy(&r.irq_lock.lock)&&!pthread_mutex_destroy(&p.retained_mmio_lock)&&!pthread_rwlock_destroy(&c->pm_lock));
    REQUIRE(!pthread_mutex_destroy(&c->state_event.lock)&&!pthread_cond_destroy(&c->state_event.changed));
    return 0;
}
