/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Jean Lucas <jean@4ray.co> */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#define REQUIRE(v) do { if (!(v)) { fprintf(stderr, "failed:%d:%s\n", __LINE__, #v); exit(86); } } while (0)
typedef uint64_t u64;
typedef uint32_t u32;
typedef int spinlock_t;
typedef int wait_queue_head_t;
struct mutex { int unused; };
struct srcu_struct { int unused; };
struct device { int unused; };
struct iommu_domain { int unused; };
struct mhi_controller;
struct mhi_device;
#define U64_MAX UINT64_MAX
#define EXPORT_SYMBOL_GPL(name)
#define READ_ONCE(v) (v)
#define WRITE_ONCE(v,x) ((v)=(x))
#define __iomem
/* ACTUAL_POLICY_HEADER */
/* ACTUAL_RUNTIME_HEADER */
/* ACTUAL_MHI_CONSTANTS */
#define MHI_DEV_WAKE_DB 127
#define MHI_CB_EE_MISSION_MODE 1
#define CHDBOFF 4
#define ERDBOFF 8
#define cpu_to_le64(v) (v)
#define check_mul_overflow(a,b,c) __builtin_mul_overflow(a,b,c)
#define smp_wmb() do {} while (0)
#define dev_dbg(dev,...) do { (void)(dev); } while (0)
#define dev_err(dev,...) do { (void)(dev); } while (0)
#define dev_info(dev,...) do { (void)(dev); } while (0)
struct mhi_ring { void *db_addr, *wp, *base; size_t len, el_size; u64 *ctxt_wp, iommu_base; };
struct mhi_chan { int lock; struct mhi_ring tre_ring; };
struct mhi_event { int lock; bool offload_ev, hw_ring; struct mhi_ring ring; };
struct mhi_device { struct device dev; };
struct mhi_controller {
    struct mhi_device *mhi_dev;
    struct mhi_recovery_runtime *recovery;
    enum mhi_ee_type ee;
    u32 pm_state; int pm_lock, wlock, state_event; unsigned db_access;
    bool embedded_sbl, mission_mode_done;
    unsigned total_ev_rings, max_chan;
    void *regs, *wake_db;
    size_t reg_len;
    struct mhi_chan *mhi_chan;
    struct mhi_event *mhi_event;
    void (*wake_put)(struct mhi_controller *, bool);
    void (*status_cb)(struct mhi_controller *, int);
};
static const char *mode;
static unsigned pm_depth, wakes, wake_puts, creates, destroys, status_events, reads, rings, notices;
static bool is(const char *name) { return !strcmp(mode,name); }
static void lock_pm(int *p) { REQUIRE(p && !pm_depth); pm_depth++; }
static void unlock_pm(int *p) { REQUIRE(p && pm_depth == 1); pm_depth--; }
#define write_lock_irq(p) lock_pm(p)
#define write_unlock_irq(p) unlock_pm(p)
#define read_lock_bh(p) lock_pm(p)
#define read_unlock_bh(p) unlock_pm(p)
static int *spin_owner;
static void spin_enter(int *p) { REQUIRE(!spin_owner); spin_owner=p; }
static void spin_leave(int *p) { REQUIRE(spin_owner==p); spin_owner=NULL; }
#define spin_lock_irqsave(p,f) do { (f)=0; spin_enter(p); } while (0)
#define spin_unlock_irqrestore(p,f) do { (void)(f); spin_leave(p); } while (0)
#define write_lock_irqsave spin_lock_irqsave
#define write_unlock_irqrestore spin_unlock_irqrestore
#define spin_lock_irq(p) spin_enter(p)
#define spin_unlock_irq(p) spin_leave(p)
/* ACTUAL_POLICY */
/* Single-thread SRCU peer; runtime-lifetime.c covers concurrent closure. */
static int srcu_read_lock(struct srcu_struct *s)
{ REQUIRE(s->unused >= 0); s->unused++; return 0; }
static void srcu_read_unlock(struct srcu_struct *s, int token)
{ REQUIRE(token == 0 && s->unused > 0); s->unused--; }
/* ACTUAL_OPERATION */
/* ACTUAL_RUNTIME */
static enum mhi_ee_type mhi_get_exec_env(struct mhi_controller *c)
{ REQUIRE(pm_depth); (void)c; return is("bad-hardware-ee") ? MHI_EE_PBL : MHI_EE_AMSS; }
static void wake_up_all(int *p) { REQUIRE(!pm_depth && p); }
static int mhi_destroy_device(struct device *d, void *arg)
{ REQUIRE(d && arg && !pm_depth); destroys++; return 0; }
static int device_for_each_child(struct device *d, void *arg, int (*fn)(struct device *,void *))
{ return fn(d,arg); }
static void status_cb(struct mhi_controller *c, int cb)
{
    REQUIRE(cb == MHI_CB_EE_MISSION_MODE && !pm_depth && !reads && !creates);
    if(c->recovery) REQUIRE(c->recovery->epoch.phase == MHI_RECOVERY_STARTING);
    status_events++;
}
static void mhi_uevent_notify(struct mhi_controller *c, enum mhi_ee_type ee)
{ REQUIRE(c && ee==MHI_EE_AMSS); }
static int __mhi_device_get_sync(struct mhi_controller *c)
{
    REQUIRE(!pm_depth);
    if(c->recovery && !is("duplicate")) REQUIRE(c->recovery->epoch.phase == MHI_RECOVERY_STARTING);
    if(is("wake-fails")) return -EIO;
    wakes++; return 0;
}
static void wake_put(struct mhi_controller *c, bool force)
{ REQUIRE(c && !force && pm_depth && wakes > wake_puts); wake_puts++; }
static int mhi_read_reg(struct mhi_controller *c, void *base, u32 offset, u32 *out)
{
    REQUIRE(c->regs == base && pm_depth); reads++;
    if((offset==CHDBOFF && is("chdb-read-fails")) || (offset==ERDBOFF && is("erdb-read-fails"))) return -EIO;
    *out = offset==CHDBOFF ? 256 : 2048;
    if((offset==CHDBOFF && is("chdb-outside")) || (offset==ERDBOFF && is("erdb-outside"))) *out=4092;
    return 0;
}
static void mhi_ring_er_db(struct mhi_event *event)
{ REQUIRE(event && spin_owner == &event->lock && pm_depth); rings++; }
static void mhi_sfr_configure(struct mhi_controller *c) { REQUIRE(c && !pm_depth); }
static void mhi_create_devices(struct mhi_controller *c)
{
    REQUIRE(c && !pm_depth);
    if(c->recovery && !is("duplicate")) REQUIRE(c->recovery->epoch.phase == MHI_RECOVERY_STARTING);
    if(c->embedded_sbl && !is("duplicate")) REQUIRE(reads == 2 && rings == 1);
    creates++;
    if(is("client-late-error")) c->pm_state = MHI_PM_LD_ERR_FATAL_DETECT;
    if(is("client-late-block")) c->recovery->blocked = true;
    if(is("client-late-generation")) c->recovery->context_generation++;
}
static void notify(struct mhi_controller *c, u64 generation)
{ REQUIRE(c->recovery && generation == c->recovery->context_generation && !pm_depth); notices++; }
/* ACTUAL_MISSION */
int main(int argc, char **argv)
{
    struct mhi_recovery_runtime runtime = { .context_generation = 2, .power_up_generation = 2 };
    struct device endpoint;
    struct iommu_domain domain;
    struct mhi_device md;
    struct mhi_chan chans[2] = {};
    char regs[4096], event_base[16];
    u64 event_wp = 0;
    struct mhi_event events[2] = { { .hw_ring = true, .ring = { .base = event_base,
        .len = sizeof(event_base), .el_size = 8, .ctxt_wp = &event_wp, .iommu_base = 1234 } },
        { .offload_ev = true } };
    struct mhi_controller c = { .mhi_dev = &md, .recovery = &runtime,
        .ee = MHI_EE_SBL, .pm_state = MHI_PM_M0, .db_access = MHI_PM_M0, .embedded_sbl = true,
        .total_ev_rings = 2, .max_chan = 2, .regs = regs, .reg_len = sizeof(regs),
        .mhi_chan = chans, .mhi_event = events, .wake_put = wake_put, .status_cb = status_cb };
    REQUIRE(argc == 2); mode=argv[1]; runtime.request = notify;
    REQUIRE(!mhi_recovery_init(&runtime.epoch,&endpoint,&domain));
    runtime.epoch.generation = 2; runtime.epoch.source_generation = 1;
    runtime.epoch.phase = MHI_RECOVERY_STARTING;
    runtime.epoch.effect_consumed = runtime.epoch.retirement_verified = runtime.epoch.old_retired = true;
    if(is("generic")) { c.recovery=NULL; c.embedded_sbl=false; }
    if(is("duplicate")) { c.ee=MHI_EE_AMSS; c.mission_mode_done=true; runtime.epoch.phase=MHI_RECOVERY_TRANSPORT_READY; }
    if(is("initial-pm-error")) c.pm_state=MHI_PM_LD_ERR_FATAL_DETECT;
    int ret=mhi_pm_mission_mode_transition(&c);
    if(is("success") || is("duplicate") || is("generic")) {
        REQUIRE(!ret && creates == 1 && wakes == wake_puts && wake_puts == 1);
        if(c.recovery) REQUIRE(runtime.epoch.phase == MHI_RECOVERY_TRANSPORT_READY);
        if(is("duplicate")) REQUIRE(!destroys && !status_events && !reads);
        else REQUIRE(destroys == 1 && status_events == 1);
        REQUIRE(!notices && !runtime.blocked);
    } else {
        REQUIRE(ret < 0 && runtime.epoch.phase == MHI_RECOVERY_STARTING && wakes==wake_puts);
        if(is("client-late-generation")) REQUIRE(!notices && !runtime.blocked);
        else REQUIRE(notices == 1 && runtime.blocked && runtime.requested);
    }
    REQUIRE(!pm_depth && !spin_owner);
    printf("PASS: full Mission completion %s\n", mode); return 0;
}
