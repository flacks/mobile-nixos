/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Jean Lucas <jean@4ray.co> */
/* Appended to actual frame/policy code. Hardware, quiesce and old memory peers
 * are explicit assumptions, independently covered by their dedicated suites.
 */
static struct mhi_pci_device *active_owner;
static unsigned resets, begins, aborts, joins, retirements, handbacks;
static unsigned old_owners = 1;
static bool controller_owned;
static u64 transaction_old_generation=1;
static bool operational_pmic_reset;
struct instantnoodle_sdx55_reset { unsigned unused; };
static struct instantnoodle_sdx55_reset pmic_token;
static unsigned pmic_gets, pmic_applies, pmic_puts;
static bool pmic_reserved;
static int instantnoodle_sdx55_reset_get(struct pci_dev *ep, u64 source, u64 target,
				struct instantnoodle_sdx55_reset **out)
{
	all_locked(); REQUIRE(operational_pmic_reset && ep == &endpoint);
	REQUIRE(source == transaction_old_generation && target == source + 1 && old_owners == 1);
	REQUIRE(!resets && !begins && !pmic_reserved);
	pmic_gets++; *out = NULL;
	if (is("pmic-get-fails")) return -EBUSY;
	if (is("pmic-empty-get")) return 0;
	pmic_reserved = true; *out = &pmic_token; return 0;
}
static int instantnoodle_sdx55_reset_apply(struct instantnoodle_sdx55_reset *token,
					struct pci_dev *ep, u64 source, u64 target)
{
	struct mhi_recovery_runtime *r = active_owner->mhi_cntrl.recovery;
	all_locked(); REQUIRE(token == &pmic_token && pmic_reserved && controller_owned);
	REQUIRE(ep == &endpoint && source == transaction_old_generation && target == source + 1);
	REQUIRE(r->epoch.effect_consumed && r->epoch.phase == MHI_RECOVERY_RESETTING && old_owners == 1);
	pmic_applies++; return is("pmic-effect-fails") ? -EIO : 0;
}
static int instantnoodle_sdx55_reset_put(struct instantnoodle_sdx55_reset *token)
{
	all_locked(); REQUIRE(token == &pmic_token && pmic_reserved);
	pmic_reserved = false; pmic_puts++; return 0;
}
/* MMIO/delay are the external leaves: execute the real callback and policy.
 * A missing/late SoC reset, a wrapper that drops it, or an early memory free
 * must fail before the simulated PCIe cycle can report success.
 */
#define PCI_VENDOR_ID 0
/* ACTUAL_ENDPOINT_RESET_CONSTANTS */
typedef uint32_t u32;
static unsigned char endpoint_registers[4096];
static unsigned soc_resets, reset_flushes, reset_waits;
static bool *controller_attempt;
static void custom_reset(struct mhi_controller *c) { (void)c; abort(); }
static int pci_read_config_dword(struct pci_dev *ep, unsigned offset, uint32_t *value)
{
	all_locked(); REQUIRE(ep == &endpoint && offset == PCI_VENDOR_ID);
	*value = is("offline-endpoint") ? UINT32_MAX :
		is("foreign-endpoint") ? 0x123417cb : 0x030617cb;
	return is("config-unavailable") ? -EIO : 0;
}
static void writel(uint32_t value, void *address)
{
	struct mhi_recovery_runtime *r = active_owner->mhi_cntrl.recovery;
	all_locked(); REQUIRE(!spin_owner && controller_attempt && *controller_attempt);
	REQUIRE(r->blocked && active_owner->retained_owned && !r->irqs_enabled);
	REQUIRE(r->epoch.effect_consumed && r->epoch.phase == MHI_RECOVERY_RESETTING);
	REQUIRE(r->epoch.source_generation == transaction_old_generation);
	REQUIRE(r->epoch.generation == transaction_old_generation + 1);
	REQUIRE(old_owners == 1 && !retirements && !resets && !soc_resets && !reset_waits);
	REQUIRE(value == 1 && address == endpoint_registers + 0xb0);
	soc_resets++;
}
static uint32_t readl(void *address)
{
	all_locked(); REQUIRE(!spin_owner && controller_attempt && *controller_attempt);
	REQUIRE(address == endpoint_registers + 0xb0 && soc_resets == 1);
	REQUIRE(!reset_flushes && !reset_waits && !resets && old_owners == 1);
	reset_flushes++;
	return is("reset-readback-offline") ? UINT32_MAX :
		is("reset-readback-zero") ? 0 : 1;
}
static void msleep(unsigned milliseconds)
{
	all_locked(); REQUIRE(!spin_owner && milliseconds == 2000);
	REQUIRE(soc_resets == 1 && reset_flushes == 1 && !reset_waits && !resets && old_owners == 1);
	reset_waits++;
}
static int mhi_pci_recovery_owner_check(struct mhi_pci_device *p)
{ all_locked(); REQUIRE(p==active_owner); return is("owner-refuses") ? -EXDEV : 0; }
static struct work_struct *current_work(void)
{ return is("self-worker") ? &active_owner->mhi_cntrl.st_worker : NULL; }
static int mhi_pci_recovery_quiesce(struct mhi_pci_device *p,
				   struct mhi_recovery_quiescence *proof)
{
	struct mhi_recovery_runtime *r = p->mhi_cntrl.recovery;
	all_locked(); REQUIRE(r->epoch.phase == MHI_RECOVERY_QUIESCING);
	REQUIRE(pm_gets - pm_puts == 3 && disables - enables == 3 && old_owners == 1);
	r->blocked = p->retained_owned = true;
	r->irqs_enabled = false;
	if (is("quiesce-fails") || is("repeat-quiesce") || is("pmic-quiesce-fails")) return -EIO;
	*proof = (struct mhi_recovery_quiescence) { .endpoint = &endpoint.dev,
		.domain = &domain, .generation = r->context_generation,
		.submissions_blocked = true, .mmio_drained = true, .irqs_drained = true };
	return 0;
}
int qcom_pcie_recovery_begin(struct pci_dev *ep, struct iommu_domain *d, u64 generation,
			   int (*before_effect)(void *), void (*apply_effect)(void *),
			   int (*offline_effect)(void *),
			   void *opaque, bool *attempted)
{
	struct mhi_recovery_runtime *r = active_owner->mhi_cntrl.recovery;
	int ret;
	all_locked(); REQUIRE(ep == &endpoint && d == &domain && generation == transaction_old_generation + 1);
	REQUIRE((offline_effect != NULL) == pmic_reserved);
	REQUIRE(r->blocked && active_owner->retained_owned && !r->irqs_enabled);
	begins++; *attempted = false;
	controller_attempt = attempted;
	if (is("controller-refuses") || is("repeat-pre-effect") || is("current-repeat-pre-effect") ||
	    is("pmic-controller-refuses")) return -EINVAL;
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
	REQUIRE(!soc_resets && !reset_flushes && !reset_waits);
	apply_effect(opaque);
	if (is("offline-endpoint") || is("config-unavailable") || pmic_reserved)
		REQUIRE(!soc_resets && !reset_flushes && !reset_waits);
	else
		REQUIRE(soc_resets == 1 && reset_flushes == 1 && reset_waits == 1);
	if (is("duplicate-before-effect")) {
		REQUIRE(before_effect(opaque) == -ESTALE);
		REQUIRE(r->epoch.generation == generation);
	}
	REQUIRE(r->epoch.effect_consumed && r->epoch.generation == generation);
	REQUIRE(r->epoch.phase == MHI_RECOVERY_RESETTING && old_owners == 1);
	controller_owned = true;
	if (is("missing-attempt")) { *attempted = false; return 0; }
	*attempted = true; resets++;
	if (offline_effect) return offline_effect(opaque);
	return is("cycle-fails") || is("abort-fails") || is("repeat-consumed") || is("current-repeat-consumed") ? -ETIMEDOUT : 0;
}
int qcom_pcie_recovery_check(struct pci_dev *ep, struct iommu_domain *d, u64 generation)
{
	all_locked(); REQUIRE(ep == &endpoint && d == &domain && generation == transaction_old_generation + 1);
	REQUIRE(controller_owned);
	return 0;
}
int qcom_pcie_recovery_abort(struct pci_dev *ep, u64 generation)
{
	all_locked(); REQUIRE(ep == &endpoint && generation == transaction_old_generation + 1 && controller_owned);
	aborts++;
	return is("abort-fails") ? -EIO : 0;
}
static int mhi_pci_recovery_dma_fence(struct mhi_pci_device *p)
{
	struct mhi_recovery_runtime *r = p->mhi_cntrl.recovery;
	all_locked(); REQUIRE(controller_owned && resets == 1);
	REQUIRE(r->epoch.effect_consumed && r->epoch.phase == MHI_RECOVERY_RESETTING);
	REQUIRE(old_owners == 1);
	if (is("dma-fence-fails") || is("pmic-fence-fails")) return -EIO;
	r->witness = (struct mhi_recovery_witness) { .endpoint = &endpoint.dev,
		.domain = &domain, .source_generation = transaction_old_generation, .generation = transaction_old_generation + 1,
		.reset_asserted = true, .reset_hold_complete = true, .link_restored = true,
		.master_clear = true, .pbl_fresh = true, .contexts_cleared = true };
	return mhi_recovery_record_dma_fence(&r->epoch, &r->witness);
}
int mhi_recovery_drain_old_users(struct mhi_controller *c, u64 generation)
{
	struct mhi_recovery_runtime *r = c->recovery;
	all_locked(); REQUIRE(generation == transaction_old_generation && old_owners == 1);
	REQUIRE(mhi_recovery_can_return_buffer(&r->epoch, generation));
	joins++;
	if (is("drain-fails")) return -EBUSY;
	r->draining = r->users_drained = true;
	r->joined_generation = generation;
	r->bhi.inflight = false;
	return 0;
}
int mhi_recovery_retire_contexts(struct mhi_controller *c, u64 generation)
{
	struct mhi_recovery_runtime *r = c->recovery;
	all_locked(); REQUIRE(r->joined_generation == generation && old_owners == 1);
	REQUIRE(mhi_recovery_can_retire(&r->epoch, generation));
	if (is("context-release-refuses")) return -ESTALE;
	r->bhi.image = NULL; r->bhi.bytes = 0;
	old_owners--; retirements++;
	REQUIRE(!mhi_recovery_retired(&r->epoch));
	r->retired_generation = generation;
	return 0;
}
int qcom_pcie_recovery_handoff(struct pci_dev *ep, u64 generation)
{
	struct mhi_recovery_runtime *r = active_owner->mhi_cntrl.recovery;
	all_locked(); REQUIRE(ep == &endpoint && generation == transaction_old_generation + 1 && controller_owned);
	REQUIRE(!old_owners && r->epoch.old_retired && r->retired_generation == transaction_old_generation);
	handbacks++;
	if (is("handoff-fails")) return -EIO;
	controller_owned = false;
	return 0;
}

/* ACTUAL_BEFORE_EFFECT */
/* ACTUAL_APPLY_EFFECT */
/* ACTUAL_OFFLINE_EFFECT */
/* ACTUAL_RETIRE */
/* ACTUAL_ACTION */

int main(int argc, char **argv)
{
	struct mhi_device md = { .dev.registered = true };
	struct mhi_pci_device p = { .mhi_cntrl = { .cntrl_dev = &endpoint.dev,
		.mhi_dev = &md, .embedded_sbl = true, .recovery = &runtime,
		.regs = endpoint_registers },
		.info = &mhi_embedded_sdx55_info, .pci_state = &endpoint,
		.recovery_result = -ENODATA, .recovery_abort_result = -ENODATA };
	u64 generation = 1;
	int ret;
	REQUIRE(argc == 2); mode = argv[1]; active_owner = &p;
	operational_pmic_reset = !strncmp(mode, "pmic-", 5);
	endpoint.dev.driver = &mhi_pci_driver.driver; endpoint.dev.data = &p;
	REQUIRE(!mhi_recovery_init(&runtime.epoch, &endpoint.dev, &domain));
	runtime.context_generation = 1;
	if (is("disabled")) p.mhi_cntrl.recovery = NULL;
	if (is("no-registers")) p.mhi_cntrl.regs = NULL;
	if (is("custom-reset")) p.mhi_cntrl.reset = custom_reset;
	if (is("stale-generation")) generation = 0;
	if (is("unavailable")) runtime.epoch.phase = MHI_RECOVERY_UNAVAILABLE;
	if (is("busy-phase")) runtime.epoch.phase = MHI_RECOVERY_STARTING;
	if (is("max-generation")) runtime.context_generation = runtime.epoch.generation = generation = U64_MAX;
	bool current_case=!strncmp(mode,"current-",8);
	bool current_bad=false;
	if(current_case){
		generation=runtime.context_generation=runtime.epoch.generation=2;
		runtime.epoch.source_generation=runtime.retired_generation=runtime.joined_generation=1;
		runtime.epoch.phase=MHI_RECOVERY_STARTING;
		runtime.epoch.effect_consumed=runtime.epoch.dma_fenced=runtime.epoch.retirement_verified=runtime.epoch.old_retired=true;
		runtime.core_registered=runtime.irqs_registered=true;
		runtime.blocked=runtime.requested=p.retained_owned=true;
		runtime.power_up_generation=p.recovery_start_generation=p.recovery_handoff_generation=2;
		runtime.witness=(struct mhi_recovery_witness){.endpoint=&endpoint.dev,.domain=&domain,
			.generation=2,.source_generation=1,.reset_asserted=true,.reset_hold_complete=true,
			.link_restored=true,.master_clear=true,.pbl_fresh=true,.contexts_cleared=true,.callbacks_drained=true};
		if(is("current-failed")||is("current-repeat-pre-effect"))REQUIRE(!mhi_recovery_start_failed(&runtime.epoch,2));
		if(is("current-unclaimed"))runtime.power_up_generation=0;
		if(is("current-prior-claim"))runtime.power_up_generation=1;
		if(is("current-bhi")||is("current-stale-bhi")){
			runtime.bhi.image=(void*)&p;runtime.bhi.inflight=true;
			runtime.bhi.generation=is("current-bhi")?2:1;
			if(is("current-stale-bhi"))current_bad=true;
		}
		if(is("current-not-opened")||is("current-forged-failed")){
			runtime.context_generation=generation=1;current_bad=true;
			if(is("current-forged-failed"))runtime.epoch.phase=MHI_RECOVERY_START_FAILED;
		}
		if(is("current-missing-decision")){p.recovery_start_generation=0;current_bad=true;}
		if(is("current-missing-handback")){p.recovery_handoff_generation=0;current_bad=true;}
		if(is("current-missing-join")){runtime.joined_generation=0;current_bad=true;}
		if(is("current-missing-retirement")){runtime.retired_generation=0;current_bad=true;}
		if(is("current-incomplete-witness")){runtime.witness.callbacks_drained=false;current_bad=true;}
		if(is("current-foreign-witness")){runtime.witness.domain=&foreign;current_bad=true;}
		if(is("current-unavailable")){runtime.epoch.phase=MHI_RECOVERY_UNAVAILABLE;current_bad=true;}
	}
	transaction_old_generation=generation;
	if(current_bad){
		struct mhi_recovery_epoch before=runtime.epoch;
		REQUIRE(mhi_pci_recovery_run(&p,generation)<0);
		REQUIRE(!resets&&!begins&&!aborts&&!retirements&&!pm_gets&&!p.recovery_pm_held);
		REQUIRE(!memcmp(&before,&runtime.epoch,sizeof(before))&&old_owners==1);
		return 0;
	}
	ret = mhi_pci_recovery_run(&p, generation);
	bool successful = is("success") || is("pmic-success") || is("pmic-duplicate") || is("reset-readback-zero") || is("reset-readback-offline") || is("duplicate-completed") || is("late-old-request") || is("duplicate-before-effect") || is("offline-endpoint") || is("config-unavailable") || (current_case&&!is("current-repeat-pre-effect")&&!is("current-repeat-consumed"));
	if (successful) {
		REQUIRE(!ret && resets == 1 && begins == 1 && !aborts);
		REQUIRE(retirements == 1 && handbacks == 1 && !old_owners && !controller_owned);
		REQUIRE(runtime.epoch.phase == MHI_RECOVERY_OLD_RETIRED && p.recovery_handoff_generation == transaction_old_generation + 1);
		REQUIRE(!p.recovery_result && p.recovery_attempted && !p.recovery_pm_held);
		baseline();
		if (is("duplicate-completed") || is("pmic-duplicate")) {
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
			is("atomic-context") || is("irqs-disabled") || is("owner-refuses") ||
			is("unavailable") || is("busy-phase") || is("lock-endpoint") || is("max-generation") ||
			is("pmic-get-fails") || is("pmic-empty-get");
		if (preflight) {
			REQUIRE(!resets && !begins && !aborts && p.recovery_result == -ENODATA);
			REQUIRE(old_owners == 1 && !p.recovery_pm_held); baseline();
		} else {
			REQUIRE(p.recovery_result == ret && p.recovery_pm_held == 3 && p.recovery_pm_disabled == 3);
			REQUIRE(pm_gets == 3 && !pm_puts && disables == 3 && !enables && dev_gets == 3 && !dev_puts);
			if (is("handoff-fails")) REQUIRE(!old_owners && retirements == 1);
			else REQUIRE(old_owners == 1 && !retirements);
			bool no_effect = is("quiesce-fails") || is("controller-refuses") ||
				is("pmic-quiesce-fails") || is("pmic-controller-refuses") ||
				is("callback-refuses") || is("callback-irqs") || is("callback-owner") ||
				is("foreign-endpoint") || is("no-registers") || is("custom-reset") ||
				is("repeat-pre-effect") || is("repeat-quiesce") || is("current-repeat-pre-effect");
			if (no_effect) REQUIRE(!resets && !soc_resets && !reset_waits && !aborts && !runtime.epoch.effect_consumed && runtime.epoch.phase == (current_case?MHI_RECOVERY_START_FAILED:MHI_RECOVERY_BOOTING));
			else REQUIRE(runtime.epoch.phase == MHI_RECOVERY_UNAVAILABLE);
			if (is("missing-callback")) REQUIRE(!runtime.epoch.effect_consumed && resets == 1 && aborts == 1);
			if (is("missing-attempt")) REQUIRE(runtime.epoch.effect_consumed && !resets && aborts == 1);
			if (is("abort-fails")) REQUIRE(ret == -ETIMEDOUT && p.recovery_abort_result == -EIO);
			if (is("repeat-pre-effect") || is("repeat-quiesce") || is("current-repeat-pre-effect")) {
				injecting = false;
				REQUIRE(!mhi_pci_recovery_run(&p, generation));
				REQUIRE(resets == 1 && pm_gets == 3 && disables == 3 && !old_owners); baseline();
			}
			if (is("repeat-consumed") || is("current-repeat-consumed")) {
				injecting = false;
				REQUIRE(mhi_pci_recovery_run(&p, generation) == -ESHUTDOWN);
				REQUIRE(resets == 1 && begins == 1 && pm_gets == 3 && p.recovery_pm_held == 3);
			}
		}
	}
	for (unsigned i = 0; i < 6; i++) REQUIRE(!locks[i]);
	if (operational_pmic_reset) {
		REQUIRE(pmic_gets == 1 && !pmic_reserved && !soc_resets && !reset_flushes && !reset_waits);
		REQUIRE(pmic_puts == (is("pmic-get-fails") || is("pmic-empty-get") ? 0u : 1u));
		REQUIRE(pmic_applies == (is("pmic-get-fails") || is("pmic-empty-get") || is("pmic-quiesce-fails") ||
			is("pmic-controller-refuses") ? 0u : 1u));
	}
	REQUIRE(!spin_owner);
	printf("PASS: actual recovery action %s\n", mode);
	return 0;
}
