/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Jean Lucas <jean@4ray.co> */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#define REQUIRE(v) do { if (!(v)) { fprintf(stderr, "failed:%d:%s\n", __LINE__, #v); exit(86); } } while (0)
#define EXPORT_SYMBOL_GPL(v)
#define READ_ONCE(v) (v)
#define WRITE_ONCE(v, x) ((v) = (x))
#define U64_MAX UINT64_MAX
#define spin_lock_irqsave(p, flags) do { (void)(p); (flags) = 0; } while (0)
#define spin_unlock_irqrestore(p, flags) do { (void)(p); (void)(flags); } while (0)
typedef uint64_t u64;
struct device { int unused; };
struct iommu_domain { int unused; };
struct mutex { int held; };
static void mutex_lock(struct mutex *m) { REQUIRE(!m->held); m->held = 1; }
static void mutex_unlock(struct mutex *m) { REQUIRE(m->held); m->held = 0; }
/* ACTUAL_POLICY_HEADER */
/* ACTUAL_POLICY */
typedef int spinlock_t;
typedef int wait_queue_head_t;
struct srcu_struct { int unused; };
struct mhi_controller;
struct mhi_device;
struct mhi_sfr;
/* ACTUAL_RUNTIME_HEADER */
static int srcu_read_lock(struct srcu_struct *s)
{ REQUIRE(s->unused >= 0); s->unused++; return 0; }
static void srcu_read_unlock(struct srcu_struct *s, int token)
{ REQUIRE(token == 0 && s->unused > 0); s->unused--; }

struct mhi_controller {
	struct mhi_recovery_runtime *recovery;
	struct device *cntrl_dev;
	void *mhi_ctxt, *bhi, *bhie, *fbc_image, *rddm_image;
	struct mhi_sfr *sfr;
};
static struct device endpoint;
static struct iommu_domain domain, foreign;
static struct iommu_domain *active_domain = &domain;
static struct mhi_controller *active_controller;
static int image_frees, context_frees, notifications, release_bhi_calls;
static bool bhi_refuses, late_detach;
static struct iommu_domain *iommu_get_domain_for_dev(struct device *d)
{
	REQUIRE(d == &endpoint);
	REQUIRE(!active_controller->recovery || active_controller->recovery->operations.unused > 0);
	return active_domain;
}
static void wake_up_all(int *event)
{
	(void)event;
	REQUIRE(!active_controller->mhi_ctxt && !active_controller->fbc_image &&
		!active_controller->rddm_image && !active_controller->sfr);
	notifications++;
}
static void mhi_free_bhie_table(struct mhi_controller *c, void *image)
{
	REQUIRE(image);
	REQUIRE(!c->recovery || c->recovery->operations.unused > 0);
	REQUIRE(!c->recovery || mhi_recovery_can_retire(&c->recovery->epoch, 1));
	image_frees++;
}
static void mhi_deinit_dev_ctxt(struct mhi_controller *c)
{
	REQUIRE(!c->recovery || mhi_recovery_can_retire(&c->recovery->epoch, 1));
	REQUIRE(!c->recovery || c->recovery->operations.unused > 0);
	REQUIRE(c->mhi_ctxt);
	context_frees++;
	c->mhi_ctxt = NULL;
	c->sfr = NULL;
}
int mhi_recovery_release_bhi(struct mhi_controller *c, u64 generation)
{
	REQUIRE(c->recovery->retire_lock.held && generation == 1);
	REQUIRE(mhi_recovery_can_retire(&c->recovery->epoch, generation));
	release_bhi_calls++;
	if (late_detach) c->recovery->detached = true;
	return bhi_refuses ? -EBUSY : 0;
}

/* ACTUAL_FUNCTIONS */

int main(int argc, char **argv)
{
	struct mhi_recovery_runtime r = { .context_generation = 1, .joined_generation = 1, .blocked = true,
		.draining = true, .users_drained = true };
	struct mhi_controller c = { .recovery = &r, .cntrl_dev = &endpoint,
		.mhi_ctxt = &endpoint, .fbc_image = &endpoint, .rddm_image = &endpoint };
	struct mhi_recovery_quiescence q = { .endpoint = &endpoint, .domain = &domain,
		.generation = 1, .submissions_blocked = true, .mmio_drained = true,
		.irqs_drained = true };
	struct mhi_recovery_witness proof = { .endpoint = &endpoint, .domain = &domain,
		.source_generation = 1, .generation = 2, .reset_asserted = true,
		.reset_hold_complete = true, .link_restored = true, .master_clear = true,
		.pbl_fresh = true, .contexts_cleared = true, .callbacks_drained = true };
	const char *name;
	int ret;
	REQUIRE(argc == 2);
	name = argv[1];
	active_controller = &c;
	bool empty = !strncmp(name, "empty-", 6);
	bool orphan = !strncmp(name, "orphan-", 7);
	if (empty || orphan) {
		c.mhi_ctxt = c.fbc_image = c.rddm_image = NULL;
		c.bhi = c.bhie = &endpoint;
		if (!strcmp(name, "orphan-sfr")) c.sfr = (struct mhi_sfr *)&endpoint;
		if (!strcmp(name, "orphan-fbc")) c.fbc_image = &endpoint;
		if (!strcmp(name, "orphan-rddm")) c.rddm_image = &endpoint;
		if (!strcmp(name, "orphan-bhi")) r.bhi.image = (struct image_info *)&endpoint;
		if (!strcmp(name, "orphan-inflight")) r.bhi.inflight = true;
	}
	REQUIRE(!mhi_recovery_init(&r.epoch, &endpoint, &domain));
	if (!strcmp(name, "legacy")) {
		c.recovery = NULL;
		mhi_unprepare_after_power_down(&c);
		REQUIRE(image_frees == 2 && context_frees == 1);
		return 0;
	}
	if (!strcmp(name, "public-owner-only")) {
		mhi_unprepare_after_power_down(&c);
		REQUIRE(image_frees == 0 && context_frees == 0 && notifications == 0);
		return 0;
	}
	REQUIRE(!mhi_recovery_admit(&r.epoch, 1));
	REQUIRE(!mhi_recovery_effect_begin(&r.epoch, &q));
	if (strcmp(name, "before-fence") && strcmp(name, "empty-before-fence"))
		REQUIRE(!mhi_recovery_record_dma_fence(&r.epoch, &proof));
	if (strcmp(name, "before-fence") && strcmp(name, "empty-before-fence") && strcmp(name, "buffer-fence-only"))
		REQUIRE(!mhi_recovery_fence_complete(&r.epoch, &proof));
	if (!strcmp(name, "irqs-active")) r.irqs_enabled = true;
	if (!strcmp(name, "unjoined-readers")) r.users_drained = false;
	if (!strcmp(name, "unjoined-worker")) r.joined_generation = 0;
	if (!strcmp(name, "wrong-domain")) active_domain = &foreign;
	if (!strcmp(name, "bhi-refuses")) bhi_refuses = true;
	if (!strcmp(name, "detached")) r.detached = true;
	if (!strcmp(name, "late-detach")) late_detach = true;
	ret = mhi_recovery_retire_contexts(&c, !strcmp(name, "stale-generation") ? 0 : 1);
	if (!strcmp(name, "qualified") || !strcmp(name, "duplicate")) {
		REQUIRE(ret == 0 && image_frees == 2 && context_frees == 1 && notifications == 1);
		REQUIRE(r.retired_generation == 1 && r.epoch.old_retired);
		if (!strcmp(name, "duplicate")) {
			REQUIRE(!mhi_recovery_retire_contexts(&c, 1));
			REQUIRE(image_frees == 2 && context_frees == 1 && notifications == 1);
		}
	} else if (empty && strcmp(name, "empty-before-fence")) {
		REQUIRE(!ret && !image_frees && !context_frees && notifications == 1);
		REQUIRE(r.retired_generation == 1 && r.epoch.old_retired && release_bhi_calls == 1);
		REQUIRE(!c.bhi && !c.bhie);
		if (!strcmp(name, "empty-duplicate")) {
			REQUIRE(!mhi_recovery_retire_contexts(&c, 1));
			REQUIRE(!image_frees && !context_frees && notifications == 1 && release_bhi_calls == 1);
		}
	} else {
		REQUIRE(ret < 0 && image_frees == 0 && context_frees == 0 && notifications == 0);
		REQUIRE(!r.epoch.old_retired && r.retired_generation == 0);
		if (orphan) {
			REQUIRE(ret == -EUCLEAN && !release_bhi_calls && c.bhi == &endpoint && c.bhie == &endpoint);
			if (!strcmp(name, "orphan-sfr")) REQUIRE(c.sfr == (struct mhi_sfr *)&endpoint);
			if (!strcmp(name, "orphan-fbc")) REQUIRE(c.fbc_image == &endpoint);
			if (!strcmp(name, "orphan-rddm")) REQUIRE(c.rddm_image == &endpoint);
			if (!strcmp(name, "orphan-bhi")) REQUIRE(r.bhi.image == (struct image_info *)&endpoint);
			if (!strcmp(name, "orphan-inflight")) REQUIRE(r.bhi.inflight);
		}
	}
	REQUIRE(!r.retire_lock.held && !r.operations.unused);
	printf("PASS: actual shared-context retirement %s\n", name);
	return 0;
}
