/* SPDX-License-Identifier: GPL-2.0-only */
/* Do not confuse a verified DMA fence with completed process teardown. */
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <linux/mhi-recovery.h>

/* New API declarations let the initial RED name the absent link capability. */
int mhi_recovery_record_dma_fence(struct mhi_recovery_epoch *,
				const struct mhi_recovery_witness *);
bool mhi_recovery_can_return_buffer(const struct mhi_recovery_epoch *, u64);

struct device { unsigned int identity; };
struct iommu_domain { unsigned int identity; };
static struct device endpoint, other_endpoint;
static struct iommu_domain domain, other_domain;
static unsigned int cases;

static void attempt(struct mhi_recovery_epoch *epoch)
{
	struct mhi_recovery_quiescence quiet = {
		.endpoint = &endpoint, .domain = &domain, .generation = 1,
		.submissions_blocked = true, .mmio_drained = true,
		.irqs_drained = true,
	};

	assert(mhi_recovery_init(epoch, &endpoint, &domain) == 0);
	assert(mhi_recovery_admit(epoch, 1) == 0);
	assert(mhi_recovery_effect_begin(epoch, &quiet) == 0);
}

static struct mhi_recovery_witness hardware(void)
{
	return (struct mhi_recovery_witness) {
		.endpoint = &endpoint, .domain = &domain,
		.source_generation = 1, .generation = 2,
		.reset_asserted = true, .reset_hold_complete = true,
		.link_restored = true, .master_clear = true,
		.pbl_fresh = true, .contexts_cleared = true,
		.callbacks_drained = false,
	};
}

static void test_owned_buffer_cleanup_can_finish_before_global_drain(void)
{
	struct mhi_recovery_epoch epoch;
	struct mhi_recovery_witness witness = hardware();

	attempt(&epoch);
	assert(!mhi_recovery_can_return_buffer(&epoch, 1));
	assert(!mhi_recovery_can_retire(&epoch, 1));
	assert(mhi_recovery_record_dma_fence(&epoch, &witness) == 0);
	/* A serialized buffer owner may now complete its synchronous stop. */
	assert(mhi_recovery_can_return_buffer(&epoch, 1));
	assert(!mhi_recovery_can_return_buffer(&epoch, 0));
	assert(!mhi_recovery_can_return_buffer(&epoch, 2));
	/* Shared contexts still have an old process user. */
	assert(!mhi_recovery_can_retire(&epoch, 1));
	assert(mhi_recovery_fence_complete(&epoch, &witness) == -EAGAIN);
	assert(mhi_recovery_retired(&epoch) == -EPERM);
	assert(mhi_recovery_starting(&epoch) == -EPERM);
	/* That owner finishes, after which global drain can be established. */
	witness.callbacks_drained = true;
	assert(mhi_recovery_fence_complete(&epoch, &witness) == 0);
	assert(mhi_recovery_can_retire(&epoch, 1));
	assert(mhi_recovery_retired(&epoch) == 0);
	assert(!mhi_recovery_can_return_buffer(&epoch, 1));
	assert(mhi_recovery_starting(&epoch) == 0);
	assert(mhi_recovery_transport_ready(&epoch, 2) == 0);
	cases++;
}

static void test_incomplete_hardware_never_returns_buffers(void)
{
	struct mhi_recovery_epoch epoch;
	struct mhi_recovery_witness witness;
	unsigned int index;

	for (index = 0; index < 6; index++) {
		attempt(&epoch);
		witness = hardware();
		switch (index) {
		case 0: witness.reset_asserted = false; break;
		case 1: witness.reset_hold_complete = false; break;
		case 2: witness.link_restored = false; break;
		case 3: witness.master_clear = false; break;
		case 4: witness.pbl_fresh = false; break;
		case 5: witness.contexts_cleared = false; break;
		}
		assert(mhi_recovery_record_dma_fence(&epoch, &witness) == -EAGAIN);
		assert(!mhi_recovery_can_return_buffer(&epoch, 1));
		assert(!mhi_recovery_can_retire(&epoch, 1));
		cases++;
	}
}

static void test_physical_witness_is_generation_and_identity_bound(void)
{
	struct mhi_recovery_epoch epoch;
	struct mhi_recovery_witness witness;

	attempt(&epoch);
	witness = hardware();
	witness.source_generation = 0;
	assert(mhi_recovery_record_dma_fence(&epoch, &witness) == -ESTALE);
	witness = hardware();
	witness.generation = 3;
	assert(mhi_recovery_record_dma_fence(&epoch, &witness) == -ESTALE);
	witness = hardware();
	witness.endpoint = &other_endpoint;
	assert(mhi_recovery_record_dma_fence(&epoch, &witness) == -EXDEV);
	witness = hardware();
	witness.domain = &other_domain;
	assert(mhi_recovery_record_dma_fence(&epoch, &witness) == -EXDEV);
	assert(!mhi_recovery_can_return_buffer(&epoch, 1));
	cases += 4;
}

static void test_failed_generation_retains_only_the_qualified_cleanup_right(void)
{
	struct mhi_recovery_epoch epoch;
	struct mhi_recovery_witness witness = hardware();

	attempt(&epoch);
	mhi_recovery_abort(&epoch);
	assert(!mhi_recovery_can_return_buffer(&epoch, 1));
	assert(mhi_recovery_record_dma_fence(&epoch, &witness) == -EPERM);

	attempt(&epoch);
	assert(mhi_recovery_record_dma_fence(&epoch, &witness) == 0);
	mhi_recovery_abort(&epoch);
	assert(mhi_recovery_can_return_buffer(&epoch, 1));
	assert(!mhi_recovery_can_retire(&epoch, 1));
	witness.callbacks_drained = true;
	assert(mhi_recovery_fence_complete(&epoch, &witness) == 0);
	assert(mhi_recovery_can_retire(&epoch, 1));
	assert(mhi_recovery_retired(&epoch) == 0);
	assert(epoch.phase == MHI_RECOVERY_UNAVAILABLE);
	assert(mhi_recovery_starting(&epoch) == -EPERM);
	assert(mhi_recovery_admit(&epoch, 2) == -ESHUTDOWN);
	assert(!mhi_recovery_can_return_buffer(&epoch, 1));
	cases += 2;
}

int main(void)
{
	test_owned_buffer_cleanup_can_finish_before_global_drain();
	test_incomplete_hardware_never_returns_buffers();
	test_physical_witness_is_generation_and_identity_bound();
	test_failed_generation_retains_only_the_qualified_cleanup_right();
	printf("PASS: %u actual-C physical-fence/buffer/shared-context cases\n", cases);
	return 0;
}
