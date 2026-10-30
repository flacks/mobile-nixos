/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Jean Lucas <jean@4ray.co> */
/* Appended to actual frame/policy code. Hardware, quiesce and old memory peers
 * are explicit assumptions, independently covered by their dedicated suites.
 */
static struct mhi_pci_device *active_owner;
static unsigned resets, begins, aborts, joins, retirements, handbacks;
static unsigned old_owners = 1;
static bool controller_owned;
static struct work_struct *current_work(void)
{ return is("self-worker") ? &active_owner->mhi_cntrl.st_worker : NULL; }
static int mhi_pci_recovery_quiesce(struct mhi_pci_device *p,
				   struct mhi_recovery_quiescence *proof)
{
	struct mhi_recovery_runtime *r = p->mhi_cntrl.recovery;
	all_locked(); REQUIRE(r->epoch.phase == MHI_RECOVERY_QUIESCING);
	REQUIRE(pm_gets == 3 && disables == 3 && old_owners == 1);
	r->blocked = p->retained_owned = true;
	r->irqs_enabled = false;
	if (is("quiesce-fails") || is("repeat-quiesce")) return -EIO;
	*proof = (struct mhi_recovery_quiescence) { .endpoint = &endpoint.dev,
		.domain = &domain, .generation = r->context_generation,
		.submissions_blocked = true, .mmio_drained = true, .irqs_drained = true };
	return 0;
}
int qcom_pcie_recovery_begin(struct pci_dev *ep, struct iommu_domain *d, u64 generation,
			   int (*before_effect)(void *), void *opaque, bool *attempted)
{
	struct mhi_recovery_runtime *r = active_owner->mhi_cntrl.recovery;
	int ret;
	all_locked(); REQUIRE(ep == &endpoint && d == &domain && generation == 2);
	REQUIRE(r->blocked && active_owner->retained_owned && !r->irqs_enabled);
	begins++; *attempted = false;
	if (is("controller-refuses") || is("repeat-pre-effect")) return -EINVAL;
	if (is("missing-callback")) {
		controller_owned = *attempted = true; resets++;
		return 0;
	}
	if (is("callback-refuses"))
		((struct mhi_pci_recovery_effect *)opaque)->quiescence.generation = 0;
	if (is("callback-irqs")) r->irqs_enabled = true;
	if (is("callback-owner")) active_owner->retained_owned = false;
	ret = before_effect(opaque);
	if (ret) return ret;
	if (is("duplicate-before-effect")) {
		REQUIRE(before_effect(opaque) == -ESTALE);
		REQUIRE(r->epoch.generation == generation);
	}
	REQUIRE(r->epoch.effect_consumed && r->epoch.generation == generation);
	REQUIRE(r->epoch.phase == MHI_RECOVERY_RESETTING && old_owners == 1);
	controller_owned = true;
	if (is("missing-attempt")) return 0;
	*attempted = true; resets++;
	return is("cycle-fails") || is("abort-fails") || is("repeat-consumed") ? -ETIMEDOUT : 0;
}
int qcom_pcie_recovery_check(struct pci_dev *ep, struct iommu_domain *d, u64 generation)
{
	all_locked(); REQUIRE(ep == &endpoint && d == &domain && generation == 2);
	REQUIRE(controller_owned);
	return 0;
}
int qcom_pcie_recovery_abort(struct pci_dev *ep, u64 generation)
{
	all_locked(); REQUIRE(ep == &endpoint && generation == 2 && controller_owned);
	aborts++;
	return is("abort-fails") ? -EIO : 0;
}
static int mhi_pci_recovery_dma_fence(struct mhi_pci_device *p)
{
	struct mhi_recovery_runtime *r = p->mhi_cntrl.recovery;
	all_locked(); REQUIRE(controller_owned && resets == 1);
	REQUIRE(r->epoch.effect_consumed && r->epoch.phase == MHI_RECOVERY_RESETTING);
	REQUIRE(old_owners == 1);
	if (is("dma-fence-fails")) return -EIO;
	r->witness = (struct mhi_recovery_witness) { .endpoint = &endpoint.dev,
		.domain = &domain, .source_generation = 1, .generation = 2,
		.reset_asserted = true, .reset_hold_complete = true, .link_restored = true,
		.master_clear = true, .pbl_fresh = true, .contexts_cleared = true };
	return mhi_recovery_record_dma_fence(&r->epoch, &r->witness);
}
int mhi_recovery_drain_old_users(struct mhi_controller *c, u64 generation)
{
	struct mhi_recovery_runtime *r = c->recovery;
	all_locked(); REQUIRE(generation == 1 && old_owners == 1);
	REQUIRE(mhi_recovery_can_return_buffer(&r->epoch, generation));
	joins++;
	if (is("drain-fails")) return -EBUSY;
	r->draining = r->users_drained = true;
	r->joined_generation = generation;
	return 0;
}
int mhi_recovery_retire_contexts(struct mhi_controller *c, u64 generation)
{
	struct mhi_recovery_runtime *r = c->recovery;
	all_locked(); REQUIRE(r->joined_generation == generation && old_owners == 1);
	REQUIRE(mhi_recovery_can_retire(&r->epoch, generation));
	if (is("context-release-refuses")) return -ESTALE;
	old_owners--; retirements++;
	REQUIRE(!mhi_recovery_retired(&r->epoch));
	r->retired_generation = generation;
	return 0;
}
int qcom_pcie_recovery_handoff(struct pci_dev *ep, u64 generation)
{
	struct mhi_recovery_runtime *r = active_owner->mhi_cntrl.recovery;
	all_locked(); REQUIRE(ep == &endpoint && generation == 2 && controller_owned);
	REQUIRE(!old_owners && r->epoch.old_retired && r->retired_generation == 1);
	handbacks++;
	if (is("handoff-fails")) return -EIO;
	controller_owned = false;
	return 0;
}

/* ACTUAL_BEFORE_EFFECT */
/* ACTUAL_RETIRE */
/* ACTUAL_ACTION */

int main(int argc, char **argv)
{
	struct mhi_device md = { .dev.registered = true };
	struct mhi_pci_device p = { .mhi_cntrl = { .cntrl_dev = &endpoint.dev,
		.mhi_dev = &md, .embedded_sbl = true, .recovery = &runtime },
		.info = &mhi_embedded_sdx55_info, .pci_state = &endpoint,
		.recovery_result = -ENODATA, .recovery_abort_result = -ENODATA };
	u64 generation = 1;
	int ret;
	REQUIRE(argc == 2); mode = argv[1]; active_owner = &p;
	endpoint.dev.driver = &mhi_pci_driver.driver; endpoint.dev.data = &p;
	REQUIRE(!mhi_recovery_init(&runtime.epoch, &endpoint.dev, &domain));
	runtime.context_generation = 1;
	if (is("disabled")) p.mhi_cntrl.recovery = NULL;
	if (is("stale-generation")) generation = 0;
	if (is("unavailable")) runtime.epoch.phase = MHI_RECOVERY_UNAVAILABLE;
	if (is("busy-phase")) runtime.epoch.phase = MHI_RECOVERY_STARTING;
	if (is("max-generation")) runtime.context_generation = runtime.epoch.generation = generation = U64_MAX;
	ret = mhi_pci_recovery_run(&p, generation);
	bool successful = is("success") || is("duplicate-completed") || is("late-old-request") || is("duplicate-before-effect");
	if (successful) {
		REQUIRE(!ret && resets == 1 && begins == 1 && !aborts);
		REQUIRE(retirements == 1 && handbacks == 1 && !old_owners && !controller_owned);
		REQUIRE(runtime.epoch.phase == MHI_RECOVERY_OLD_RETIRED && p.recovery_handoff_generation == 2);
		REQUIRE(!p.recovery_result && p.recovery_attempted && !p.recovery_pm_held);
		baseline();
		if (is("duplicate-completed")) {
			REQUIRE(!mhi_pci_recovery_run(&p, generation));
			REQUIRE(resets == 1 && begins == 1 && pm_gets == 3 && !old_owners);
		}
		if (is("late-old-request")) {
			runtime.context_generation = 2; runtime.blocked = p.retained_owned = false;
			REQUIRE(!mhi_recovery_starting(&runtime.epoch));
			REQUIRE(!mhi_recovery_transport_ready(&runtime.epoch, 2));
			old_owners = 1; /* stand-in for the new generation's allocation */
			REQUIRE(mhi_pci_recovery_run(&p, 1) == -ESTALE);
			REQUIRE(!runtime.blocked && !p.recovery_result && old_owners == 1 && resets == 1);
		}
	} else {
		REQUIRE(ret < 0);
		bool preflight = is("disabled") || is("stale-generation") || is("self-worker") ||
			is("atomic-context") || is("irqs-disabled") ||
			is("unavailable") || is("busy-phase") || is("lock-endpoint") || is("max-generation");
		if (preflight) {
			REQUIRE(!resets && !begins && !aborts && p.recovery_result == -ENODATA);
			REQUIRE(old_owners == 1 && !p.recovery_pm_held); baseline();
		} else {
			REQUIRE(p.recovery_result == ret && p.recovery_pm_held == 3 && p.recovery_pm_disabled == 3);
			REQUIRE(pm_gets == 3 && !pm_puts && disables == 3 && !enables && dev_gets == 3 && !dev_puts);
			if (is("handoff-fails")) REQUIRE(!old_owners && retirements == 1);
			else REQUIRE(old_owners == 1 && !retirements);
			bool no_effect = is("quiesce-fails") || is("controller-refuses") ||
				is("callback-refuses") || is("callback-irqs") || is("callback-owner") ||
				is("repeat-pre-effect") || is("repeat-quiesce");
			if (no_effect) REQUIRE(!resets && !aborts && !runtime.epoch.effect_consumed && runtime.epoch.phase == MHI_RECOVERY_BOOTING);
			else REQUIRE(runtime.epoch.phase == MHI_RECOVERY_UNAVAILABLE);
			if (is("missing-callback")) REQUIRE(!runtime.epoch.effect_consumed && resets == 1 && aborts == 1);
			if (is("missing-attempt")) REQUIRE(runtime.epoch.effect_consumed && !resets && aborts == 1);
			if (is("abort-fails")) REQUIRE(ret == -ETIMEDOUT && p.recovery_abort_result == -EIO);
			if (is("repeat-pre-effect") || is("repeat-quiesce")) {
				injecting = false;
				REQUIRE(!mhi_pci_recovery_run(&p, 1));
				REQUIRE(resets == 1 && pm_gets == 3 && disables == 3 && !old_owners); baseline();
			}
			if (is("repeat-consumed")) {
				injecting = false;
				REQUIRE(mhi_pci_recovery_run(&p, 1) == -ESHUTDOWN);
				REQUIRE(resets == 1 && begins == 1 && pm_gets == 3 && p.recovery_pm_held == 3);
			}
		}
	}
	for (unsigned i = 0; i < 6; i++) REQUIRE(!locks[i]);
	REQUIRE(!spin_owner);
	printf("PASS: actual recovery action %s\n", mode);
	return 0;
}
