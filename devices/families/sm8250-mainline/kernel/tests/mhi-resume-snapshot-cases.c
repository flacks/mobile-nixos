/* Host fixture: diagnostic read guards and cursor interpretation, not hardware. */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <limits.h>
typedef uint64_t u64;
typedef uint32_t u32;
#define U32_MAX UINT32_MAX
#define U64_MAX UINT64_MAX
#define MHI_ER_CTRL 0
#define MHI_ER_DATA 1
#define MHICTRL 0x38
#define MHISTATUS 0x48
#define le64_to_cpu(x) (x)
#define READ_ONCE(x) (*(volatile __typeof__(x) *)&(x))
#define lockdep_assert_held(x) assert(*(x) == 1)
#define MHI_PM_M3 (1U << 5)
#define MHI_PM_M3_EXIT (1U << 6)
#define MHI_PM_SYS_ERR_DETECT (1U << 8)
#define MHI_REG_ACCESS_VALID(x) ((x) & (MHI_PM_M3_EXIT | MHI_PM_SYS_ERR_DETECT))
#define MHI_PM_IN_ERROR_STATE(x) ((x) >= MHI_PM_SYS_ERR_DETECT)
struct mhi_ring { u64 iommu_base; void *base, *rp; size_t len, el_size; };
struct mhi_event { bool offload_ev; int data_type; u32 er_index, irq; struct mhi_ring ring; };
struct mhi_event_ctxt { u64 rp, wp; };
struct mhi_ctxt { struct mhi_event_ctxt *er_ctxt; };
struct mhi_controller {
    bool embedded_sbl;
    int pm_lock;
    u32 pm_state, dev_state, ee, total_ev_rings, nr_irqs;
    void *regs;
    int *irq;
    struct mhi_ctxt *mhi_ctxt;
    struct mhi_event *mhi_event;
};
static bool enabled = true;
static int reads, read_error;
static u32 ctrl_value = 0x500, status_value = 0x201;
static inline bool trace_mhi_resume_snapshot_enabled(void) { return enabled; }
static u64 ktime_get_boottime_ns(void) { return 123456789; }
static int mhi_read_reg(struct mhi_controller *c, void *regs, u32 offset, u32 *value)
{
    assert(c->pm_lock == 1 && regs == c->regs);
    assert(MHI_REG_ACCESS_VALID(c->pm_state) && !MHI_PM_IN_ERROR_STATE(c->pm_state));
    reads++;
    if (read_error) return read_error;
    *value = offset == MHICTRL ? ctrl_value : status_value;
    return 0;
}
/* ACTUAL_SNAPSHOT */
/* ACTUAL_HELPER */
int main(void)
{
    unsigned char ring_memory[64];
    struct mhi_event_ctxt contexts[2] = {{0}, {.rp = 0x1020, .wp = 0x1030}};
    struct mhi_ctxt context = {.er_ctxt = contexts};
    struct mhi_event events[2] = {
        {.data_type = MHI_ER_DATA},
        {.data_type = MHI_ER_CTRL, .er_index = 1, .irq = 1,
         .ring = {.iommu_base = 0x1000, .base = ring_memory,
                  .rp = ring_memory + 16, .len = 64, .el_size = 16}},
    };
    int irqs[2] = {42, 43};
    struct mhi_controller c = {.embedded_sbl = true, .pm_lock = 1,
        .pm_state = MHI_PM_M3_EXIT, .dev_state = 5, .ee = 2,
        .total_ev_rings = 2, .nr_irqs = 2, .regs = ring_memory,
        .irq = irqs, .mhi_ctxt = &context, .mhi_event = events};
    struct mhi_resume_snapshot s;
    int cases = 0;

    assert(mhi_resume_snapshot_locked(&c, &s, 1, 0));
    assert(reads == 2 && s.stage == 1 && s.wait_result == 0);
    assert(s.ctrl == 0x500 && s.status == 0x201 && s.dev_state == 5);
    assert(s.host_rp == 0x1010 && s.device_rp == 0x1020);
    assert(s.host_valid && s.device_valid && s.cursors_unchanged);
    assert(s.index == 1 && s.vector == 1 && s.irq == 43);
    assert(s.sampled_ns == 123456789); cases++;

    enabled = false; reads = 0; c.pm_lock = 0;
    assert(!mhi_resume_snapshot_locked(&c, &s, 0, 0) && reads == 0); cases++;
    enabled = true; c.embedded_sbl = false;
    assert(!mhi_resume_snapshot_locked(&c, &s, 0, 0) && reads == 0); cases++;
    c.embedded_sbl = true; c.pm_lock = 1;

    c.pm_state = MHI_PM_M3;
    assert(mhi_resume_snapshot_locked(&c, &s, 1, 0));
    assert(!s.access_valid && reads == 0 && !s.ring_present);
    assert(s.status_result == -EACCES && s.status == U32_MAX); cases++;
    c.pm_state = MHI_PM_SYS_ERR_DETECT;
    c.mhi_ctxt = (void *)1;
    assert(mhi_resume_snapshot_locked(&c, &s, 1, 0));
    assert(!s.access_valid && reads == 0 && !s.ring_present); cases++;
    c.pm_state = MHI_PM_M3_EXIT; c.mhi_ctxt = &context;

    ctrl_value = status_value = U32_MAX;
    assert(mhi_resume_snapshot_locked(&c, &s, 1, 0));
    assert(s.ctrl == U32_MAX && s.status == U32_MAX);
    assert(s.ctrl_result == 0 && s.status_result == 0); cases++;
    read_error = -EIO;
    assert(mhi_resume_snapshot_locked(&c, &s, 1, 0));
    assert(s.ctrl_result == -EIO && s.status_result == -EIO);
    assert(s.ctrl == U32_MAX && s.status == U32_MAX); cases++;
    read_error = 0;

    c.mhi_ctxt = NULL;
    assert(mhi_resume_snapshot_locked(&c, &s, 1, 0) && !s.ring_present); cases++;
    c.mhi_ctxt = &context; context.er_ctxt = NULL;
    assert(mhi_resume_snapshot_locked(&c, &s, 1, 0) && !s.ring_present); cases++;
    context.er_ctxt = contexts; c.mhi_event = NULL;
    assert(mhi_resume_snapshot_locked(&c, &s, 1, 0) && !s.ring_present); cases++;
    c.mhi_event = events;

    events[1].offload_ev = true;
    assert(mhi_resume_snapshot_locked(&c, &s, 1, 0) && !s.ring_present); cases++;
    events[1].offload_ev = false; events[1].er_index = 2;
    assert(mhi_resume_snapshot_locked(&c, &s, 1, 0) && !s.ring_present); cases++;
    events[1].er_index = 1; events[1].irq = 2;
    assert(mhi_resume_snapshot_locked(&c, &s, 1, 0) && s.irq == U32_MAX); cases++;
    events[1].irq = 1;

    events[1].ring.rp = ring_memory + 64;
    assert(mhi_resume_snapshot_locked(&c, &s, 1, 0) && !s.host_valid); cases++;
    events[1].ring.rp = ring_memory + 1;
    assert(mhi_resume_snapshot_locked(&c, &s, 1, 0) && !s.host_valid); cases++;
    events[1].ring.rp = ring_memory + 16; contexts[1].rp = 0x1040;
    assert(mhi_resume_snapshot_locked(&c, &s, 1, 0) && !s.device_valid); cases++;
    contexts[1].rp = 0x1001;
    assert(mhi_resume_snapshot_locked(&c, &s, 1, 0) && !s.device_valid); cases++;
    events[1].ring.el_size = 0;
    assert(mhi_resume_snapshot_locked(&c, &s, 1, 0));
    assert(!s.host_valid && !s.device_valid); cases++;
    events[1].ring.el_size = 16;
    events[1].ring.base = (void *)(UINTPTR_MAX - 15);
    events[1].ring.rp = NULL;
    assert(mhi_resume_snapshot_locked(&c, &s, 1, 0) && !s.host_valid); cases++;
    events[1].ring.iommu_base = U64_MAX - 15;
    contexts[1].rp = 0;
    assert(mhi_resume_snapshot_locked(&c, &s, 1, 0) && !s.device_valid); cases++;
    printf("%d snapshot guard and cursor cases passed\n", cases);
    return 0;
}
