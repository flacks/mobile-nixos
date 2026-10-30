/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Jean Lucas <jean@4ray.co> */
/* Appended to the actual BHI/core fixture. Physical and worker peers are
 * explicit assumptions, separately exercised by controller/drain suites.
 */
#define __maybe_unused
struct pci_dev { int unused; };
#define to_pci_dev(p) ((struct pci_dev *)(p))
struct mhi_pci_device {
	struct mhi_controller mhi_cntrl;
	bool retained_owned;
	u64 recovery_handoff_generation;
};
static unsigned owner_checks, old_joins, handoffs;
static int qcom_pcie_recovery_check(struct pci_dev *pci, struct iommu_domain *d, u64 generation)
{
	REQUIRE(pci == to_pci_dev(&endpoint) && d == &domain && generation == 2);
	REQUIRE(active->recovery->blocked && !active->recovery->irqs_enabled);
	owner_checks++;
	if (!strcmp(mode, "owner-precheck-fails") && owner_checks == 1) return -EIO;
	if (!strcmp(mode, "owner-postcheck-fails") && owner_checks == 2) return -EXDEV;
	return 0;
}
int mhi_recovery_drain_old_users(struct mhi_controller *c, u64 generation)
{
	struct mhi_recovery_runtime *r = c->recovery;
	REQUIRE(c == active && generation == 1 && owner_checks == 1);
	REQUIRE(!r->retire_lock.held && !spin_depth && !pm_depth);
	REQUIRE(mhi_recovery_can_return_buffer(&r->epoch, generation));
	REQUIRE(!r->epoch.retirement_verified && r->bhi.image && c->mhi_ctxt);
	old_joins++;
	if (!strcmp(mode, "owner-drain-fails")) return -EBUSY;
	r->draining = r->users_drained = true;
	if (strcmp(mode, "owner-missing-join-receipt")) r->joined_generation = generation;
	if (!strcmp(mode, "owner-bhi-inflight")) r->bhi.inflight = true;
	if (!strcmp(mode, "owner-context-release-refused")) r->bhi.generation = 0;
	return 0;
}
static int qcom_pcie_recovery_handoff(struct pci_dev *pci, struct iommu_domain *d, u64 generation)
{
	struct mhi_recovery_runtime *r = active->recovery;
	REQUIRE(pci == to_pci_dev(&endpoint) && d == &domain && generation == 2);
	REQUIRE(owner_checks == 2 && old_joins == 1 && r->epoch.old_retired);
	REQUIRE(r->retired_generation == 1 && !r->bhi.image && !r->bhi.bytes);
	REQUIRE(!active->mhi_ctxt && context_frees == 1 && frees == 1);
	handoffs++;
	return !strcmp(mode, "owner-handoff-fails") ? -EIO : 0;
}

/* ACTUAL_CONTROLLER_RETIRE */

int main(int argc, char **argv)
{
	struct mhi_recovery_runtime r = { .context_generation = 1, .request = request_hint };
	struct mhi_pci_device p = { .mhi_cntrl = { .recovery = &r,
		.mhi_dev = &controller_device, .cntrl_dev = &endpoint,
		.embedded_sbl = true, .ee = MHI_EE_PBL, .timeout_ms = 5,
		.fw_image = "test-signed-sbl", .edl_image = "unsupported-edl" },
		.retained_owned = true };
	struct mhi_controller *c = &p.mhi_cntrl;
	u64 expected = 1;
	int ret;
	REQUIRE(argc == 2); mode = argv[1]; active = c;
	REQUIRE(!mhi_recovery_init(&r.epoch, &endpoint, &domain));
	if (!strcmp(mode, "owner-ambiguous-bhi")) completion_status = 0;
	ret = mhi_load_image_bhi(c, firmware_bytes, sizeof(firmware_bytes));
	REQUIRE(ret == (!strcmp(mode, "owner-ambiguous-bhi") ? -ETIMEDOUT : 0));
	REQUIRE(r.bhi.image && live == 1 && !frees);
	c->mhi_ctxt = &domain;
	fence(c, false);
	r.witness = (struct mhi_recovery_witness) { .endpoint = &endpoint, .domain = &domain,
		.source_generation = 1, .generation = 2, .reset_asserted = true,
		.reset_hold_complete = true, .link_restored = true, .master_clear = true,
		.pbl_fresh = true, .contexts_cleared = true };
	if (!strcmp(mode, "owner-disabled")) c->recovery = NULL;
	if (!strcmp(mode, "owner-wrong-phase")) r.epoch.phase = MHI_RECOVERY_RESETTING;
	if (!strcmp(mode, "owner-stale-generation")) expected = 0;
	if (!strcmp(mode, "owner-not-owned")) p.retained_owned = false;
	ret = mhi_pci_recovery_retire(&p, expected);
	if (!strcmp(mode, "owner-success") || !strcmp(mode, "owner-duplicate") ||
	    !strcmp(mode, "owner-late-old-request") || !strcmp(mode, "owner-ambiguous-bhi")) {
		REQUIRE(!ret && handoffs == 1 && p.recovery_handoff_generation == 2);
		REQUIRE(r.epoch.phase == MHI_RECOVERY_OLD_RETIRED && r.epoch.old_retired);
		REQUIRE(p.retained_owned && r.blocked);
		REQUIRE(frees == 1 && !live && !r.bhi.image && !c->mhi_ctxt);
		if (!strcmp(mode, "owner-duplicate")) {
			REQUIRE(!mhi_pci_recovery_retire(&p, expected));
			REQUIRE(owner_checks == 2 && old_joins == 1 && handoffs == 1 && frees == 1);
		}
		if (!strcmp(mode, "owner-late-old-request")) {
			REQUIRE(!mhi_recovery_starting(&r.epoch));
			REQUIRE(!mhi_recovery_open_next(c));
			p.retained_owned = false;
			REQUIRE(mhi_pci_recovery_retire(&p, expected) == -ESTALE);
			REQUIRE(!r.blocked && !r.requested && r.context_generation == 2 && handoffs == 1);
		}
	} else {
		REQUIRE(ret < 0 && !p.recovery_handoff_generation);
		if (!strcmp(mode, "owner-handoff-fails")) {
			REQUIRE(handoffs == 1 && frees == 1 && r.epoch.phase == MHI_RECOVERY_UNAVAILABLE);
		} else {
			REQUIRE(!frees && !context_frees && live == 1 && r.bhi.image && c->mhi_ctxt);
			if (strcmp(mode, "owner-context-release-refused")) REQUIRE(!r.epoch.retirement_verified);
			else REQUIRE(r.epoch.retirement_verified && !r.epoch.old_retired);
		}
		if (!strcmp(mode, "owner-precheck-fails") || !strcmp(mode, "owner-drain-fails") ||
		    !strcmp(mode, "owner-missing-join-receipt") || !strcmp(mode, "owner-postcheck-fails") ||
		    !strcmp(mode, "owner-bhi-inflight") || !strcmp(mode, "owner-context-release-refused"))
			REQUIRE(r.epoch.phase == MHI_RECOVERY_UNAVAILABLE);
	}
	if (!strcmp(mode, "owner-disabled") || !strcmp(mode, "owner-wrong-phase") ||
	    !strcmp(mode, "owner-stale-generation") || !strcmp(mode, "owner-not-owned"))
		REQUIRE(!owner_checks && !old_joins && !handoffs);
	/* Restore only fault-injected fixture state for leak-free test cleanup.
	 * This is not a product retry or hardware fence observation.
	 */
	c->recovery = &r;
	if (r.bhi.image && !r.epoch.retirement_verified) r.epoch.phase = MHI_RECOVERY_DMA_FENCED;
	cleanup(c);
	REQUIRE(!live && !spin_depth && !pm_depth);
	printf("PASS: actual controller retirement %s\n", mode);
	return 0;
}
