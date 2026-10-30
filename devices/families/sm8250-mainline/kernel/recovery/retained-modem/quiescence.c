/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Jean Lucas <jean@4ray.co> */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#define REQUIRE(v) do { if (!(v)) { fprintf(stderr, "failed:%d:%s\n", __LINE__, #v); exit(86); } } while (0)
#define READ_ONCE(v) (v)
#define WRITE_ONCE(v,x) ((v) = (x))
#define EXPORT_SYMBOL_GPL(v)
#define U64_MAX UINT64_MAX
#define __maybe_unused
#define MHI_PM_LD_ERR_FATAL_DETECT 7
#define MHI_EE_DISABLE_TRANSITION 8
#define MHI_STATE_RESET 0
#define MHI_EV_CC_INVALID 3
#define MHI_PCI_DEV_STARTED 0
typedef uint64_t u64;
struct device { int unused; };
struct iommu_domain { int unused; };
/* ACTUAL_POLICY_HEADER */
/* ACTUAL_POLICY */
struct mutex { int held; };
static void mutex_lock(struct mutex *m) { REQUIRE(!m->held); m->held = 1; }
static void mutex_unlock(struct mutex *m) { REQUIRE(m->held); m->held = 0; }
static int spin_depth;
#define spin_lock_irqsave(p,f) do { (void)(p); (f) = 0; spin_depth++; } while (0)
#define spin_unlock_irqrestore(p,f) do { (void)(p); (void)(f); spin_depth--; } while (0)
#define raw_spin_lock_irqsave(p,f) spin_lock_irqsave(p,f)
#define raw_spin_unlock_irqrestore(p,f) spin_unlock_irqrestore(p,f)
#define write_lock_irq(p) do { (void)(p); spin_depth++; } while (0)
#define write_unlock_irq(p) do { (void)(p); spin_depth--; } while (0)
struct mhi_recovery_runtime {
	struct mhi_recovery_epoch epoch;
	struct mutex irq_lock;
	u64 context_generation;
	bool blocked, irqs_enabled;
	int lock;
};
struct mhi_event { bool offload_ev; unsigned int irq; int task; };
struct mhi_chan { bool configured; int lock, ccs, completion; };
struct mhi_controller {
	struct mhi_recovery_runtime *recovery;
	struct device *cntrl_dev;
	struct mhi_event *mhi_event;
	struct mhi_chan *mhi_chan;
	unsigned int max_chan, total_ev_rings;
	int *irq, pm_lock, pm_state, ee, dev_state, state_event;
	bool mission_mode_done;
	bool embedded_sbl, diagnostic_probe_hold, fbc_download;
	size_t rddm_size, seg_len;
};
struct mhi_pci_device {
	struct mhi_controller mhi_cntrl;
	bool retained_owned;
	int retained_mmio_lock, health_check_timer, recovery_work;
	unsigned long status;
};
static struct device endpoint;
static struct iommu_domain domain, foreign;
static struct iommu_domain *active_domain = &domain;
static struct mhi_pci_device *owner;
static int depths[4], disabled, kills, timers, poll_stops, legacy_joins, wakeups, completions;
static struct iommu_domain *iommu_get_domain_for_dev(struct device *d)
{
	REQUIRE(d == &endpoint);
	return active_domain;
}
static bool mhi_recovery_blocked(struct mhi_controller *c) { return c->recovery->blocked; }
static void mhi_recovery_block(struct mhi_controller *c) { c->recovery->blocked = true; }
static void clear_bit(unsigned int bit, unsigned long *status) { *status &= ~(1UL << bit); }
static void timer_delete_sync(int *timer)
{
	REQUIRE(timer == &owner->health_check_timer && owner->retained_owned);
	REQUIRE(owner->mhi_cntrl.recovery->blocked && spin_depth == 0);
	timers++;
}
static void mhi_pci_poll_stop(struct mhi_pci_device *p)
{
	REQUIRE(p == owner && spin_depth == 0);
	poll_stops++;
}
static void cancel_work_sync(int *work)
{
	/* Joining st_worker here would deadlock its unfenced cleanup. */
	REQUIRE(work == &owner->recovery_work && spin_depth == 0);
	legacy_joins++;
}
static void wake_up_all(int *event) { (void)event; REQUIRE(!spin_depth); wakeups++; }
static void complete_all(int *completion) { (void)completion; completions++; }
static void enable_irq(int irq) { REQUIRE(depths[irq] > 0); depths[irq]--; }
static void disable_irq(int irq) { REQUIRE(!spin_depth); depths[irq]++; disabled++; }
static void tasklet_kill(int *task) { (void)task; REQUIRE(!spin_depth); kills++; }

/* ACTUAL_FUNCTIONS */

int main(int argc, char **argv)
{
	struct mhi_recovery_runtime r = { .context_generation = 1, .irqs_enabled = true };
	struct mhi_event events[3] = { { .irq = 1 }, { .irq = 2 }, { .irq = 3 } };
	struct mhi_chan channels[2] = { { .configured = true }, {0} };
	int irqs[4] = {0, 1, 2, 3};
	struct mhi_pci_device p = { .mhi_cntrl = { .recovery = &r,
		.cntrl_dev = &endpoint, .mhi_event = events, .mhi_chan = channels,
		.max_chan = 2, .total_ev_rings = 3, .irq = irqs, .embedded_sbl = true }, .status = 1 };
	struct mhi_recovery_quiescence proof = { .submissions_blocked = true };
	int ret;
	REQUIRE(argc == 2);
	owner = &p;
	REQUIRE(!mhi_recovery_init(&r.epoch, &endpoint, &domain));
	if (!strcmp(argv[1], "shared"))
		for (int i = 0; i < 3; i++) events[i].irq = 0;
	if (strcmp(argv[1], "not-admitted")) REQUIRE(!mhi_recovery_admit(&r.epoch, 1));
	if (!strcmp(argv[1], "domain-changed")) active_domain = &foreign;
	if (!strcmp(argv[1], "unsupported-fbc")) p.mhi_cntrl.fbc_download = true;
	if (!strcmp(argv[1], "generic-loader")) p.mhi_cntrl.embedded_sbl = false;
	ret = mhi_pci_recovery_quiesce(&p, &proof);
	if (!strcmp(argv[1], "not-admitted") || !strcmp(argv[1], "domain-changed") ||
	    !strcmp(argv[1], "unsupported-fbc") || !strcmp(argv[1], "generic-loader")) {
		REQUIRE(ret < 0 && !r.blocked && disabled == 0);
		REQUIRE(!proof.submissions_blocked && !proof.mmio_drained && !proof.irqs_drained);
	} else {
		REQUIRE(ret == 0 && proof.endpoint == &endpoint && proof.domain == &domain);
		REQUIRE(proof.generation == 1 && proof.submissions_blocked && proof.mmio_drained && proof.irqs_drained);
		REQUIRE(r.blocked && p.retained_owned && disabled == 4 && kills == 3);
		REQUIRE(legacy_joins == 1 && timers == 1 && poll_stops == 1 && wakeups == 1 && completions == 1);
		REQUIRE(r.epoch.generation == 1 && !r.epoch.effect_consumed);
		REQUIRE(p.mhi_cntrl.pm_state == MHI_PM_LD_ERR_FATAL_DETECT);
		REQUIRE(channels[0].ccs == MHI_EV_CC_INVALID);
		if (!strcmp(argv[1], "repeat-before-effect")) {
			REQUIRE(!mhi_pci_recovery_quiesce(&p, &proof));
			REQUIRE(disabled == 4 && kills == 6);
		}
	}
	REQUIRE(spin_depth == 0 && !r.irq_lock.held);
	printf("PASS: actual device-facing quiescence %s\n", argv[1]);
	return 0;
}
