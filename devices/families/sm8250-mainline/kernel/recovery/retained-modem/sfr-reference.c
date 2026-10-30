/* Existing native provider reference, SHA256 72b8a8626f02f4965feded9a7ab00d80e684ff852a97c8a0bdbb48bb10d02eae.
 * Full-source tests compare the actual production function bodies. */
// SPDX-License-Identifier: GPL-2.0
/* Bounded vendor subsystem failure-reason capture for embedded SDX55. */
#include <linux/device.h>
#include <linux/dma-mapping.h>
#include <linux/mhi.h>
#include <linux/slab.h>

#include "internal.h"

/* Prepared/freed with the controller contexts, never on command timeout. */
void mhi_sfr_prepare(struct mhi_controller *mhi_cntrl)
{
	struct mhi_sfr *sfr;

	if (!mhi_cntrl->sfr_support)
		return;

	sfr = kzalloc(sizeof(*sfr), GFP_KERNEL);
	if (!sfr)
		goto alloc_failed;

	sfr->buf = dma_alloc_coherent(mhi_cntrl->cntrl_dev, MHI_SFR_LEN,
				      &sfr->dma, GFP_KERNEL);
	if (!sfr->buf) {
		kfree(sfr);
		goto alloc_failed;
	}

	memset(sfr->buf, 0, MHI_SFR_LEN);
	init_completion(&sfr->completion);
	sfr->ccs = U32_MAX;
	sfr->result = -ENODATA;
	mhi_cntrl->sfr = sfr;
	return;

alloc_failed:
	dev_warn(mhi_cntrl->cntrl_dev, "SFR buffer allocation failed\n");
}

void mhi_sfr_configure(struct mhi_controller *mhi_cntrl)
{
	struct mhi_sfr *sfr = mhi_cntrl->sfr;
	int ret;

	if (!sfr || sfr->submitted)
		return;

	/* One submission per context lifetime; do not race a late completion. */
	WRITE_ONCE(sfr->submitted, true);
	ret = mhi_send_cmd(mhi_cntrl, NULL, MHI_CMD_SFR_CFG);
	if (!ret) {
		if (!wait_for_completion_timeout(&sfr->completion,
				msecs_to_jiffies(min_t(u32, mhi_cntrl->timeout_ms, 2000))))
			ret = -ETIMEDOUT;
		else if (READ_ONCE(sfr->ccs) != MHI_EV_CC_SUCCESS)
			ret = -EIO;
	}
	sfr->result = ret;
	dev_info(mhi_cntrl->cntrl_dev, "SFR config bytes=%u result=%d ccs=%u\n",
		 MHI_SFR_LEN, ret, READ_ONCE(sfr->ccs));
	/* Even a timed-out command may have published the DMA address. */
}

void mhi_sfr_free(struct mhi_controller *mhi_cntrl)
{
	struct mhi_sfr *sfr = mhi_cntrl->sfr;
	u8 snapshot[MHI_SFR_LEN];
	bool nonzero;
	unsigned int i;

	if (!sfr)
		return;

	/* Caller has quiesced controller DMA and event/command processing. */
	memcpy(snapshot, sfr->buf, sizeof(snapshot));
	nonzero = !!memchr_inv(snapshot, 0, sizeof(snapshot));
	dev_info(mhi_cntrl->cntrl_dev,
		 "SFR teardown submitted=%d result=%d ccs=%u nonzero=%d\n",
		 sfr->submitted, sfr->result, READ_ONCE(sfr->ccs), nonzero);
	/* Fixed chunks bound log size and escape untrusted non-printable bytes. */
	if (nonzero)
		for (i = 0; i < sizeof(snapshot); i += 64)
			dev_info(mhi_cntrl->cntrl_dev, "SFR offset=%u data=%*pE\n",
				 i, 64, snapshot + i);

	dma_free_coherent(mhi_cntrl->cntrl_dev, MHI_SFR_LEN, sfr->buf, sfr->dma);
	kfree(sfr);
	mhi_cntrl->sfr = NULL;
}
