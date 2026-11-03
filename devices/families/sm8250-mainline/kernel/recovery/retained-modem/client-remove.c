/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Jean Lucas <jean@4ray.co> */
/* Actual bus-remove and cleanup entries; peers expose ownership, not policy. */
#include <errno.h>
#include <setjmp.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define REQUIRE(v) do { if (!(v)) { fprintf(stderr, "failed:%d:%s\n", __LINE__, #v); exit(86); } } while (0)
#define MHI_DEVICE_CONTROLLER 1
#define MHI_EV_CC_INVALID 0
#define write_lock_irq(p) ((void)(p))
#define write_unlock_irq(p) ((void)(p))
#define mutex_lock(p) ((void)(p))
#define mutex_unlock(p) ((void)(p))
#define complete_all(p) ((void)(p))
typedef uint64_t u64;
enum mhi_ch_state { MHI_CH_STATE_DISABLED, MHI_CH_STATE_ENABLED,
	MHI_CH_STATE_STOP, MHI_CH_STATE_SUSPENDED };
struct mhi_driver;
struct device { struct mhi_driver *driver; };
struct mhi_controller { void *recovery; u64 context_generation; };
struct mhi_chan {
	int lock, mutex, ccs, completion;
	enum mhi_ch_state ch_state;
	bool offload_ch, safe;
};
struct mhi_device {
	struct device dev;
	struct mhi_controller *mhi_cntrl;
	struct mhi_chan *ul_chan, *dl_chan;
	unsigned int dev_wake;
	int dev_type;
	u64 recovery_generation;
};
struct mhi_driver { void (*remove)(struct mhi_device *); };
#define to_mhi_device(dev) ((struct mhi_device *)(dev))
#define to_mhi_driver(driver) (driver)

static int admission_error, reader_gets, reader_puts, readers, cleanups, removes, retired;
static int waits, legacy_resets, legacy_deinits;
static u64 fenced_generation, waited_generation;
static bool expect_park;
static jmp_buf parked;

static int mhi_recovery_user_get(struct mhi_device *dev, bool cleanup)
{
	REQUIRE(cleanup);
	reader_gets++;
	if (admission_error)
		return admission_error;
	if (!dev->mhi_cntrl->recovery)
		return 0;
	readers++;
	return 1;
}
static void mhi_recovery_user_put(struct mhi_controller *c, int token)
{
	(void)c;
	reader_puts++;
	if (token > 0) {
		REQUIRE(readers == 1);
		readers--;
	}
}
static void mhi_recovery_wait_for_dma(struct mhi_controller *c, u64 generation)
{
	REQUIRE(c->recovery);
	waits++;
	waited_generation = generation;
	if (generation && generation <= fenced_generation)
		return;
	REQUIRE(expect_park);
	longjmp(parked, 1); /* The real wait cannot return without its fence. */
}
static void mhi_unprepare_channel(struct mhi_controller *c, struct mhi_chan *ch)
{
	REQUIRE(c->recovery && readers == 1 && !admission_error);
	cleanups++;
	ch->safe = true; /* Successful channel RESET completion is separately tested. */
}
static void mhi_reset_chan(struct mhi_controller *c, struct mhi_chan *ch)
{
	REQUIRE(!c->recovery);
	legacy_resets++;
	ch->safe = true;
}
static void mhi_deinit_chan_ctxt(struct mhi_controller *c, struct mhi_chan *ch)
{
	REQUIRE(!c->recovery && ch->safe);
	legacy_deinits++;
}
static void client_remove(struct mhi_device *dev)
{
	bool channels_safe = (!dev->ul_chan || dev->ul_chan->safe) &&
		(!dev->dl_chan || dev->dl_chan->safe);
	bool generation_safe = dev->recovery_generation &&
		dev->recovery_generation <= fenced_generation;
	/* This peer stands for a client destructor that releases submitted memory. */
	REQUIRE(channels_safe || generation_safe);
	removes++;
}
static void mhi_device_put(struct mhi_device *dev)
{
	REQUIRE(dev->dev_wake > 0 && removes == 1);
	dev->dev_wake--;
}
static void mhi_recovery_child_retired(struct mhi_device *dev)
{
	REQUIRE(dev->mhi_cntrl->recovery && removes == 1 && !dev->dev_wake);
	retired++;
}

/* ACTUAL_FUNCTIONS */

int main(int argc, char **argv)
{
	struct mhi_chan ul = { .ch_state = MHI_CH_STATE_ENABLED };
	struct mhi_chan dl = { .ch_state = MHI_CH_STATE_ENABLED };
	struct mhi_controller c = { .recovery = &ul, .context_generation = 1 };
	struct mhi_driver driver = { .remove = client_remove };
	struct mhi_device dev = { .dev = { .driver = &driver }, .mhi_cntrl = &c,
		.ul_chan = &ul, .dl_chan = &dl, .dev_wake = 2, .recovery_generation = 1 };
	REQUIRE(argc == 2);
	if (!strcmp(argv[1], "controller"))
		dev.dev_type = MHI_DEVICE_CONTROLLER;
	else if (!strcmp(argv[1], "legacy"))
		c.recovery = NULL;
	else if (!strcmp(argv[1], "healthy-one-channel"))
		dev.dl_chan = NULL;
	else if (!strcmp(argv[1], "detached-pending")) {
		admission_error = -ESHUTDOWN;
		expect_park = true;
	} else if (!strcmp(argv[1], "detached-fenced")) {
		admission_error = -ESHUTDOWN;
		fenced_generation = 1;
	} else if (!strcmp(argv[1], "old-generation-fenced")) {
		admission_error = -ESTALE;
		c.context_generation = 2;
		fenced_generation = 1;
	} else if (!strcmp(argv[1], "foreign-generation-pending")) {
		admission_error = -ESTALE;
		dev.recovery_generation = 2;
		fenced_generation = 1;
		expect_park = true;
	} else {
		REQUIRE(!strcmp(argv[1], "healthy"));
	}
	if (!setjmp(parked)) {
		mhi_remove(&dev.dev);
		REQUIRE(!expect_park);
	} else {
		REQUIRE(expect_park && waits == 1 && waited_generation == dev.recovery_generation);
		REQUIRE(!removes && !retired && !cleanups && !readers && dev.dev_wake == 2);
		printf("PASS: actual client removal %s waits without destruction\n", argv[1]);
		return 0;
	}
	if (dev.dev_type == MHI_DEVICE_CONTROLLER) {
		REQUIRE(!reader_gets && !removes && !retired && !waits);
	} else {
		REQUIRE(removes == 1 && !dev.dev_wake && !readers);
		if (!c.recovery) {
			REQUIRE(!reader_gets && !reader_puts && !waits && !retired);
			REQUIRE(legacy_resets == 2 && legacy_deinits == 2);
		} else if (admission_error) {
			REQUIRE(reader_gets == 1 && !reader_puts && !cleanups && retired == 1);
			REQUIRE(waits == 1 && waited_generation == dev.recovery_generation);
		} else {
			REQUIRE(reader_gets == 1 && reader_puts == 1 && !waits && retired == 1);
			REQUIRE(cleanups == (dev.dl_chan ? 2 : 1));
		}
	}
	printf("PASS: actual client removal %s\n", argv[1]);
	return 0;
}
