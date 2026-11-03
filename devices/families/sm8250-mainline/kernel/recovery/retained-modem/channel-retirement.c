/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Jean Lucas <jean@4ray.co> */
/* Actual channel owners; synchronous physical-fence peer, not hardware proof. */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>

#define BIT(n) (1U << (n))
#define MHI_CH_STATE_DISABLED 0
#define MHI_CH_STATE_ENABLED 1
#define MHI_CH_STATE_STOP 2
#define MHI_CH_STATE_SUSPENDED 3
#define MHI_CH_STATE_TYPE_RESET 4
#define MHI_CH_STATE_TYPE_START 5
#define TO_MHI_EXEC_STR(v) "fixture"
#define dev_dbg(...) do { } while (0)
#define dev_err(...) do { } while (0)
#define write_lock_irq(p) do { (void)(p); } while (0)
#define write_unlock_irq(p) do { (void)(p); } while (0)
#define REQUIRE(v) do { if (!(v)) { fprintf(stderr, "failed:%d:%s\n", __LINE__, #v); exit(86); } } while (0)

typedef uint64_t u64;
struct device { int unused; };
struct mhi_device { struct device dev; u64 recovery_generation; };
struct mhi_ring { void *base; };
struct mhi_chan {
	struct mhi_device *mhi_dev;
	unsigned int ee_mask;
	int ch_state, chan, mutex, lock;
	bool offload_ch;
	struct mhi_ring tre_ring;
};
struct mhi_controller { void *recovery; void *mhi_ctxt; unsigned int ee; };

static bool reset_ack, physical_fence;
static int reset_result, start_result, initialized, waits, unmaps, frees;
static int channel_mutex;
static int commands;
static void mutex_lock(int *p) { (void)p; REQUIRE(!channel_mutex); channel_mutex++; }
static bool __attribute__((unused)) mutex_trylock(int *p)
{
	if (channel_mutex)
		return false;
	mutex_lock(p);
	return true;
}
static void mutex_unlock(int *p) { (void)p; REQUIRE(channel_mutex == 1); channel_mutex--; }
static int mhi_update_channel_state(struct mhi_controller *c, struct mhi_chan *ch, int state)
{
	(void)c;
	REQUIRE(channel_mutex == 1);
	commands++;
	if (state == MHI_CH_STATE_TYPE_START)
		return start_result;
	ch->ch_state = MHI_CH_STATE_DISABLED;
	if (!reset_result)
		reset_ack = true;
	return reset_result;
}
static bool __attribute__((unused)) mhi_recovery_blocked(struct mhi_controller *c)
{
	return c->recovery && c->ee == 3;
}
static u64 __attribute__((unused)) mhi_recovery_context_generation(struct mhi_controller *c)
{
	REQUIRE(c->recovery);
	return 7;
}
static void __attribute__((unused)) mhi_recovery_wait_for_dma(struct mhi_controller *c, u64 generation)
{
	REQUIRE(c->recovery && generation == 7 && channel_mutex == 1);
	waits++;
	/* The separate runtime suite exercises the real concurrent wait. */
	physical_fence = true;
}
static bool __attribute__((unused)) mhi_recovery_buffer_safe(struct mhi_controller *c, u64 generation)
{
	REQUIRE(c->recovery && generation == 7);
	return physical_fence;
}
static int __attribute__((unused)) mhi_recovery_request_generation(struct mhi_controller *c, u64 generation)
{
	REQUIRE(c->recovery && generation == 7);
	return 0;
}
static void mhi_reset_chan(struct mhi_controller *c, struct mhi_chan *ch)
{
	REQUIRE(ch->tre_ring.base);
	REQUIRE(!c->recovery || reset_ack || physical_fence);
	unmaps++;
}
static void mhi_deinit_chan_ctxt(struct mhi_controller *c, struct mhi_chan *ch)
{
	REQUIRE(!c->recovery || reset_ack || physical_fence);
	REQUIRE(ch->tre_ring.base);
	ch->tre_ring.base = NULL;
	frees++;
}
static int mhi_init_chan_ctxt(struct mhi_controller *c, struct mhi_chan *ch)
{
	(void)c;
	ch->tre_ring.base = ch;
	initialized++;
	return 0;
}

/* ACTUAL_FUNCTIONS */

int main(int argc, char **argv)
{
	struct mhi_device dev = { .recovery_generation = 7 };
	struct mhi_chan ch = { .mhi_dev = &dev, .ee_mask = BIT(1),
		.ch_state = MHI_CH_STATE_ENABLED, .tre_ring.base = &dev };
	struct mhi_controller c = { .recovery = &dev, .mhi_ctxt = &dev, .ee = 1 };
	int ret;
	REQUIRE(argc == 2);
	reset_result = -EIO;
	if (!strcmp(argv[1], "legacy")) {
		c.recovery = NULL;
		mhi_unprepare_channel(&c, &ch);
		REQUIRE(unmaps == 1 && frees == 1 && waits == 0);
	} else if (!strcmp(argv[1], "reset-ack")) {
		reset_result = 0;
		mhi_unprepare_channel(&c, &ch);
		REQUIRE(unmaps == 1 && frees == 1 && waits == 0);
	} else if (!strcmp(argv[1], "reset-failed")) {
		mhi_unprepare_channel(&c, &ch);
		REQUIRE(unmaps == 1 && frees == 1 && waits == 1);
	} else if (!strcmp(argv[1], "ee-changed")) {
		c.ee = 2;
		mhi_unprepare_channel(&c, &ch);
		REQUIRE(unmaps == 1 && frees == 1 && waits == 1);
	} else if (!strcmp(argv[1], "already-quiescing")) {
		c.ee = 3;
		mhi_unprepare_channel(&c, &ch);
		REQUIRE(unmaps == 1 && frees == 1 && waits == 1);
	} else if (!strcmp(argv[1], "already-uninitialized")) {
		ch.tre_ring.base = NULL;
		mhi_unprepare_channel(&c, &ch);
		REQUIRE(unmaps == 0 && frees == 0 && waits == 0);
	} else if (!strcmp(argv[1], "start-ambiguous")) {
		start_result = -ETIMEDOUT;
		ret = mhi_prepare_channel(&c, &ch, 0);
		REQUIRE(ret == -ETIMEDOUT && initialized == 1);
		REQUIRE(frees == 1 && waits == 1);
	} else if (!strcmp(argv[1], "legacy-start-error")) {
		c.recovery = NULL;
		start_result = -EIO;
		ret = mhi_prepare_channel(&c, &ch, 0);
		REQUIRE(ret == -EIO && frees == 1 && waits == 0);
	} else if (!strcmp(argv[1], "offload-reset") || !strcmp(argv[1], "offload-reset-failed")) {
		ch.offload_ch = true;
		ch.tre_ring.base = NULL;
		reset_result = !strcmp(argv[1], "offload-reset") ? 0 : -EIO;
		mhi_unprepare_channel(&c, &ch);
		REQUIRE(commands == 1 && ch.ch_state == MHI_CH_STATE_DISABLED);
		REQUIRE(unmaps == 0 && frees == 0 && waits == (reset_result ? 1 : 0));
	} else if (!strcmp(argv[1], "offload-start-ambiguous")) {
		ch.offload_ch = true;
		ch.tre_ring.base = NULL;
		start_result = -ETIMEDOUT;
		REQUIRE(mhi_prepare_channel(&c, &ch, 0) == -ETIMEDOUT);
		REQUIRE(waits == 1 && frees == 0 && initialized == 0);
	} else {
		REQUIRE(false);
	}
	REQUIRE(channel_mutex == 0);
	printf("PASS: actual channel retirement %s\n", argv[1]);
	return 0;
}
