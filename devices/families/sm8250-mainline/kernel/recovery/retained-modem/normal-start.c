/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Jean Lucas <jean@4ray.co> */
/* Hardware register and ordinary allocation/start peers are explicit. The real
 * frame, policy, generation opening and private startup/ready paths run here.
 */
typedef uint16_t u16;
#define PCI_COMMAND 4
#define PCI_COMMAND_MASTER 4
#define HEALTH_CHECK_PERIOD 10
static unsigned long jiffies;
#define MHI_PCI_DEV_STARTED 0
#define MHI_PCI_DEV_SUSPENDED 1
#define MHI_PCI_DEV_MISSION_QUEUED 2
/* ACTUAL_MHI_CONSTANTS */
#define raw_spin_lock_irqsave spin_lock_irqsave
#define raw_spin_unlock_irqrestore spin_unlock_irqrestore
#define set_bit(bit, p) (*(p) |= 1UL << (bit))
#define clear_bit(bit, p) (*(p) &= ~(1UL << (bit)))
static struct mhi_pci_device *active_owner;
static unsigned config_reads, grants, prepares, startups, polls, irq_stops, notifications;
static bool master;
static u64 active_start_generation=2;
static void ownerrefs_live(void)
{
    REQUIRE(locks[0] && locks[1]);
    if (locks[2]) all_locked();
    else for (unsigned i = 2; i < 6; i++) REQUIRE(!locks[i]);
}
static struct work_struct *current_work(void)
{ return is("self-worker") ? &active_owner->mhi_cntrl.st_worker : NULL; }
static int mhi_pci_recovery_owner_check(struct mhi_pci_device *p)
{ all_locked();REQUIRE(p==active_owner);return is("owner-refuses")?-EXDEV:0; }
static void notify(struct mhi_controller *c, u64 generation)
{ REQUIRE(c == &active_owner->mhi_cntrl && generation == runtime.context_generation); notifications++; }
static int pci_read_config_word(struct pci_dev *dev, int reg, u16 *value)
{
    all_locked(); REQUIRE(dev == &endpoint && reg == PCI_COMMAND);
    config_reads++; *value = master ? PCI_COMMAND_MASTER : 0;
    if (is("config-read-fails") || (is("master-readback-fails") && grants)) return -EIO;
    if (is("config-all-ones") || (is("master-readback-ones") && grants)) *value = (u16)~0;
    return 0;
}
static void pci_set_master(struct pci_dev *dev)
{
    all_locked(); REQUIRE(dev == &endpoint && prepares == 1 && !master);
    REQUIRE(runtime.context_generation == active_start_generation && runtime.epoch.phase == MHI_RECOVERY_STARTING);
    REQUIRE(active_owner->mhi_cntrl.mhi_ctxt && !runtime.blocked && !active_owner->retained_owned);
    REQUIRE(runtime.operations.unused > 0);
    grants++; if (!is("master-grant-ignored")) master = true;
}
static int mhi_pci_recovery_fresh_pbl(struct mhi_pci_device *p)
{
    all_locked(); REQUIRE(p == active_owner && !master && !prepares && !p->mhi_cntrl.mhi_ctxt);
    return is("pbl-refuses") ? -EPROTO : 0;
}
static int mhi_prepare_for_power_up(struct mhi_controller *c)
{
    all_locked(); REQUIRE(c == &active_owner->mhi_cntrl && !master);
    REQUIRE(!runtime.blocked && !active_owner->retained_owned && runtime.context_generation == active_start_generation);
    REQUIRE(runtime.operations.unused > 0);
    REQUIRE(host.power.disable_depth == 1 && endpoint.dev.power.disable_depth == 1);
    prepares++;
    if (is("prepare-fails")) return -ENOMEM;
    c->mhi_ctxt = &prepares; return 0;
}
int mhi_recovery_irq_quiesce(struct mhi_controller *c)
{ REQUIRE(c == &active_owner->mhi_cntrl && runtime.blocked); runtime.irqs_enabled = false; irq_stops++; return 0; }
static void mhi_pci_poll_start(struct mhi_pci_device *p)
{
    REQUIRE(p == active_owner && !p->retained_owned && !runtime.blocked && startups == 1);
    REQUIRE(p->status & (1UL << MHI_PCI_DEV_STARTED)); polls++;
    REQUIRE(runtime.operations.unused > 0);
}
static void mod_timer(struct timer_list *timer, unsigned long expires)
{ REQUIRE(timer == &active_owner->health_check_timer && expires == jiffies + HEALTH_CHECK_PERIOD); }
/* ACTUAL_OPEN_NEXT */
/* Single-thread SRCU peer; runtime-lifetime.c covers concurrent closure. */
static int srcu_read_lock(struct srcu_struct *s)
{ REQUIRE(s->unused >= 0); s->unused++; return 0; }
static void srcu_read_unlock(struct srcu_struct *s, int token)
{ REQUIRE(token == 0 && s->unused > 0); s->unused--; }
/* ACTUAL_OPERATION */
/* ACTUAL_REQUEST */
/* ACTUAL_CLAIM */
/* ACTUAL_MISSION */
static int mhi_async_power_up(struct mhi_controller *c)
{
    ownerrefs_live(); for (unsigned i = 2; i < 6; i++) REQUIRE(!locks[i]);
    REQUIRE(c == &active_owner->mhi_cntrl && c->mhi_ctxt && master && prepares == 1);
    REQUIRE(endpoint.dev.power.disable_depth == 0 && host.power.disable_depth == 0);
    REQUIRE(root.dev.power.disable_depth == 2 && pm_gets - pm_puts == 3 && dev_gets - dev_puts == 3);
    REQUIRE(!runtime.blocked && !active_owner->retained_owned);
    REQUIRE(runtime.operations.unused > 0);
    REQUIRE(!mhi_recovery_power_up_begin(c, runtime.context_generation));
    startups++;
    if (is("async-fails") || is("repeat-failed")) return -EIO;
    runtime.irqs_enabled = true;
    if (is("early-failure")) REQUIRE(!mhi_recovery_request_generation(c, 2));
    if (is("early-ready")) {
        c->ee = MHI_EE_AMSS; c->pm_state = MHI_PM_M0; c->mission_mode_done = true;
        REQUIRE(!mhi_recovery_mission_ready(c, 2));
    }
    return 0;
}
/* ACTUAL_START_FAILURE */
/* ACTUAL_LAUNCH */
/* ACTUAL_START */
int main(int argc, char **argv)
{
    struct mhi_device md = { .dev.registered = true };
    struct mhi_pci_device p = { .mhi_cntrl = { .cntrl_dev = &endpoint.dev,
        .mhi_dev = &md, .embedded_sbl = true, .recovery = &runtime },
        .info = &mhi_embedded_sdx55_info, .pci_state = &endpoint,
        .retained_owned = true, .recovery_handoff_generation = 2,
        .recovery_start_result = -ENODATA };
    u64 generation = 2;
    REQUIRE(argc == 2); mode = argv[1]; active_owner = &p;
    endpoint.dev.driver = &mhi_pci_driver.driver; endpoint.dev.data = &p;
    REQUIRE(!mhi_recovery_init(&runtime.epoch, &endpoint.dev, &domain));
    runtime.epoch.source_generation = runtime.context_generation = runtime.retired_generation = runtime.joined_generation = 1;
    runtime.epoch.generation = 2; runtime.epoch.phase = MHI_RECOVERY_OLD_RETIRED;
    runtime.epoch.effect_consumed = runtime.epoch.retirement_verified = runtime.epoch.old_retired = true;
    runtime.blocked = runtime.draining = runtime.users_drained = true; runtime.request = notify;
    runtime.core_registered = runtime.irqs_registered = true;
    runtime.epoch.dma_fenced = true;
    runtime.witness = (struct mhi_recovery_witness){ .endpoint=&endpoint.dev, .domain=&domain,
        .generation=2, .source_generation=1, .reset_asserted=true, .reset_hold_complete=true,
        .link_restored=true, .master_clear=true, .pbl_fresh=true, .contexts_cleared=true,
        .callbacks_drained=true };
    if (!strncmp(mode, "ready-", 6)) {
        runtime.context_generation = runtime.power_up_generation = 2; runtime.blocked = runtime.draining = false;
        runtime.epoch.phase = MHI_RECOVERY_STARTING;
        p.mhi_cntrl.ee = MHI_EE_AMSS; p.mhi_cntrl.pm_state = MHI_PM_M0; p.mhi_cntrl.mission_mode_done = true;
        if (is("ready-boot")) {
            REQUIRE(!mhi_recovery_init(&runtime.epoch, &endpoint.dev, &domain));
            runtime.context_generation = runtime.power_up_generation = generation = 1;
        }
        if (is("ready-stale")) generation = 1;
        if (is("ready-no-startup")) runtime.power_up_generation = 0;
        if (is("ready-blocked")) runtime.blocked = true;
        if (is("ready-no-mission")) p.mhi_cntrl.mission_mode_done = false;
        if (is("ready-bad-ee")) p.mhi_cntrl.ee = 0;
        if (is("ready-bad-pm")) p.mhi_cntrl.pm_state = MHI_PM_LD_ERR_FATAL_DETECT;
        if (is("ready-por")) p.mhi_cntrl.pm_state = MHI_PM_POR;
        if (is("ready-m2")) p.mhi_cntrl.pm_state = MHI_PM_M2;
        int ret = mhi_recovery_mission_ready(&p.mhi_cntrl, generation);
        if (is("ready-boot") || is("ready-repeat") || is("ready-m2")) {
            REQUIRE(!ret && runtime.epoch.phase == MHI_RECOVERY_TRANSPORT_READY);
            if (is("ready-repeat")) REQUIRE(!mhi_recovery_mission_ready(&p.mhi_cntrl, generation));
        } else REQUIRE(ret < 0 && runtime.epoch.phase == MHI_RECOVERY_STARTING);
        REQUIRE(!pm_gets && !prepares && !grants); goto done;
    }
    if (is("disabled")) p.mhi_cntrl.recovery = NULL;
    if (is("stale-generation")) generation = 1;
    if (is("unavailable")) runtime.epoch.phase = MHI_RECOVERY_UNAVAILABLE;
    if (is("wrong-phase")) runtime.epoch.phase = MHI_RECOVERY_STARTING;
    if (is("missing-handback")) p.recovery_handoff_generation = 0;
    if (is("missing-join")) runtime.joined_generation = 0;
    if (is("missing-retirement")) runtime.retired_generation = 0;
    if (is("old-context")) runtime.context_generation = 2;
    if (is("old-bhi")) runtime.bhi.image = (void *)&prepares;
    if (is("irqs-on")) runtime.irqs_enabled = true;
    if (is("not-owned")) p.retained_owned = false;
    if (is("not-blocked")) runtime.blocked = false;
    if (is("old-allocations")) p.mhi_cntrl.mhi_ctxt = &prepares;
    if (is("prior-pm-disable")) endpoint.dev.power.disable_depth = 1;
    if (is("master-already-on")) master = true;
    int ret = mhi_pci_recovery_start(&p, generation);
    bool good = is("success") || is("repeat-completed") || is("early-ready");
    bool failed_after_admission = is("prepare-fails") || is("master-grant-ignored") ||
        is("master-readback-fails") || is("master-readback-ones") || is("async-fails") ||
        is("early-failure") || is("repeat-failed");
    if (good) {
        REQUIRE(!ret && prepares == 1 && grants == 1 && startups == 1 && polls == 1);
        REQUIRE(runtime.context_generation == 2 && !runtime.blocked && !p.retained_owned);
        REQUIRE(p.recovery_start_generation == 2 && !p.recovery_start_result && p.recovery_start_attempted);
        if (is("early-ready")) REQUIRE(runtime.epoch.phase == MHI_RECOVERY_TRANSPORT_READY);
        else REQUIRE(runtime.epoch.phase == MHI_RECOVERY_STARTING);
        baseline();
        if (is("repeat-completed")) {
            REQUIRE(!mhi_pci_recovery_start(&p, generation));
            REQUIRE(pm_gets == 3 && prepares == 1 && grants == 1 && startups == 1); baseline();
        }
    } else if (failed_after_admission) {
        REQUIRE(ret < 0 && runtime.epoch.phase == MHI_RECOVERY_START_FAILED && runtime.blocked && p.retained_owned);
        REQUIRE(p.recovery_start_generation == 2 && p.recovery_start_result == ret && !polls);
        REQUIRE(p.recovery_pm_held == 3 && pm_gets == 3 && !pm_puts && !dev_puts);
        REQUIRE(runtime.context_generation == 2 && notifications == 1 && irq_stops == 1);
        if (is("prepare-fails")) REQUIRE(!p.mhi_cntrl.mhi_ctxt && !grants && !startups);
        else REQUIRE(p.mhi_cntrl.mhi_ctxt && grants == 1);
        if (is("repeat-failed")) {
            injecting = false;
            REQUIRE(mhi_pci_recovery_start(&p, generation) == ret);
            REQUIRE(pm_gets == 3 && prepares == 1 && grants == 1 && startups == 1);
        }
    } else {
        REQUIRE(ret < 0 && !prepares && !grants && !startups && !p.recovery_start_generation);
        REQUIRE(!p.recovery_pm_held);
        if (is("prior-pm-disable")) endpoint.dev.power.disable_depth = 0;
        baseline();
    }
done:
    for (unsigned i = 0; i < 6; i++) REQUIRE(!locks[i]);
    REQUIRE(!spin_owner);
    printf("PASS: actual ordinary start/Mission %s\n", mode);
    return 0;
}
