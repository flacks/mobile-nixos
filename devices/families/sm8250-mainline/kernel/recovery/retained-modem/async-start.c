/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Jean Lucas <jean@4ray.co> */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#define REQUIRE(v) do { if (!(v)) { fprintf(stderr,"failed:%d:%s\n",__LINE__,#v); exit(86); } } while(0)
typedef uint64_t u64;
typedef uint32_t u32;
typedef int spinlock_t;
typedef int wait_queue_head_t;
struct mutex { bool held; };
struct srcu_struct { int unused; };
struct device { int unused; };
struct iommu_domain { int unused; };
struct mhi_controller;
struct mhi_device;
#define READ_ONCE(v) (v)
#define WRITE_ONCE(v,x) ((v)=(x))
#define __iomem
#define dev_info(dev,...) do { (void)(dev); if(false) fprintf(stderr,__VA_ARGS__); } while(0)
#define dev_dbg(dev,...) do { (void)(dev); if(false) fprintf(stderr,__VA_ARGS__); } while(0)
#define dev_err(dev,...) do { (void)(dev); if(false) fprintf(stderr,__VA_ARGS__); } while(0)
/* ACTUAL_CONSTANTS */
/* ACTUAL_STATE */
/* ACTUAL_POLICY_HEADER */
/* ACTUAL_RUNTIME_HEADER */
#define BHI_INTVEC 1
#define MHICTRL 4
#define MHICTRL_RESET_MASK 2
#define TO_MHI_EXEC_STR(ee) "fixture"
/* ACTUAL_QUEUE_API */
struct mhi_event { bool offload_ev; int irq; };
struct mhi_device { struct device dev; };
struct mhi_controller {
    struct mhi_recovery_runtime *recovery;
    struct mhi_device *mhi_dev;
    struct mhi_event *mhi_event;
    struct mutex pm_mutex;
    int pm_lock;
    u32 pm_state,db_access;
    enum mhi_ee_type ee;
    bool embedded_sbl,diagnostic_probe_hold,mission_mode_done;
    int total_ev_rings,*irq;
    unsigned timeout_ms;
    void *regs,*bhi,*mhi_ctxt;
    void (*wake_get)(struct mhi_controller *,bool);
    void (*wake_put)(struct mhi_controller *,bool);
    void (*wake_toggle)(struct mhi_controller *);
};
static const char *mode;
static unsigned writes,resets,polls,irq_calls,queues,notices,mutex_calls;
static bool is(const char *name) { return !strcmp(mode,name); }
static void *spin_owner;
#define spin_lock_irqsave(p,f) do { (f)=0; REQUIRE(!spin_owner); spin_owner=(p); } while(0)
#define spin_unlock_irqrestore(p,f) do { (void)(f); REQUIRE(spin_owner==(p)); spin_owner=NULL; } while(0)
static bool pm_locked;
#define write_lock_irq(p) do { REQUIRE((p) && !pm_locked); pm_locked=true; } while(0)
#define write_unlock_irq(p) do { REQUIRE((p) && pm_locked); pm_locked=false; } while(0)
static void mutex_lock(struct mutex *m) { REQUIRE(!m->held); m->held=true; mutex_calls++; }
static struct mhi_recovery_runtime runtime;
static void mutex_unlock(struct mutex *m)
{ REQUIRE(m->held);m->held=false; if(is("late-notification")) runtime.context_generation++; }
static void notify(struct mhi_controller *c,u64 generation)
{ REQUIRE(!c->pm_mutex.held && !spin_owner && generation==runtime.context_generation);notices++; }
/* Single-thread SRCU peer; runtime-lifetime.c covers concurrent closure. */
static int srcu_read_lock(struct srcu_struct *s)
{ REQUIRE(s->unused >= 0); s->unused++; return 0; }
static void srcu_read_unlock(struct srcu_struct *s, int token)
{ REQUIRE(token == 0 && s->unused > 0); s->unused--; }
/* ACTUAL_OPERATION */
/* ACTUAL_RUNTIME */
static void mhi_assert_dev_wake(struct mhi_controller *c,bool force) { (void)c;(void)force; }
static void mhi_deassert_dev_wake(struct mhi_controller *c,bool force) { (void)c;(void)force; }
static void mhi_toggle_dev_wake_nop(struct mhi_controller *c) { (void)c; }
static void mhi_toggle_dev_wake(struct mhi_controller *c) { (void)c; }
static void mhi_write_reg(struct mhi_controller *c,void *base,u32 offset,u32 value)
{ REQUIRE(c->pm_mutex.held && (pm_locked || resets==1) && base==c->bhi && offset==BHI_INTVEC && !value);if(c->recovery)REQUIRE(runtime.power_up_generation==runtime.context_generation);writes++; }
static enum mhi_ee_type mhi_get_exec_env(struct mhi_controller *c)
{ REQUIRE(c->pm_mutex.held && pm_locked);return is("bad-ee")?MHI_EE_MAX:(is("sbl")?MHI_EE_SBL:MHI_EE_PBL); }
static enum mhi_state mhi_get_mhi_state(struct mhi_controller *c)
{ REQUIRE(c->pm_mutex.held && !pm_locked);return is("bad-state")?MHI_STATE_MAX:((is("sys-error")||is("legacy-sys-error"))?MHI_STATE_SYS_ERR:MHI_STATE_RESET); }
static const char *mhi_state_str(enum mhi_state state) { (void)state;return "fixture"; }
static void mhi_set_mhi_state(struct mhi_controller *c,enum mhi_state state)
{ REQUIRE(c && state==MHI_STATE_RESET);resets++; }
static int mhi_poll_reg_field(struct mhi_controller *c,void *base,u32 offset,u32 mask,u32 value,u32 interval,unsigned timeout)
{ REQUIRE(c && base==c->regs && offset==MHICTRL && mask==MHICTRL_RESET_MASK && !value && interval==25000 && timeout==10);polls++;return 0; }
int mhi_recovery_irq_enable(struct mhi_controller *c)
{
    REQUIRE(c->pm_mutex.held && !pm_locked && runtime.power_up_generation==runtime.context_generation);
    REQUIRE(!runtime.irqs_enabled);irq_calls++;
    if(is("irq-fails"))return -EIO;
    runtime.irqs_enabled=true;return 0;
}
static void enable_irq(int irq) { REQUIRE(irq==7 || irq==8);irq_calls++; }
int mhi_queue_state_transition(struct mhi_controller *c,enum dev_st_transition next)
{
    REQUIRE(c->pm_mutex.held && !pm_locked && next==(is("sbl")?DEV_ST_TRANSITION_READY:DEV_ST_TRANSITION_PBL));queues++;
    return is("queue-fails")||is("legacy-queue-fails")||is("repeat-failed")||is("late-notification")?-ENOMEM:0;
}
/* ACTUAL_ASYNC */
int main(int argc,char **argv)
{
    REQUIRE(argc==2);mode=argv[1];
    int irq[]={7,8};struct mhi_event event={.irq=1};struct mhi_device md;
    struct mhi_controller c={.recovery=&runtime,.mhi_dev=&md,.mhi_event=&event,.pm_state=MHI_PM_M0,
        .embedded_sbl=true,.total_ev_rings=1,.irq=irq,.timeout_ms=10,.mhi_ctxt=&event,.regs=&c,.bhi=&md};
    runtime.request=notify;runtime.context_generation=runtime.epoch.generation=1;runtime.epoch.phase=MHI_RECOVERY_BOOTING;
    bool legacy=!strncmp(mode,"legacy",6);if(legacy)c.recovery=NULL;
    if(is("next-generation")) {
        runtime.context_generation=runtime.epoch.generation=2;runtime.epoch.phase=MHI_RECOVERY_STARTING;
        runtime.epoch.source_generation=runtime.retired_generation=runtime.joined_generation=1;
        runtime.epoch.old_retired=runtime.epoch.retirement_verified=runtime.epoch.effect_consumed=true;
    }
    if(is("stale-claim"))runtime.epoch.generation=2;
    if(is("blocked"))runtime.blocked=true;
    if(is("wrong-phase"))runtime.epoch.phase=MHI_RECOVERY_OLD_RETIRED;
    if(is("no-context"))c.mhi_ctxt=NULL;
    if(is("old-bhi"))runtime.bhi.image=(void *)&c;
    if(is("irqs-on"))runtime.irqs_enabled=true;
    if(is("missing-retirement"))runtime.epoch.phase=MHI_RECOVERY_STARTING;
    if(is("diagnostic"))c.diagnostic_probe_hold=true;
    int ret=mhi_async_power_up(&c);
    bool preflight=is("stale-claim")||is("blocked")||is("wrong-phase")||is("no-context")||
        is("old-bhi")||is("irqs-on")||is("missing-retirement")||is("diagnostic");
    bool fail=is("bad-ee")||is("bad-state")||is("sys-error")||is("irq-fails")||is("queue-fails")||is("repeat-failed")||is("late-notification");
    if(preflight)REQUIRE(ret<0 && !writes && !resets && !queues && !notices && !mutex_calls && !runtime.power_up_generation && c.pm_state==MHI_PM_M0);
    else if(fail) {
        REQUIRE(ret<0 && !resets && runtime.power_up_generation==1 && c.pm_state==MHI_PM_DISABLE);
        if(is("late-notification"))REQUIRE(!notices && !runtime.blocked);
        else REQUIRE(notices==1 && runtime.blocked && runtime.requested);
        if(is("repeat-failed")) {
            unsigned before=writes;REQUIRE(mhi_async_power_up(&c)<0 && writes==before && queues==1 && notices==1);
        }
    } else {
        REQUIRE(!ret && queues==1 && c.pm_state==MHI_PM_POR && !notices);
        if(legacy)REQUIRE(!runtime.power_up_generation && irq_calls==2);
        else REQUIRE(runtime.power_up_generation==runtime.context_generation && irq_calls==1);
        REQUIRE(resets==is("legacy-sys-error"));
        if(is("duplicate")) {
            c.pm_state=MHI_PM_M0;c.mission_mode_done=true;
            unsigned before=writes;REQUIRE(mhi_async_power_up(&c)==-EALREADY);
            REQUIRE(writes==before && queues==1 && irq_calls==1 && c.pm_state==MHI_PM_M0 && c.mission_mode_done && !notices);
        }
    }
    REQUIRE(!spin_owner && !pm_locked && !c.pm_mutex.held);
    printf("PASS: actual async startup %s\n",mode);return 0;
}
