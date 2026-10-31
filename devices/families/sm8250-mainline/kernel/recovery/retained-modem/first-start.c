/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Jean Lucas <jean@4ray.co> */
/* Frame/admission/claim code is real. Protocol/MMIO/pin leaves are explicit;
 * their producer/lifetime suites and native compilation remain separate proof.
 */
typedef uint16_t u16;
#define PCI_COMMAND 4
#define PCI_COMMAND_MASTER 4
#define HEALTH_CHECK_PERIOD 10
#define MHI_PCI_DEV_STARTED 0
/* ACTUAL_MHI_CONSTANTS */
#define raw_spin_lock_irqsave spin_lock_irqsave
#define raw_spin_unlock_irqrestore spin_unlock_irqrestore
#define set_bit(bit,p) (*(p) |= 1UL << (bit))
static unsigned long jiffies;
static struct mhi_pci_device *active_owner;
static unsigned config_reads, grants, prepares, startups, polls, irq_stops, notifications, joins, checks;
static bool master;
static void ownerrefs_live(void)
{
    REQUIRE(locks[0]&&locks[1]);
    if(locks[2])all_locked();else for(unsigned i=2;i<6;i++)REQUIRE(!locks[i]);
}
static struct work_struct *current_work(void)
{ return is("self-worker")?&active_owner->mhi_cntrl.st_worker:NULL; }
static void notify(struct mhi_controller *c,u64 generation)
{ REQUIRE(c==&active_owner->mhi_cntrl&&generation==1);notifications++; }
static int srcu_read_lock(struct srcu_struct *s) { REQUIRE(s->unused>=0);s->unused++;return 0; }
static void srcu_read_unlock(struct srcu_struct *s,int token)
{ REQUIRE(token==0&&s->unused>0);s->unused--; }
/* ACTUAL_OPERATION */
/* ACTUAL_REQUEST */
/* ACTUAL_CLAIM */
/* ACTUAL_MISSION */
static void synchronize_srcu(struct srcu_struct *s)
{
    all_locked();REQUIRE(s==&runtime.operations&&!s->unused&&runtime.blocked&&active_owner->retained_owned);joins++;
    if(is("late-request"))REQUIRE(!mhi_recovery_request_generation(&active_owner->mhi_cntrl,1));
}
static int mhi_pci_recovery_owner_check(struct mhi_pci_device *p)
{
    all_locked();REQUIRE(p==active_owner);checks++;
    if(is("late-context"))p->mhi_cntrl.mhi_ctxt=&prepares;
    if(is("late-powerup"))runtime.power_up_generation=1;
    if(is("late-core-loss"))runtime.core_registered=false;
    return is("owner-refuses")?-EXDEV:0;
}
static int pci_read_config_word(struct pci_dev *p,int reg,u16 *value)
{
    all_locked();REQUIRE(p==&endpoint&&reg==PCI_COMMAND);config_reads++;
    *value=master?PCI_COMMAND_MASTER:0;
    if(is("config-read-fails")||(is("master-readback-fails")&&grants))return -EIO;
    if(is("config-all-ones")||(is("master-readback-ones")&&grants))*value=(u16)~0;
    return 0;
}
static int mhi_pci_recovery_fresh_pbl(struct mhi_pci_device *p)
{ all_locked();REQUIRE(p==active_owner&&!master&&!prepares&&runtime.blocked&&p->retained_owned&&joins==1);return is("pbl-refuses")?-EPROTO:0; }
static int mhi_prepare_for_power_up(struct mhi_controller *c)
{
    all_locked();REQUIRE(c==&active_owner->mhi_cntrl&&!master&&!runtime.blocked&&!active_owner->retained_owned);
    REQUIRE(runtime.context_generation==1&&runtime.epoch.phase==MHI_RECOVERY_BOOTING&&runtime.operations.unused>0);
    prepares++;if(is("prepare-fails"))return -ENOMEM;c->mhi_ctxt=&prepares;return 0;
}
static void pci_set_master(struct pci_dev *p)
{
    all_locked();REQUIRE(p==&endpoint&&prepares==1&&!master&&active_owner->mhi_cntrl.mhi_ctxt);
    REQUIRE(runtime.context_generation==1&&runtime.epoch.phase==MHI_RECOVERY_BOOTING&&runtime.operations.unused>0);
    REQUIRE(active_owner->recovery_start_generation==1&&active_owner->recovery_start_attempted);
    grants++;if(!is("master-grant-ignored"))master=true;
}
static int mhi_async_power_up(struct mhi_controller *c)
{
    ownerrefs_live();for(unsigned i=2;i<6;i++)REQUIRE(!locks[i]);
    REQUIRE(c==&active_owner->mhi_cntrl&&master&&c->mhi_ctxt&&runtime.operations.unused>0);
    REQUIRE(!endpoint.dev.power.disable_depth&&!host.power.disable_depth&&root.dev.power.disable_depth==2);
    REQUIRE(!mhi_recovery_power_up_begin(c,1));startups++;
    if(is("async-fails")||is("repeat-failed"))return -EIO;
    runtime.irqs_enabled=true;
    if(is("early-failure"))REQUIRE(!mhi_recovery_request_generation(c,1));
    if(is("early-ready")){c->ee=MHI_EE_AMSS;c->pm_state=MHI_PM_M0;c->mission_mode_done=true;REQUIRE(!mhi_recovery_mission_ready(c,1));}
    return 0;
}
int mhi_recovery_irq_quiesce(struct mhi_controller *c)
{ REQUIRE(c==&active_owner->mhi_cntrl&&runtime.blocked);runtime.irqs_enabled=false;irq_stops++;return 0; }
static void mod_timer(struct timer_list *t,unsigned long expires)
{ REQUIRE(t==&active_owner->health_check_timer&&expires==jiffies+HEALTH_CHECK_PERIOD&&runtime.operations.unused>0); }
static void mhi_pci_poll_start(struct mhi_pci_device *p)
{ REQUIRE(p==active_owner&&!p->retained_owned&&!runtime.blocked&&runtime.operations.unused>0);polls++; }
/* ACTUAL_START_FAILURE */
/* ACTUAL_LAUNCH */
/* ACTUAL_FIRST_START */
int main(int argc,char **argv)
{
    struct mhi_device md={.dev.registered=true};
    struct mhi_pci_device p={.mhi_cntrl={.cntrl_dev=&endpoint.dev,.mhi_dev=&md,.embedded_sbl=true,.recovery=&runtime},
        .info=&mhi_embedded_sdx55_info,.pci_state=&endpoint,.recovery_start_result=-ENODATA};
    REQUIRE(argc==2);mode=argv[1];active_owner=&p;endpoint.dev.driver=&mhi_pci_driver.driver;endpoint.dev.data=&p;
    REQUIRE(!mhi_recovery_init(&runtime.epoch,&endpoint.dev,&domain));runtime.context_generation=1;
    runtime.core_registered=runtime.irqs_registered=true;runtime.request=notify;
    u64 generation=1;
    if(is("disabled"))p.mhi_cntrl.recovery=NULL;
    if(is("stale-generation"))generation=2;
    if(is("unavailable"))runtime.epoch.phase=MHI_RECOVERY_UNAVAILABLE;
    if(is("wrong-phase"))runtime.epoch.phase=MHI_RECOVERY_TRANSPORT_READY;
    if(is("initializing"))runtime.initializing=true;
    if(is("detached"))runtime.detached=true;
    if(is("not-registered"))runtime.core_registered=false;
    if(is("irqs-missing"))runtime.irqs_registered=false;
    if(is("irqs-on"))runtime.irqs_enabled=true;
    if(is("old-context"))p.mhi_cntrl.mhi_ctxt=&prepares;
    if(is("old-sfr"))p.mhi_cntrl.sfr=&prepares;
    if(is("old-bhi"))runtime.bhi.image=(void *)&prepares;
    if(is("effect-consumed"))runtime.epoch.effect_consumed=true;
    if(is("powerup-consumed"))runtime.power_up_generation=1;
    if(is("blocked"))runtime.blocked=true;
    if(is("requested"))runtime.requested=true;
    if(is("prior-pm-disable"))endpoint.dev.power.disable_depth=1;
    if(is("master-already-on"))master=true;
    int ret=mhi_pci_recovery_first_start(&p,generation);
    bool good=is("success")||is("repeat-completed")||is("early-ready");
    bool consumed=is("master-already-on")||is("config-read-fails")||is("config-all-ones")||is("pbl-refuses")||
        is("late-request")||is("prepare-fails")||is("master-grant-ignored")||is("master-readback-fails")||
        is("master-readback-ones")||is("async-fails")||is("repeat-failed")||is("early-failure");
    if(good){
        REQUIRE(!ret&&joins==1&&checks==1&&prepares==1&&grants==1&&startups==1&&polls==1);
        REQUIRE(p.recovery_start_generation==1&&p.recovery_start_result==0&&p.recovery_start_attempted);
        REQUIRE(runtime.power_up_generation==1&&!runtime.blocked&&!p.retained_owned);baseline();
        if(is("repeat-completed")){REQUIRE(!mhi_pci_recovery_first_start(&p,1));REQUIRE(prepares==1&&grants==1&&startups==1&&pm_gets==3);}
    }else if(consumed){
        REQUIRE(ret<0&&p.recovery_start_generation==1&&p.recovery_start_result==ret&&runtime.blocked&&p.retained_owned);
        REQUIRE(runtime.epoch.phase==MHI_RECOVERY_START_FAILED&&p.recovery_pm_held==3&&!polls&&!pm_puts&&!dev_puts);
        if(is("master-already-on")||is("config-read-fails")||is("config-all-ones")||is("pbl-refuses")||is("late-request"))
            REQUIRE(!prepares&&!grants&&!startups);
        if(is("prepare-fails"))REQUIRE(prepares==1&&!grants&&!startups&&!p.mhi_cntrl.mhi_ctxt);
        if(is("master-grant-ignored")||is("master-readback-fails")||is("master-readback-ones"))
            REQUIRE(prepares==1&&grants==1&&!startups);
        if(is("repeat-failed")){injecting=false;REQUIRE(mhi_pci_recovery_first_start(&p,1)==ret);REQUIRE(grants==1&&prepares==1&&startups==1&&pm_gets==3);}
    }else{
        REQUIRE(ret<0&&!p.recovery_start_generation&&!grants&&!prepares&&!startups&&!p.recovery_pm_held);
        if(is("prior-pm-disable"))endpoint.dev.power.disable_depth=0;
        baseline();
    }
    for(unsigned i=0;i<6;i++)REQUIRE(!locks[i]);
    REQUIRE(!spin_owner&&!runtime.operations.unused);
    return 0;
}
