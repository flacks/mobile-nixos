/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Jean Lucas <jean@4ray.co> */
/* PM leaf semantics are composed with real callback bodies and real closure. */
#define timer_delete kernel_timer_delete
struct pci_bus { int unused; };
struct pci_host_bridge { struct device dev; };
/* PRIMARY_PM_APIS */
#define PCI_D0 0
#define PM_SUSPEND_TO_IDLE 1
#define mhi_embedded_sdx55_info info
static int pm_suspend_target_state;
static struct pci_host_bridge host_bridge;
static struct device host;
static struct mhi_device mhi_device;
static bool fast_property, present=true, held_effect;
static int mhi_error, enable_error, save_error, runtime_error, callback_result;
static atomic_int effects, noresume_gets, noidle_puts, ordinary_gets, ordinary_puts;
static atomic_int usage, disabled, masters, wakes, saves, powerdowns;
static const char *condition;
static bool state(const char *s) { return !strcmp(condition,s); }
static void effect(void)
{
    lease();REQUIRE(!closed&&!spin_depth);effects++;
    if(state("held")&&!held_effect){held_effect=true;hold();}
}
static void *dev_get_drvdata(const struct device *dev)
{ REQUIRE(dev==&endpoint.dev);return endpoint.data; }
static bool of_machine_is_compatible(const char *value)
{ REQUIRE(!strcmp(value,"oneplus,instantnoodle"));return true; }
static bool device_property_read_bool(struct device *dev,const char *key)
{ lease();REQUIRE(dev==&host&&!strcmp(key,"oneplus,modem-fast-link-on"));return fast_property; }
struct pci_host_bridge *pci_find_host_bridge(struct pci_bus *bus)
{ lease();return &host_bridge; }
bool device_may_wakeup(struct device *dev)
{ lease();REQUIRE(dev==&mhi_device.dev);return true; }
void pm_wakeup_hard_event(struct device *dev)
{ REQUIRE(dev==&mhi_device.dev);effect();wakes++; }
int pm_runtime_get(struct device *dev)
{ REQUIRE(dev==&endpoint.dev);effect();ordinary_gets++;usage++;return runtime_error; }
void pm_runtime_put(struct device *dev)
{ REQUIRE(dev==&endpoint.dev&&usage>0);effect();ordinary_puts++;usage--; }
void pm_runtime_get_noresume(struct device *dev)
{ REQUIRE(dev==&endpoint.dev);noresume_gets++;usage++; }
void pm_runtime_put_noidle(struct device *dev)
{ REQUIRE(dev==&endpoint.dev&&usage>0);noidle_puts++;usage--; }
void pm_runtime_mark_last_busy(struct device *dev)
{ REQUIRE(dev==&endpoint.dev);effect(); }
void pm_runtime_disable(struct device *dev)
{ REQUIRE(dev==&endpoint.dev);effect();disabled++; }
void pm_runtime_enable(struct device *dev)
{ REQUIRE(dev==&endpoint.dev&&disabled>0);disabled--; }
int pci_enable_device(struct pci_dev *dev)
{ REQUIRE(dev==&endpoint);effect();return enable_error; }
void pci_disable_device(struct pci_dev *dev) { REQUIRE(dev==&endpoint);effect(); }
void pci_set_master(struct pci_dev *dev) { REQUIRE(dev==&endpoint);effect();masters++; }
bool pci_device_is_present(struct pci_dev *dev) { REQUIRE(dev==&endpoint);effect();return present; }
int pci_wake_from_d3(struct pci_dev *dev,bool enable)
{ REQUIRE(dev==&endpoint);effect();return 0; }
int pci_save_state(struct pci_dev *dev) { REQUIRE(dev==&endpoint);effect();saves++;return save_error; }
static int timer_delete(struct timer_list *timer)
{ REQUIRE(timer==&p.health_check_timer);effect();return 1; }
static bool flush_work(struct work_struct *work)
{ REQUIRE(work==&p.recovery_work);effect();return false; }
int mhi_pm_suspend(struct mhi_controller *c) { REQUIRE(c==&p.mhi_cntrl);effect();return mhi_error; }
int mhi_pm_resume(struct mhi_controller *c) { REQUIRE(c==&p.mhi_cntrl);effect();return mhi_error; }
int mhi_pm_fast_suspend(struct mhi_controller *c,struct mhi_fast_suspend_state *s)
{ REQUIRE(c==&p.mhi_cntrl&&s==&p.fast_state);effect();s->active=!mhi_error;return mhi_error; }
int mhi_pm_fast_resume(struct mhi_controller *c,struct mhi_fast_suspend_state *s)
{ REQUIRE(c==&p.mhi_cntrl&&s==&p.fast_state);effect();s->active=false;return mhi_error; }
void mhi_power_down(struct mhi_controller *c,bool graceful)
{ REQUIRE(c==&p.mhi_cntrl&&graceful);effect();powerdowns++; }
void mhi_unprepare_after_power_down(struct mhi_controller *c)
{ REQUIRE(c==&p.mhi_cntrl);effect();powerdowns++; }
/* ACTUAL_PM_FUNCTIONS */
static int invoke(void)
{
    int ret;
    pm_callback=true;
    if(is("runtime-suspend"))ret=mhi_pci_runtime_suspend(&endpoint.dev);
    else if(is("runtime-resume"))ret=mhi_pci_runtime_resume(&endpoint.dev);
    else if(is("system-suspend")||is("fast-suspend"))ret=mhi_pci_suspend(&endpoint.dev);
    else if(is("system-resume")||is("fast-resume"))ret=mhi_pci_resume(&endpoint.dev);
    else if(is("freeze"))ret=mhi_pci_freeze(&endpoint.dev);
    else if(is("restore"))ret=mhi_pci_restore(&endpoint.dev);
    else if(is("pair")){
        ret=mhi_pci_runtime_get(&p.mhi_cntrl);
        if(state("close-before-put")){
            pm_callback=false;REQUIRE(!mhi_pci_recovery_close(&p));pm_callback=true;
        }
        mhi_pci_runtime_put(&p.mhi_cntrl);
    }else if(is("put")){mhi_pci_runtime_put(&p.mhi_cntrl);ret=0;}
    else{REQUIRE(false);ret=-1;}
    pm_callback=false;return ret;
}
static void *pm_actor(void *unused)
{ callback_result=invoke();return unused; }
static void setup_pm(void)
{
    struct mhi_controller *c=&p.mhi_cntrl;
    p.info=&info;endpoint.data=&p;host_bridge.dev.parent=&host;
    c->cntrl_dev=&endpoint.dev;c->recovery=&r;c->mhi_dev=&mhi_device;
    c->regs=registers;c->irq=irqs;c->mhi_event=&event;c->total_ev_rings=1;
    c->ee=MHI_EE_AMSS;c->pm_state=MHI_PM_M0;c->mission_mode_done=true;
    r.epoch.endpoint=&endpoint.dev;r.epoch.domain=&domain;
    r.epoch.generation=r.context_generation=1;r.core_registered=true;
    r.power_up_generation=1;c->mhi_ctxt=c;
    r.epoch.phase=MHI_RECOVERY_TRANSPORT_READY;
    r.irqs_registered=r.irqs_enabled=true;
    REQUIRE(!init_srcu_struct(&r.operations));spin_lock_init(&r.lock);mutex_init(&r.irq_lock);spin_lock_init(&p.retained_mmio_lock);
    REQUIRE(!pthread_rwlock_init(&c->pm_lock,NULL));init_waitqueue_head(&c->state_event);
    set_bit(MHI_PCI_DEV_STARTED,&p.status);set_bit(MHI_PCI_DEV_POLL_ENABLED,&p.status);
    if(strstr(mode,"resume")){set_bit(MHI_PCI_DEV_SUSPENDED,&p.status);disabled=1;}
    if(strstr(mode,"fast-")){fast_property=true;pm_suspend_target_state=PM_SUSPEND_TO_IDLE;p.fast_state.active=strstr(mode,"resume")!=NULL;}
    if(state("already")){
        if(strstr(mode,"suspend"))set_bit(MHI_PCI_DEV_SUSPENDED,&p.status);
        else clear_bit(MHI_PCI_DEV_SUSPENDED,&p.status);
    }
    if(state("legacy"))c->recovery=NULL;
    if(state("blocked")&&!strstr(mode,"cycle"))r.blocked=true;
    if(state("initializing"))r.initializing=true;
    if(state("detached")&&!strstr(mode,"cycle"))REQUIRE(!mhi_recovery_detach(c));
    if(state("owned"))p.retained_owned=true;
    if(state("no-data"))endpoint.data=NULL;
    if(state("error"))mhi_error=-EIO;
    if(state("enable-error"))enable_error=-EIO;
    if(state("save-error"))save_error=-EIO;
    if(state("absent"))present=false;
    if(state("get-error"))runtime_error=-EIO;
    if(state("fast"))c->dev_state=MHI_STATE_M3_FAST;
    if(state("pre-start")){r.power_up_generation=0;c->mhi_ctxt=NULL;}
    if(state("prepared-not-started"))r.power_up_generation=0;
    if(state("stale-start"))r.power_up_generation=2;
    if(state("loading-boot")||state("loading-restart")){
        r.epoch.phase=state("loading-boot")?MHI_RECOVERY_BOOTING:MHI_RECOVERY_STARTING;
        c->mission_mode_done=false;c->ee=MHI_EE_SBL;
        if(state("loading-restart")){
            r.epoch.generation=r.context_generation=r.power_up_generation=2;
            r.epoch.source_generation=1;r.retired_generation=1;
            r.epoch.old_retired=r.epoch.retirement_verified=r.epoch.effect_consumed=true;
        }
    }
    if(state("phase-unavailable"))r.epoch.phase=MHI_RECOVERY_UNAVAILABLE;
    if(state("stale-epoch"))r.epoch.generation=2;
    if(is("put"))usage=1;
    if(c->recovery&&strstr(mode,"resume")&&strncmp(mode,"runtime",7))
        set_bit(MHI_PCI_DEV_SYSTEM_PM_DISABLED,&p.status);
}
int main(int argc,char **argv)
{
    REQUIRE(argc==3);mode=argv[1];condition=argv[2];setup_pm();
    if(strstr(mode,"cycle")){
        /* State transitions happen between the paired system callbacks. */
        pm_callback=true;REQUIRE(!mhi_pci_suspend(&endpoint.dev)&&disabled==1);
        if(state("duplicate-suspend"))REQUIRE(mhi_pci_suspend(&endpoint.dev)<0&&disabled==1);
        if(state("blocked"))mhi_recovery_block(&p.mhi_cntrl);
        if(state("detached"))REQUIRE(!mhi_recovery_detach(&p.mhi_cntrl));
        int ret=mhi_pci_resume(&endpoint.dev);
        REQUIRE(disabled==0&&(!ret||state("blocked")||state("detached")));
        if(state("duplicate-resume"))REQUIRE(!mhi_pci_resume(&endpoint.dev)&&disabled==0);
        pm_callback=false;REQUIRE(!readers());cleanup_srcu_struct(&r.operations);return 0;
    }
    bool accounting=is("pair")||is("put");
    bool refused=state("blocked")||state("initializing")||state("detached")||state("owned")||state("no-data")||state("pre-start")||state("prepared-not-started")||state("stale-start");
    if((is("runtime-suspend")||is("system-suspend")||is("fast-suspend"))&&
       (state("loading-boot")||state("loading-restart")||state("phase-unavailable")||state("stale-epoch")))refused=true;
    if(state("held")){
        pthread_t actor_thread,close_thread;
        REQUIRE(!pthread_create(&actor_thread,NULL,pm_actor,NULL));
        for(int i=0;i<1000&&!entered;i++)usleep(1000);
        REQUIRE(entered);
        REQUIRE(!pthread_create(&close_thread,NULL,closer,NULL));
        for(int i=0;i<1000&&!READ_ONCE(r.detached);i++)usleep(1000);
        REQUIRE(READ_ONCE(r.detached));usleep(20000);REQUIRE(!closed&&readers()>0);
        release_action=1;REQUIRE(!pthread_join(actor_thread,NULL)&&!pthread_join(close_thread,NULL));
        REQUIRE(closed&&r.blocked&&r.detached&&p.retained_owned);
        if(accounting)REQUIRE(usage==0);
    }else{
        int ret=invoke();
        if(accounting){
            REQUIRE(usage==0);
            if(refused)REQUIRE(!effects&&!ordinary_gets&&!ordinary_puts&&noidle_puts==1);
            else if(state("close-before-put"))REQUIRE(ordinary_gets==1&&!ordinary_puts&&noidle_puts==1&&r.detached);
            else REQUIRE(ordinary_puts==1);
            if(is("pair")&&!refused)REQUIRE(ret==(state("get-error")?-EIO:0));
        }else if(refused){REQUIRE(ret<0&&!effects&&!masters&&!saves&&!powerdowns&&!recovery_enqueues&&!timer_arms);}
        else if(p.mhi_cntrl.recovery&&(is("freeze")||is("restore")))REQUIRE(ret==-EOPNOTSUPP&&!effects&&!powerdowns&&!recovery_enqueues);
        else if(state("error")&&(is("runtime-suspend")||is("fast-suspend")))REQUIRE(ret<0&&!disabled);
        else{
            REQUIRE(!ret||state("save-error"));
            if(strstr(mode,"resume")&&!state("already"))REQUIRE(disabled==(!strncmp(mode,"runtime",7)?1:0));
            if(state("legacy")&&is("freeze"))REQUIRE(powerdowns==2);
        }
    }
    REQUIRE(!readers()&&!spin_depth&&!pm_depth);
    cleanup_srcu_struct(&r.operations);return 0;
}
