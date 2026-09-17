/* Actual Mission, device creation and destruction are inserted by the runner. */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
typedef uint32_t u32;
typedef uint64_t u64;
#define __iomem
#define BIT(n) (1U << (n))
enum mhi_ee_type { MHI_EE_PBL, MHI_EE_SBL, MHI_EE_AMSS, MHI_EE_WFW,
                   MHI_EE_DISABLE_TRANSITION, MHI_EE_MAX };
#define MHI_PM_M0 4
#define MHI_PM_LD_ERR_FATAL_DETECT 128
#define MHI_DEVICE_CONTROLLER 0
#define MHI_DEVICE_XFER 1
#define DMA_TO_DEVICE 1
#define DMA_FROM_DEVICE 2
#define IS_ERR(p) ((intptr_t)(p) < 0)
#define MHI_CB_EE_MISSION_MODE 1
#define MHI_DEV_WAKE_DB 127
#define CHDBOFF 0
#define ERDBOFF 4
#define MHI_REG_ACCESS_VALID(s) ((s) == MHI_PM_M0)
#define MHI_PM_IN_ERROR_STATE(s) ((s) == MHI_PM_LD_ERR_FATAL_DETECT)
#define MHI_IN_MISSION_MODE(e) ((e) == MHI_EE_AMSS || (e) == MHI_EE_WFW)
#define MHI_DB_ACCESS_VALID(c) MHI_REG_ACCESS_VALID((c)->pm_state)
struct mhi_controller;
struct mhi_device;
struct device { void *bus; struct mhi_device *owner; };
struct mhi_ring { void *base, *wp, *db_addr; size_t len, el_size, iommu_base; u64 *ctxt_wp; };
struct mhi_chan { int lock, dir, chan; struct mhi_ring tre_ring;
    unsigned ee_mask; struct mhi_device *mhi_dev; const char *name;
    bool configured, wake_capable; };
struct mhi_event { bool offload_ev, hw_ring; int lock; struct mhi_ring ring; };
struct mhi_device { struct device dev; struct mhi_controller *mhi_cntrl;
    struct mhi_chan *ul_chan, *dl_chan; int dev_type, ul_chan_id, dl_chan_id; const char *name; };
struct mhi_controller { struct mhi_device *mhi_dev; struct device *cntrl_dev;
    enum mhi_ee_type ee; int pm_state, pm_lock, state_event, wlock;
    bool embedded_sbl, mission_mode_done; size_t reg_len;
    void *regs, *wake_db; unsigned max_chan, total_ev_rings;
    struct mhi_chan *mhi_chan; struct mhi_event *mhi_event;
    void (*status_cb)(struct mhi_controller *, int);
    void (*wake_put)(struct mhi_controller *, bool); };
static int mhi_bus_type;
static struct mhi_controller controller;
static struct mhi_device parent, children[2];
static struct mhi_chan channels[2];
#define child children[0]
#define channel channels[0]
static struct mhi_event event;
static unsigned char registers[4096], event_buffer[64];
static u64 event_wp;
static enum mhi_ee_type hardware_ee;
static unsigned destroys, creates, callbacks, rings, sfr_calls, reads, scenarios;
static int read_failure, sync_failure, wake_refs;
static bool children_live[2], error_during_create, ee_during_sync;
#define child_live children_live[0]
static unsigned alloc_calls, alloc_fail_at;
#define dev_dbg(...) ((void)0)
#define dev_info(...) ((void)0)
#define dev_err(...) ((void)0)
#define to_mhi_device(d) ((d)->owner)
#define cpu_to_le64(v) (v)
#define smp_wmb() ((void)0)
#define check_mul_overflow(a,b,c) __builtin_mul_overflow((a),(b),(c))
static void read_lock(int *lock) { assert(*lock >= 0); ++*lock; }
static void read_unlock(int *lock) { assert(*lock > 0); --*lock; }
static void write_lock(int *lock) { assert(*lock == 0); *lock = -1; }
static void write_unlock(int *lock) { assert(*lock == -1); *lock = 0; }
#define read_lock_bh(l) read_lock(l)
#define read_unlock_bh(l) read_unlock(l)
#define write_lock_irq(l) write_lock(l)
#define write_unlock_irq(l) write_unlock(l)
#define spin_lock_irq(l) write_lock(l)
#define spin_unlock_irq(l) write_unlock(l)
#define spin_lock_irqsave(l,f) do { (f)=0; write_lock(l); } while (0)
#define spin_unlock_irqrestore(l,f) do { (void)(f); write_unlock(l); } while (0)
#define write_lock_irqsave(l,f) spin_lock_irqsave(l,f)
#define write_unlock_irqrestore(l,f) spin_unlock_irqrestore(l,f)
static void wake_up_all(int *w) { (void)w; }
static void put_device(struct device *d) { (void)d; }
static void get_device(struct device *d) { (void)d; }
static void device_del(struct device *d)
{
    struct mhi_device *m = d->owner;
    unsigned index = m - children;
    assert(index < 2 && children_live[index]);
    children_live[index] = false; destroys++;
    /* Model the eventual release callback, not Linux reference accounting. */
    if (m->ul_chan) m->ul_chan->mhi_dev = NULL;
    if (m->dl_chan) m->dl_chan->mhi_dev = NULL;
}
static int device_for_each_child(struct device *d, void *data, int (*fn)(struct device *, void *))
{
    assert(d == &parent.dev);
    for (unsigned i = 0; i < 2; i++)
        if (children_live[i]) { int ret = fn(&children[i].dev, data); if (ret) return ret; }
    return 0;
}
static enum mhi_ee_type mhi_get_exec_env(struct mhi_controller *c)
{ assert(c->pm_lock); reads++; return hardware_ee; }
static void status(struct mhi_controller *c, int value) { assert(value==MHI_CB_EE_MISSION_MODE); callbacks++; }
static void mhi_uevent_notify(struct mhi_controller *c, int ee) { (void)c; (void)ee; }
static int __mhi_device_get_sync(struct mhi_controller *c)
{ if (sync_failure) return -EIO; wake_refs++; if (ee_during_sync) c->ee=MHI_EE_SBL; return 0; }
static void wake_put(struct mhi_controller *c, bool override)
{ assert(c->pm_lock && wake_refs>0); wake_refs--; }
static int mhi_read_reg(struct mhi_controller *c, void *base, int off, u32 *out)
{ assert(c->pm_lock); if (read_failure) return -EIO; *out=off==CHDBOFF ? 0x300 : 0x700; return 0; }
static void mhi_ring_er_db(struct mhi_event *e) { assert(e->lock); rings++; }
static void mhi_sfr_configure(struct mhi_controller *c) { sfr_calls++; }
static struct mhi_device *mhi_alloc_device(struct mhi_controller *c)
{
    assert(c->pm_lock == 0 && wake_refs > 0);
    if (++alloc_calls == alloc_fail_at) return (void *)(intptr_t)-ENOMEM;
    for (unsigned i = 0; i < 2; i++) {
        if (children_live[i]) continue;
        children[i] = (struct mhi_device){.mhi_cntrl=c};
        children[i].dev = (struct device){.bus=&mhi_bus_type,.owner=&children[i]};
        return &children[i];
    }
    abort();
}
static const char *dev_name(struct device *d) { return "mhi-fixture"; }
static void dev_set_name(struct device *d, const char *fmt, ...) { (void)d; (void)fmt; }
static void device_init_wakeup(struct device *d, bool enabled) { (void)d; (void)enabled; }
static int device_add(struct device *d)
{
    unsigned index = d->owner - children;
    assert(index < 2 && !children_live[index]);
    children_live[index] = true; creates++;
    if (error_during_create) d->owner->mhi_cntrl->pm_state=MHI_PM_LD_ERR_FATAL_DETECT;
    return 0;
}
/* ACTUAL_FUNCTIONS */
static void reset(bool embedded)
{
    memset(&controller,0,sizeof(controller)); memset(channels,0,sizeof(channels));
    memset(children,0,sizeof(children)); memset(children_live,0,sizeof(children_live));
    memset(&event,0,sizeof(event)); memset(&parent,0,sizeof(parent));
    parent.dev.owner=&parent;
    controller=(struct mhi_controller){.mhi_dev=&parent,.cntrl_dev=&parent.dev,
      .ee=MHI_EE_SBL,.pm_state=MHI_PM_M0,.embedded_sbl=embedded,.reg_len=sizeof(registers),
      .regs=registers,.max_chan=1,.total_ev_rings=1,.mhi_chan=&channel,.mhi_event=&event,
      .status_cb=status,.wake_put=wake_put};
    event.hw_ring=true;
    event.ring=(struct mhi_ring){.base=event_buffer,.len=64,.el_size=16,.ctxt_wp=&event_wp};
    for (unsigned i = 0; i < 2; i++)
        channels[i] = (struct mhi_chan){.configured=true,.dir=DMA_FROM_DEVICE,.chan=i,
            .ee_mask=BIT(MHI_EE_AMSS)|BIT(MHI_EE_WFW),.name=i ? "SECOND" : "IPCR"};
    hardware_ee=MHI_EE_AMSS; error_during_create=ee_during_sync=false;
    destroys=creates=callbacks=rings=sfr_calls=reads=0;
    alloc_calls=alloc_fail_at=0;
    read_failure=sync_failure=wake_refs=0;
}
static void check(bool ok, const char *name)
{ if (!ok) { fprintf(stderr,"FAIL: %s\n",name); exit(1); } scenarios++; }
int main(void)
{
    reset(true);
    check(mhi_pm_mission_mode_transition(&controller)==0 && child_live && creates==1,
          "first embedded Mission creates the client");
    check(mhi_pm_mission_mode_transition(&controller)==0 && destroys==0 && creates==1 &&
          callbacks==1 && sfr_calls==1 && rings==1 && reads==2,
          "duplicate Mission preserves clients and event rings after validating hardware");
    check(wake_refs==0 && controller.pm_lock==0, "duplicate keeps locks and wake references balanced");
    hardware_ee=MHI_EE_SBL;
    check(mhi_pm_mission_mode_transition(&controller)==-EIO && destroys==0,
          "completion does not hide a hardware EE regression");
    reset(true); sync_failure=1;
    check(mhi_pm_mission_mode_transition(&controller)==-EIO && creates==0,
          "failed initial M0 admission is not completion");
    sync_failure=0;
    check(mhi_pm_mission_mode_transition(&controller)==0 && creates==1,
          "retry after failed admission still initializes");
    reset(true); read_failure=1;
    check(mhi_pm_mission_mode_transition(&controller)==-EIO && creates==0 && wake_refs==0,
          "doorbell read failure releases wake and allows retry");
    read_failure=0;
    check(mhi_pm_mission_mode_transition(&controller)==0 && creates==1,
          "retry after failed MMIO initializes");
    reset(true); controller.pm_state=MHI_PM_LD_ERR_FATAL_DETECT;
    check(mhi_pm_mission_mode_transition(&controller)==-EIO && reads==0 && creates==0,
          "inaccessible registers cannot initialize");
    reset(true); error_during_create=true;
    mhi_pm_mission_mode_transition(&controller);
    check(!controller.mission_mode_done, "error during creation must not latch completion");
    reset(false);
    mhi_pm_mission_mode_transition(&controller); mhi_pm_mission_mode_transition(&controller);
    check(creates==2 && destroys==1 && callbacks==2,
          "generic controllers preserve their existing transition behavior");
    reset(true); mhi_pm_mission_mode_transition(&controller); hardware_ee=MHI_EE_WFW;
    check(mhi_pm_mission_mode_transition(&controller)==0 && creates==2 && destroys==1,
          "a different Mission execution environment is initialized");
    reset(true); alloc_fail_at=1;
    mhi_pm_mission_mode_transition(&controller);
    check(creates==0 && rings==1 && wake_refs==0,
          "first allocation failure leaves initialized transport without clients");
    alloc_fail_at=0;
    check(mhi_pm_mission_mode_transition(&controller)==0 && creates==1 && destroys==0 &&
          rings==1 && callbacks==1 && sfr_calls==1 && wake_refs==0,
          "duplicate retries failed client allocation without replaying transport setup");
    reset(true); controller.max_chan=2; alloc_fail_at=2;
    mhi_pm_mission_mode_transition(&controller);
    check(creates==1 && children_live[0] && !children_live[1], "partial client allocation failure");
    alloc_fail_at=0;
    check(mhi_pm_mission_mode_transition(&controller)==0 && creates==2 && destroys==0 &&
          children_live[0] && children_live[1] && rings==1 && wake_refs==0,
          "duplicate fills missing client while preserving existing client and rings");
    reset(true); mhi_pm_mission_mode_transition(&controller); sync_failure=1;
    check(mhi_pm_mission_mode_transition(&controller)==-EIO && creates==1 && destroys==0 &&
          rings==1 && wake_refs==0, "duplicate wake failure preserves existing state");
    reset(true); mhi_pm_mission_mode_transition(&controller); ee_during_sync=true;
    check(mhi_pm_mission_mode_transition(&controller)==-EIO && alloc_calls==1 && destroys==0 &&
          wake_refs==0 && controller.pm_lock==0, "duplicate rejects EE change during wake wait");
    printf("%u actual-function Mission cases passed\n",scenarios);
    return 0;
}
