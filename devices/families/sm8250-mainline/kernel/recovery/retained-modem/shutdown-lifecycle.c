/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Jean Lucas <jean@4ray.co> */
#include <stdio.h>
#include <stdlib.h>
#include <stdbool.h>
#include <string.h>
#include <errno.h>
#include <stdint.h>
typedef uint32_t u32;
typedef uint64_t u64;
#define REQUIRE(v) do { if (!(v)) { fprintf(stderr,"FAILED:%d:%s\n",__LINE__,#v); exit(86); } } while(0)
#define EXPORT_SYMBOL_GPL(x)
#define dev_dbg(dev,...) ((void)(dev))
#define dev_err(dev,...) ((void)(dev))
#define write_lock_irq(p) ((void)(p))
#define write_unlock_irq(p) ((void)(p))
#define unlikely(v) (v)
#define WARN_ON(v) REQUIRE(!(v))
#define atomic_read(p) (*(p))
#define msecs_to_jiffies(v) (v)
#define wait_event_timeout(w,c,t) do { (void)(w); (void)(c); (void)(t); } while(0)
#define MHI_PM_FATAL_ERROR(v) (false)
#define MHI_PM_IN_FATAL_STATE(v) ((v)==MHI_PM_LD_ERR_FATAL_DETECT)
#define MHI_PM_FATAL_ERROR(v) (false)
#define MHI_IN_MISSION_MODE(v) ((v)==42)
#define MHI_IN_PBL(v) ((v)==MHI_EE_PBL)
#define MHICTRL 0
#define MHICTRL_RESET_MASK 1
#define MHISTATUS 4
#define MHISTATUS_READY_MASK 1
#define BHI_INTVEC 0
#define NR_OF_CMD_RINGS 1
#define MHI_EE_RDDM 4
#define MHI_EE_PBL 0
#define MHI_EE_DISABLE_TRANSITION 5
#define MHI_STATE_RESET 0
struct mutex { int depth; };
static void mutex_lock(struct mutex*m) { REQUIRE(m->depth++==0); }
static void mutex_unlock(struct mutex*m) { REQUIRE(--m->depth==0); }
struct device { int unused; };
struct mhi_device { struct device dev; };
struct mhi_ring { void *rp,*wp,*base; };
struct mhi_event { bool offload_ev; unsigned int irq; int task; struct mhi_ring ring; };
struct mhi_cmd { struct mhi_ring ring; };
struct mhi_cmd_ctxt { uint64_t rp,wp,rbase; };
struct mhi_event_ctxt { uint64_t rp,wp,rbase; };
struct mhi_ctxt { struct mhi_cmd_ctxt*cmd_ctxt; struct mhi_event_ctxt*er_ctxt; };
struct mhi_recovery_runtime { struct mutex irq_lock; bool irqs_enabled,blocked; };
enum mhi_pm_state { MHI_PM_DISABLE,MHI_PM_M0,MHI_PM_SHUTDOWN_PROCESS,MHI_PM_LD_ERR_FATAL_DETECT };
enum dev_st_transition { DEV_ST_TRANSITION_DISABLE_DESTROY_DEVICE,DEV_ST_TRANSITION_DISABLE };
struct mhi_controller { struct mhi_recovery_runtime*recovery; struct mhi_device*mhi_dev;
 struct mhi_event*mhi_event; unsigned int total_ev_rings; int*irq; struct mutex pm_mutex;
 enum mhi_pm_state pm_state; int pm_lock,ee,dev_state,state_event,st_worker;
 bool mission_mode_done; void*rddm_image,*regs,*bhi; uint32_t timeout_ms,ready_timeout_ms;
 int dev_wake,pending_pkts; struct mhi_cmd*mhi_cmd; struct mhi_ctxt*mhi_ctxt; };
static int depths[4],enabled,disabled,killed;
static int requested,retirement_waits,legacy_destroy;
static u64 generation=1;
static void mhi_recovery_request(struct mhi_controller*c) { c->recovery->blocked=true; requested++; }
static u64 mhi_recovery_context_generation(struct mhi_controller*c) { (void)c; return generation; }
static int mhi_recovery_request_generation(struct mhi_controller*c,u64 expected)
{REQUIRE(expected==generation);mhi_recovery_request(c);return 0;}
static void mhi_recovery_wait_for_retirement(struct mhi_controller*,u64);
static bool mhi_recovery_blocked(struct mhi_controller*c) { return c->recovery->blocked; }
static void enable_irq(int irq) { REQUIRE(depths[irq]>0); depths[irq]--; enabled++; }
static void disable_irq(int irq) { depths[irq]++; disabled++; }
static void tasklet_kill(int*t) { (void)t; killed++; }
static void wake_up_all(int*w) { (void)w; }
static void flush_work(int*w) { (void)w; }
static int mhi_get_exec_env(struct mhi_controller*c) { (void)c; return MHI_EE_PBL; }
static void mhi_set_mhi_state(struct mhi_controller*c,int state) { c->dev_state=state; }
static int mhi_poll_reg_field(struct mhi_controller*c,void*regs,int reg,int mask,int val,int delay,int timeout) { (void)c;(void)regs;(void)reg;(void)mask;(void)val;(void)delay;(void)timeout;return 0; }
static void mhi_write_reg(struct mhi_controller*c,void*base,int reg,int val) { (void)c;(void)base;(void)reg;(void)val; }
static enum mhi_pm_state mhi_tryset_pm_state(struct mhi_controller*c,enum mhi_pm_state s) { c->pm_state=s;return s; }
static void mhi_uevent_notify(struct mhi_controller*c,int ee) { (void)c;(void)ee; }
static int mhi_destroy_device(struct device*d,void*p) { (void)d;(void)p;legacy_destroy++;return 0; }
static int device_for_each_child(struct device*d,void*p,int(*fn)(struct device*,void*)) { (void)d;(void)p;(void)fn;return 0; }
static void mhi_queue_state_transition(struct mhi_controller*,enum dev_st_transition);
static int mhi_async_power_up(struct mhi_controller*);

/* ACTUAL_FUNCTIONS */

/* This synthetic independent owner stands in for the separately tested physical
 * fence/retirement chain; the shutdown and IRQ callers above are unmodified C.
 */
static void mhi_recovery_wait_for_retirement(struct mhi_controller*c,u64 old_generation) {
 REQUIRE(old_generation==generation && requested);
 REQUIRE(!c->pm_mutex.depth && !c->recovery->irq_lock.depth);
 REQUIRE(c->recovery->blocked);
 REQUIRE(!mhi_recovery_irq_quiesce(c));
 retirement_waits++;
}
static void mhi_queue_state_transition(struct mhi_controller*c,enum dev_st_transition state) {
 if (mhi_recovery_blocked(c)) return;
 mhi_pm_disable_transition(c,state==DEV_ST_TRANSITION_DISABLE_DESTROY_DEVICE);
}
static int mhi_async_power_up(struct mhi_controller*c) {
 int ret=mhi_recovery_irq_enable(c);
 if(!ret) c->pm_state=MHI_PM_M0;
 return ret;
}
int main(int argc,char**argv) {
 struct mhi_recovery_runtime r={0}; struct mhi_device dev={0};
 struct mhi_event events[3]={{.irq=1},{.irq=2},{.irq=3}};
 struct mhi_cmd command={0}; struct mhi_cmd_ctxt command_context={0};
 struct mhi_event_ctxt event_contexts[3]={0};
 struct mhi_ctxt context={&command_context,event_contexts}; int irqs[]={0,1,2,3};
 struct mhi_controller c={.recovery=&r,.mhi_dev=&dev,.mhi_event=events,.total_ev_rings=3,
  .irq=irqs,.mhi_cmd=&command,.mhi_ctxt=&context,.ee=MHI_EE_PBL};
 int cycles;
 REQUIRE(argc==3);
 if(!strcmp(argv[2],"shared")) for(int i=0;i<3;i++) events[i].irq=0;
 depths[0]++; for(int i=0;i<3;i++) depths[events[i].irq]++;
 cycles=!strcmp(argv[1],"repeated")?3:1;
 for(int cycle=0;cycle<cycles;cycle++) {
  if(!strcmp(argv[1],"worker-disable")) {
   REQUIRE(!mhi_async_power_up(&c));
   mhi_pm_disable_transition(&c,true);
   REQUIRE(requested && r.irqs_enabled);
   mhi_recovery_wait_for_retirement(&c,generation);
  } else if(!strcmp(argv[1],"power-down")) {
   REQUIRE(!mhi_async_power_up(&c));
   mhi_power_down(&c,true);
  } else {
   REQUIRE(!strcmp(argv[1],"startup-timeout") || !strcmp(argv[1],"repeated"));
   REQUIRE(mhi_sync_power_up(&c)==-ETIMEDOUT);
  }
  REQUIRE(retirement_waits==cycle+1 && requested==cycle+1);
  REQUIRE(legacy_destroy==0 && !r.irqs_enabled);
  REQUIRE(enabled==4*(cycle+1) && disabled==4*(cycle+1));
  /* The real runtime open_next is separately tested for complete retirement.
   * Only after that modeled handback can this peer admit another startup.
   */
  r.blocked=false; generation++;
 }
 REQUIRE(!mhi_recovery_irq_enable(&c));
 for(int i=0;i<4;i++) REQUIRE(depths[i]==0);
 printf("PASS: actual shutdown/IRQ owner %s %s\n",argv[1],argv[2]);
 return 0;
}
