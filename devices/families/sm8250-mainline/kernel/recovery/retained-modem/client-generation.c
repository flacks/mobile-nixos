/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Jean Lucas <jean@4ray.co> */
/* Public entry bodies execute against a separately tested reader boundary. */
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#define REQUIRE(v) do { if (!(v)) { fprintf(stderr, "failed:%d:%s\n", __LINE__, #v); exit(86); } } while (0)
#define read_lock_bh(p) do { (void)(p); } while (0)
#define read_unlock_bh(p) do { (void)(p); } while (0)
#define MHI_PM_IN_SUSPEND_STATE(v) ((v) == 1)
#define READ_ONCE(v) (v)
struct mhi_chan { int unused; };
struct mhi_buf_info { int unused; };
enum dma_data_direction { DMA_TO_DEVICE, DMA_FROM_DEVICE };
enum mhi_flags { MHI_EOT };
struct mhi_controller {
	void *recovery;
	int pm_lock, pm_state;
	void (*wake_put)(struct mhi_controller *, bool);
};
struct mhi_device {
	struct mhi_controller *mhi_cntrl;
	struct mhi_chan *ul_chan, *dl_chan;
	unsigned int dev_wake;
};
static int denial, actions, readers, reader_gets, reader_puts, resumptions;
static int __attribute__((unused)) mhi_recovery_user_get(struct mhi_device *dev, bool cleanup)
{
	reader_gets++;
	if (!dev->mhi_cntrl->recovery)
		return 0;
	if (denial && !(cleanup && denial == -ESHUTDOWN))
		return denial;
	readers++;
	return 1;
}
static void __attribute__((unused)) mhi_recovery_user_put(struct mhi_controller *c, int token)
{
	(void)c;
	reader_puts++;
	if (token > 0) {
		REQUIRE(readers == 1);
		readers--;
	}
}
static bool __attribute__((unused)) mhi_recovery_blocked(struct mhi_controller *c)
{
	return c->recovery && denial == -ESHUTDOWN;
}
static void mhi_trigger_resume(struct mhi_controller *c) { (void)c; resumptions++; }
static void wake_put(struct mhi_controller *c, bool force) { (void)c; (void)force; actions++; }
static int __mhi_device_get_sync(struct mhi_controller *c) { (void)c; actions++; return 0; }
static int __mhi_prepare_for_transfer(struct mhi_device *dev, unsigned int flags)
{
	(void)dev; (void)flags; actions++; return 0;
}
static int __mhi_queue(struct mhi_device *dev, struct mhi_buf_info *info,
		       enum dma_data_direction dir, enum mhi_flags flags)
{
	(void)dev; (void)info; (void)dir; (void)flags; actions++; return 0;
}
static int __mhi_get_free_desc_count(struct mhi_device *dev, enum dma_data_direction dir)
{
	(void)dev; (void)dir; actions++; return 9;
}
static bool __mhi_queue_is_full(struct mhi_device *dev, enum dma_data_direction dir)
{
	(void)dev; (void)dir; actions++; return false;
}
static void mhi_unprepare_channel(struct mhi_controller *c, struct mhi_chan *ch)
{
	(void)c; (void)ch; actions++;
}

/* ACTUAL_FUNCTIONS */

int main(int argc, char **argv)
{
	struct mhi_chan ul, dl;
	struct mhi_controller c = { .recovery = &ul, .wake_put = wake_put };
	struct mhi_device dev = { .mhi_cntrl = &c, .ul_chan = &ul, .dl_chan = &dl };
	bool refused;
	int ret;
	REQUIRE(argc == 3);
	if (!strcmp(argv[2], "legacy")) c.recovery = NULL;
	else if (!strcmp(argv[2], "stale")) denial = -ESTALE;
	else if (!strcmp(argv[2], "blocked")) denial = -ESHUTDOWN;
	else REQUIRE(!strcmp(argv[2], "live"));
	refused = c.recovery && denial &&
		!(denial == -ESHUTDOWN &&
		  (!strcmp(argv[1], "close") || !strcmp(argv[1], "put")));
	if (!strcmp(argv[1], "close")) {
		mhi_unprepare_from_transfer(&dev);
		REQUIRE(actions == (refused ? 0 : 2));
	} else if (!strcmp(argv[1], "prepare")) {
		ret = mhi_prepare_for_transfer(&dev);
		REQUIRE(ret == (refused ? denial : 0));
		REQUIRE(actions == (refused ? 0 : 1));
	} else if (!strcmp(argv[1], "get")) {
		ret = mhi_device_get_sync(&dev);
		REQUIRE(ret == (refused ? denial : 0));
		REQUIRE(actions == (refused ? 0 : 1));
		REQUIRE(dev.dev_wake == (refused ? 0U : 1U));
	} else if (!strcmp(argv[1], "put")) {
		dev.dev_wake = 1;
		mhi_device_put(&dev);
		REQUIRE(actions == (refused ? 0 : 1));
		REQUIRE(dev.dev_wake == (refused ? 1U : 0U));
	} else if (!strcmp(argv[1], "queue")) {
		ret = mhi_queue(&dev, NULL, DMA_TO_DEVICE, MHI_EOT);
		REQUIRE(ret == (refused ? denial : 0));
		REQUIRE(actions == (refused ? 0 : 1));
	} else if (!strcmp(argv[1], "descriptors")) {
		ret = mhi_get_free_desc_count(&dev, DMA_TO_DEVICE);
		REQUIRE(ret == (refused ? 0 : 9));
		REQUIRE(actions == (refused ? 0 : 1));
	} else if (!strcmp(argv[1], "full")) {
		REQUIRE(mhi_queue_is_full(&dev, DMA_TO_DEVICE) == refused);
		REQUIRE(actions == (refused ? 0 : 1));
	} else REQUIRE(false);
	REQUIRE(readers == 0);
	if (c.recovery) REQUIRE(reader_gets == 1 && reader_puts == (refused ? 0 : 1));
	printf("PASS: actual client entry %s %s\n", argv[1], argv[2]);
	return 0;
}
