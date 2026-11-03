/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Jean Lucas <jean@4ray.co> */
/* Real policy/frame/action; physical MMIO/reset, CPU close and old-memory peers
 * remain explicit assumptions. No hardware qualification follows this test.
 */
typedef uint16_t u16;
#define PCI_COMMAND 4
#define PCI_COMMAND_MASTER 4
static unsigned config_reads, fresh_checks, closes;
static int pci_read_config_word(struct pci_dev *ep, int where, u16 *value)
{
	all_locked(); REQUIRE(ep == &endpoint && where == PCI_COMMAND);
	config_reads++;
	*value = is("handoff-master") ? PCI_COMMAND_MASTER : is("handoff-all-ones") ? UINT16_MAX : 0;
	return is("handoff-config-error") ? -EIO : 0;
}
static int mhi_pci_recovery_fresh_pbl(struct mhi_pci_device *owner)
{
	all_locked(); REQUIRE(owner == active_owner);
	fresh_checks++;
	return is("handoff-fresh-fails") ? -EIO : 0;
}
static int mhi_pci_recovery_close(struct mhi_pci_device *owner)
{
	REQUIRE(owner == active_owner && locks[4] && locks[5]);
	for (unsigned i = 0; i < 4; i++) REQUIRE(!locks[i]);
	closes++;
	if (is("close-fails")) return -EDEADLK;
	runtime.detached = runtime.blocked = true;
	runtime.epoch.phase = MHI_RECOVERY_UNAVAILABLE;
	owner->retained_owned = true;
	return 0;
}

/* ACTUAL_SHUTDOWN */

int main(int argc, char **argv)
{
	/* An opted-in recovery backend must never be selected for terminal shutdown. */
	operational_pmic_reset = true;
	struct mhi_device md = { .dev.registered = true };
	struct mhi_pci_device p = { .mhi_cntrl = { .cntrl_dev = &endpoint.dev,
		.mhi_dev = &md, .embedded_sbl = true, .recovery = &runtime, .mhi_ctxt = &md,
		.regs = endpoint_registers },
		.info = &mhi_embedded_sdx55_info, .pci_state = &endpoint,
		.recovery_result = -ENODATA, .recovery_abort_result = -ENODATA };
	int ret;
	REQUIRE(argc == 2); mode = argv[1]; active_owner = &p;
	bool handoff = !strncmp(mode + 9, "handoff", 7);
	endpoint.dev.driver = &mhi_pci_driver.driver; endpoint.dev.data = &p;
	endpoint.dev.parent = is("parent") ? &host : &root.dev;
	locks[4] = locks[5] = true;
	system_state = is("running") ? SYSTEM_RUNNING : is("suspend") ? SYSTEM_SUSPEND : SYSTEM_RESTART;
	REQUIRE(!mhi_recovery_init(&runtime.epoch, &endpoint.dev, &domain));
	runtime.context_generation = runtime.power_up_generation = p.recovery_start_generation = 1;
	runtime.core_registered = runtime.irqs_registered = true;
	if (is("initial-failed")) REQUIRE(!mhi_recovery_start_failed(&runtime.epoch, 1));
	if (is("new-starting") || is("new-failed") || handoff) {
		runtime.epoch.generation = 2; runtime.epoch.source_generation = 1;
		runtime.epoch.effect_consumed = runtime.epoch.dma_fenced = true;
		runtime.epoch.retirement_verified = runtime.epoch.old_retired = true;
		runtime.retired_generation = runtime.joined_generation = 1;
		p.recovery_handoff_generation = 2;
		runtime.witness = (struct mhi_recovery_witness) { .endpoint = &endpoint.dev,
			.domain = &domain, .source_generation = 1, .generation = 2,
			.reset_asserted = true, .reset_hold_complete = true, .link_restored = true,
			.master_clear = true, .pbl_fresh = true, .contexts_cleared = true, .callbacks_drained = true };
		runtime.blocked = p.retained_owned = true;
		if (handoff) {
			runtime.epoch.phase = MHI_RECOVERY_OLD_RETIRED;
			runtime.draining = runtime.users_drained = true;
			p.mhi_cntrl.mhi_ctxt = NULL; old_owners = 0;
			if (is("handoff-missing-witness")) runtime.witness.callbacks_drained = false;
			if (is("handoff-live-context")) p.mhi_cntrl.mhi_ctxt = &p;
			if (is("handoff-stale-source")) runtime.epoch.source_generation = 0;
		} else {
			runtime.context_generation = p.recovery_start_generation = 2;
			runtime.epoch.phase = MHI_RECOVERY_STARTING;
			if (is("new-failed")) REQUIRE(!mhi_recovery_start_failed(&runtime.epoch, 2));
		}
	}
	transaction_old_generation = runtime.context_generation;
	if (is("inactive-endpoint")) endpoint.dev.power.runtime_status = 1;
	if (is("no-runtime")) p.mhi_cntrl.recovery = NULL;
	if (is("consumed")) { runtime.epoch.phase = MHI_RECOVERY_UNAVAILABLE; runtime.epoch.effect_consumed = true; }
	ret = mhi_pci_recovery_shutdown(&p);
	bool early = is("running") || is("suspend") || is("atomic-context") ||
		is("irqs-disabled") || is("self-worker") || is("no-runtime");
	bool success = is("success") || is("duplicate") || is("initial-failed") ||
		is("new-starting") || is("new-failed") || is("handoff");
	if (early) REQUIRE(ret < 0 && !closes && !begins && !resets && !pm_gets && !runtime.detached);
	else {
		REQUIRE(closes == 1 && !joins && !retirements && !handbacks);
		REQUIRE(old_owners == (handoff ? 0u : 1u));
		REQUIRE(!!ret == !success);
		if (success || is("close-fails")) {
			REQUIRE(p.recovery_pm_held == 3 && !pm_puts && pm_gets == 3);
			if (handoff) REQUIRE(!begins && !resets && config_reads == 1 && fresh_checks == 1);
			else {
				REQUIRE(begins == 1 && resets == 1 && !aborts && controller_owned);
				REQUIRE(runtime.epoch.dma_fenced && !runtime.epoch.old_retired &&
					!runtime.witness.callbacks_drained);
				REQUIRE(runtime.epoch.generation == transaction_old_generation + 1);
			}
		}
		if (!is("close-fails")) REQUIRE(runtime.detached && runtime.blocked && p.retained_owned);
		if (is("duplicate") || is("cycle-fails") || is("missing-callback") || is("missing-attempt")) {
			unsigned saved_resets = resets, saved_begins = begins, saved_gets = pm_gets;
			REQUIRE(mhi_pci_recovery_shutdown(&p) < 0);
			REQUIRE(resets == saved_resets && begins == saved_begins && pm_gets == saved_gets);
		}
		if (is("handoff-missing-witness") || is("handoff-live-context") || is("handoff-stale-source"))
			REQUIRE(!config_reads && !fresh_checks && !begins && !resets);
		if (handoff) REQUIRE(!begins && !resets);
	}
	REQUIRE(locks[4] && locks[5]);
	for (unsigned i = 0; i < 4; i++) REQUIRE(!locks[i]);
	REQUIRE(!spin_owner);
	REQUIRE(!pmic_gets && !pmic_applies && !pmic_puts);
	printf("PASS: terminal stop %s\n", mode);
	return 0;
}
