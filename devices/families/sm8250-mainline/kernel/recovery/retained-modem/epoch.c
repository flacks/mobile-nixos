/* SPDX-License-Identifier: GPL-2.0-only */
/* Actual recovery policy code, with no hardware-safety claim from these peers. */
#include <assert.h>
#include <errno.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <linux/mhi-recovery.h>

struct device { unsigned int identity; };
struct iommu_domain { unsigned int identity; };
static struct device endpoint, other_endpoint;
static struct iommu_domain domain, other_domain;
static unsigned int cases;

static void initial(struct mhi_recovery_epoch *epoch)
{
	assert(mhi_recovery_init(epoch, &endpoint, &domain) == 0);
	assert(epoch->generation == 1);
	assert(epoch->phase == MHI_RECOVERY_BOOTING);
	assert(!mhi_recovery_can_retire(epoch, 1));
	assert(mhi_recovery_transport_ready(epoch, 1) == 0);
}

static struct mhi_recovery_quiescence quiet(u64 generation)
{
	return (struct mhi_recovery_quiescence) {
		.generation = generation,
		.endpoint = &endpoint,
		.domain = &domain,
		.submissions_blocked = true,
		.mmio_drained = true,
		.irqs_drained = true,
	};
}

static int complete_fence(struct mhi_recovery_epoch *epoch,
			  const struct mhi_recovery_witness *proof)
{
	int ret = mhi_recovery_record_dma_fence(epoch, proof);

	if (ret)
		return ret;
	return mhi_recovery_fence_complete(epoch, proof);
}

static struct mhi_recovery_witness fence(u64 old, u64 current)
{
	return (struct mhi_recovery_witness) {
		.source_generation = old,
		.generation = current,
		.endpoint = &endpoint,
		.domain = &domain,
		.reset_asserted = true,
		.reset_hold_complete = true,
		.link_restored = true,
		.master_clear = true,
		.pbl_fresh = true,
		.contexts_cleared = true,
		.callbacks_drained = true,
	};
}

static void admitted(struct mhi_recovery_epoch *epoch)
{
	initial(epoch);
	assert(mhi_recovery_admit(epoch, 1) == 0);
	assert(epoch->generation == 1 && epoch->source_generation == 1);
	assert(epoch->phase == MHI_RECOVERY_QUIESCING);
	assert(!epoch->effect_consumed);
}

static void attempted(struct mhi_recovery_epoch *epoch)
{
	struct mhi_recovery_quiescence proof = quiet(1);

	admitted(epoch);
	assert(mhi_recovery_effect_begin(epoch, &proof) == 0);
	assert(epoch->generation == 2 && epoch->source_generation == 1);
	assert(epoch->phase == MHI_RECOVERY_RESETTING && epoch->effect_consumed);
	assert(!mhi_recovery_can_retire(epoch, 1));
}

static void test_admission_and_replay(void)
{
	struct mhi_recovery_epoch epoch;
	struct mhi_recovery_quiescence proof = quiet(1);

	initial(&epoch);
	assert(mhi_recovery_admit(&epoch, 0) == -ESTALE);
	assert(epoch.generation == 1 && epoch.phase == MHI_RECOVERY_TRANSPORT_READY);
	assert(mhi_recovery_admit(&epoch, 1) == 0);
	assert(mhi_recovery_admit(&epoch, 1) == -EBUSY);
	assert(mhi_recovery_effect_begin(&epoch, &proof) == 0);
	assert(mhi_recovery_effect_begin(&epoch, &proof) == -EALREADY);
	assert(mhi_recovery_admit(&epoch, 1) == -ESTALE);
	assert(mhi_recovery_admit(&epoch, 2) == -EBUSY);
	assert(epoch.generation == 2 && epoch.effect_consumed);
	cases++;
}

static void test_quiescence_is_required_before_effect(void)
{
	struct mhi_recovery_epoch epoch;
	struct mhi_recovery_quiescence proof;
	unsigned int index;

	for (index = 0; index < 3; index++) {
		admitted(&epoch);
		proof = quiet(1);
		if (index == 0)
			proof.submissions_blocked = false;
		else if (index == 1)
			proof.mmio_drained = false;
		else
			proof.irqs_drained = false;
		assert(mhi_recovery_effect_begin(&epoch, &proof) == -EBUSY);
		assert(epoch.generation == 1 && !epoch.effect_consumed);
		assert(!mhi_recovery_can_retire(&epoch, 1));
		cases++;
	}
	admitted(&epoch);
	proof = quiet(2);
	assert(mhi_recovery_effect_begin(&epoch, &proof) == -ESTALE);
	proof = quiet(1);
	proof.endpoint = &other_endpoint;
	assert(mhi_recovery_effect_begin(&epoch, &proof) == -EXDEV);
	proof = quiet(1);
	proof.domain = &other_domain;
	assert(mhi_recovery_effect_begin(&epoch, &proof) == -EXDEV);
	assert(epoch.generation == 1 && !epoch.effect_consumed);
	cases += 3;
}

static void test_every_fence_component_gates_retirement(void)
{
	struct mhi_recovery_epoch epoch;
	struct mhi_recovery_witness proof;
	unsigned int index;

	for (index = 0; index < 7; index++) {
		attempted(&epoch);
		proof = fence(1, 2);
		switch (index) {
		case 0: proof.reset_asserted = false; break;
		case 1: proof.reset_hold_complete = false; break;
		case 2: proof.link_restored = false; break;
		case 3: proof.master_clear = false; break;
		case 4: proof.pbl_fresh = false; break;
		case 5: proof.contexts_cleared = false; break;
		case 6: proof.callbacks_drained = false; break;
		}
		assert(complete_fence(&epoch, &proof) == -EAGAIN);
		assert(epoch.phase == (index == 6 ? MHI_RECOVERY_DMA_FENCED :
				      MHI_RECOVERY_RESETTING));
		assert(!mhi_recovery_can_retire(&epoch, 1));
		assert(mhi_recovery_retired(&epoch) == -EPERM);
		assert(mhi_recovery_starting(&epoch) == -EPERM);
		cases++;
	}
}

static void test_stale_or_foreign_fence_cannot_release(void)
{
	struct mhi_recovery_epoch epoch;
	struct mhi_recovery_witness proof;

	attempted(&epoch);
	proof = fence(0, 2);
	assert(complete_fence(&epoch, &proof) == -ESTALE);
	proof = fence(1, 3);
	assert(complete_fence(&epoch, &proof) == -ESTALE);
	proof = fence(1, 2);
	proof.endpoint = &other_endpoint;
	assert(complete_fence(&epoch, &proof) == -EXDEV);
	proof = fence(1, 2);
	proof.domain = &other_domain;
	assert(complete_fence(&epoch, &proof) == -EXDEV);
	assert(!mhi_recovery_can_retire(&epoch, 1));
	cases += 4;
}

static void test_only_the_fenced_old_generation_can_retire(void)
{
	struct mhi_recovery_epoch epoch;
	struct mhi_recovery_witness proof = fence(1, 2);

	attempted(&epoch);
	assert(mhi_recovery_transport_ready(&epoch, 2) == -EPERM);
	assert(complete_fence(&epoch, &proof) == 0);
	assert(epoch.phase == MHI_RECOVERY_FRESH_PBL);
	assert(mhi_recovery_can_retire(&epoch, 1));
	assert(!mhi_recovery_can_retire(&epoch, 0));
	assert(!mhi_recovery_can_retire(&epoch, 2));
	assert(!mhi_recovery_can_retire(&epoch, 3));
	assert(mhi_recovery_starting(&epoch) == -EPERM);
	assert(mhi_recovery_retired(&epoch) == 0);
	assert(!mhi_recovery_can_retire(&epoch, 1));
	assert(mhi_recovery_starting(&epoch) == 0);
	assert(mhi_recovery_transport_ready(&epoch, 1) == -ESTALE);
	assert(mhi_recovery_transport_ready(&epoch, 2) == 0);
	assert(epoch.phase == MHI_RECOVERY_TRANSPORT_READY);
	assert(!mhi_recovery_can_retire(&epoch, 1));
	cases++;
}

static void test_repeated_ready_generations_are_distinct(void)
{
	struct mhi_recovery_epoch epoch;
	struct mhi_recovery_quiescence q = quiet(2);
	struct mhi_recovery_witness f = fence(1, 2);

	attempted(&epoch);
	assert(complete_fence(&epoch, &f) == 0);
	assert(mhi_recovery_retired(&epoch) == 0);
	assert(mhi_recovery_starting(&epoch) == 0);
	assert(mhi_recovery_transport_ready(&epoch, 2) == 0);
	assert(mhi_recovery_admit(&epoch, 1) == -ESTALE);
	assert(mhi_recovery_admit(&epoch, 2) == 0);
	assert(mhi_recovery_effect_begin(&epoch, &q) == 0);
	assert(epoch.generation == 3 && epoch.source_generation == 2);
	assert(complete_fence(&epoch, &f) == -ESTALE);
	f = fence(2, 3);
	assert(complete_fence(&epoch, &f) == 0);
	assert(mhi_recovery_can_retire(&epoch, 2));
	assert(!mhi_recovery_can_retire(&epoch, 1));
	assert(!mhi_recovery_can_retire(&epoch, 3));
	cases++;
}

static void test_abort_does_not_replay_or_free_ambiguous_effect(void)
{
	struct mhi_recovery_epoch epoch;

	admitted(&epoch);
	mhi_recovery_abort(&epoch);
	assert(epoch.generation == 1 && !epoch.effect_consumed);
	assert(epoch.phase == MHI_RECOVERY_TRANSPORT_READY);
	assert(mhi_recovery_admit(&epoch, 1) == 0);
	attempted(&epoch);
	mhi_recovery_abort(&epoch);
	assert(epoch.phase == MHI_RECOVERY_UNAVAILABLE);
	assert(epoch.generation == 2 && epoch.effect_consumed);
	assert(mhi_recovery_admit(&epoch, 2) == -ESHUTDOWN);
	assert(mhi_recovery_transport_ready(&epoch, 2) == -EPERM);
	assert(!mhi_recovery_can_retire(&epoch, 1));
	cases++;
}

static void test_generation_never_wraps(void)
{
	struct mhi_recovery_epoch epoch;
	struct mhi_recovery_quiescence proof = quiet(UINT64_MAX);

	initial(&epoch);
	epoch.generation = UINT64_MAX;
	assert(mhi_recovery_admit(&epoch, UINT64_MAX) == 0);
	assert(mhi_recovery_effect_begin(&epoch, &proof) == -EOVERFLOW);
	assert(epoch.generation == UINT64_MAX && !epoch.effect_consumed);
	assert(!mhi_recovery_can_retire(&epoch, UINT64_MAX));
	cases++;
}

/* Policy cannot prove an opened runtime context; its PCI consumer must check
 * that separately. A fully retired predecessor permits a distinct new effect.
 */
static void test_starting_can_retire_a_new_current_context(void)
{
	struct mhi_recovery_epoch epoch;
	struct mhi_recovery_quiescence q = quiet(2);
	struct mhi_recovery_witness f = fence(1, 2);

	attempted(&epoch);
	assert(complete_fence(&epoch, &f) == 0);
	assert(mhi_recovery_retired(&epoch) == 0);
	assert(mhi_recovery_starting(&epoch) == 0);
	assert(mhi_recovery_admit(&epoch, 2) == 0);
	assert(epoch.source_generation == 2 && !epoch.effect_consumed);
	assert(!mhi_recovery_can_return_buffer(&epoch, 2));
	assert(mhi_recovery_effect_begin(&epoch, &q) == 0);
	assert(epoch.generation == 3 && epoch.source_generation == 2);
	assert(!mhi_recovery_can_retire(&epoch, 2));
	cases++;
}

static void retired_starting(struct mhi_recovery_epoch *epoch)
{
	struct mhi_recovery_witness f = fence(1, 2);

	attempted(epoch);
	assert(complete_fence(epoch, &f) == 0);
	assert(mhi_recovery_retired(epoch) == 0);
	assert(mhi_recovery_starting(epoch) == 0);
}

static void test_failed_current_start_has_no_retirement_authority(void)
{
	struct mhi_recovery_epoch epoch;
	struct mhi_recovery_witness old = fence(1, 2), current = fence(2, 3);
	struct mhi_recovery_quiescence q = quiet(2);

	assert(mhi_recovery_init(&epoch, &endpoint, &domain) == 0);
	assert(mhi_recovery_start_failed(&epoch, 1) == 0);
	assert(epoch.phase == MHI_RECOVERY_START_FAILED);
	assert(!mhi_recovery_can_return_buffer(&epoch, 1));
	assert(mhi_recovery_transport_ready(&epoch, 1) == -EPERM);
	assert(mhi_recovery_admit(&epoch, 1) == 0);
	mhi_recovery_abort(&epoch);
	assert(epoch.phase == MHI_RECOVERY_START_FAILED && !epoch.effect_consumed);
	cases++;

	retired_starting(&epoch);
	assert(mhi_recovery_start_failed(&epoch, 2) == 0);
	assert(epoch.phase == MHI_RECOVERY_START_FAILED && epoch.old_retired);
	struct mhi_recovery_epoch unchanged = epoch;
	assert(mhi_recovery_start_failed(&epoch, 2) == 0);
	assert(!memcmp(&unchanged, &epoch, sizeof(epoch)));
	assert(!mhi_recovery_can_return_buffer(&epoch, 2));
	assert(mhi_recovery_transport_ready(&epoch, 2) == -EPERM);
	assert(mhi_recovery_admit(&epoch, 2) == 0);
	mhi_recovery_abort(&epoch);
	assert(epoch.phase == MHI_RECOVERY_START_FAILED && epoch.source_generation == 2);
	assert(!epoch.effect_consumed && !mhi_recovery_can_return_buffer(&epoch, 2));
	assert(mhi_recovery_admit(&epoch, 2) == 0);
	assert(epoch.source_generation == 2 && !epoch.effect_consumed && !epoch.dma_fenced &&
	       !epoch.retirement_verified && !epoch.old_retired);
	assert(mhi_recovery_effect_begin(&epoch, &q) == 0);
	assert(epoch.generation == 3 && epoch.source_generation == 2);
	assert(complete_fence(&epoch, &old) == -ESTALE);
	assert(!mhi_recovery_can_retire(&epoch, 2));
	assert(complete_fence(&epoch, &current) == 0);
	assert(mhi_recovery_can_retire(&epoch, 2));
	assert(!mhi_recovery_can_retire(&epoch, 1) && !mhi_recovery_can_retire(&epoch, 3));
	cases++;
}

static void test_failed_start_requires_a_complete_predecessor(void)
{
	struct mhi_recovery_epoch epoch, unchanged;
	unsigned int i;

	for (i = 0; i < 6; i++) {
		retired_starting(&epoch);
		switch (i) {
		case 0: epoch.effect_consumed = false; break;
		case 1: epoch.dma_fenced = false; break;
		case 2: epoch.retirement_verified = false; break;
		case 3: epoch.old_retired = false; break;
		case 4: epoch.source_generation = 0; break;
		case 5: epoch.source_generation = 2; break;
		}
		unchanged = epoch;
		assert(mhi_recovery_start_failed(&epoch, 2) < 0);
		assert(!memcmp(&unchanged, &epoch, sizeof(epoch)));
		assert(mhi_recovery_admit(&epoch, 2) < 0);
		assert(!memcmp(&unchanged, &epoch, sizeof(epoch)));
		/* A corrupted status label is not a proof of an opened context. */
		epoch.phase = MHI_RECOVERY_START_FAILED;
		unchanged = epoch;
		assert(mhi_recovery_admit(&epoch, 2) < 0);
		assert(!memcmp(&unchanged, &epoch, sizeof(epoch)));
		cases++;
	}
	for (i = 0; i < 6; i++) {
		attempted(&epoch);
		epoch.phase = (enum mhi_recovery_phase[]){ MHI_RECOVERY_QUIESCING,
			MHI_RECOVERY_RESETTING, MHI_RECOVERY_DMA_FENCED, MHI_RECOVERY_FRESH_PBL,
			MHI_RECOVERY_OLD_RETIRED, MHI_RECOVERY_UNAVAILABLE }[i];
		unchanged = epoch;
		assert(mhi_recovery_start_failed(&epoch, 2) < 0);
		assert(!memcmp(&unchanged, &epoch, sizeof(epoch)));
		cases++;
	}
	for (i = 0; i < 3; i++) {
		retired_starting(&epoch);
		assert(mhi_recovery_start_failed(&epoch, 2) == 0);
		assert(mhi_recovery_admit(&epoch, 2) == 0);
		mhi_recovery_abort(&epoch);
		if (i == 0) epoch.source_generation = 1;
		if (i == 1) epoch.origin_phase = MHI_RECOVERY_TRANSPORT_READY;
		if (i == 2) epoch.effect_consumed = true;
		unchanged = epoch;
		assert(mhi_recovery_admit(&epoch, 2) < 0);
		assert(!memcmp(&unchanged, &epoch, sizeof(epoch)));
		cases++;
	}
	retired_starting(&epoch); unchanged = epoch;
	assert(mhi_recovery_start_failed(&epoch, 1) == -ESTALE);
	assert(!memcmp(&unchanged, &epoch, sizeof(epoch)));
	cases++;
}

int main(void)
{
	test_admission_and_replay();
	test_quiescence_is_required_before_effect();
	test_every_fence_component_gates_retirement();
	test_stale_or_foreign_fence_cannot_release();
	test_only_the_fenced_old_generation_can_retire();
	test_repeated_ready_generations_are_distinct();
	test_abort_does_not_replay_or_free_ambiguous_effect();
	test_generation_never_wraps();
	test_starting_can_retire_a_new_current_context();
	test_failed_current_start_has_no_retirement_authority();
	test_failed_start_requires_a_complete_predecessor();
	printf("PASS: %u actual-C generation/retirement policy cases\n", cases);
	return 0;
}
