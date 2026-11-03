/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Jean Lucas <jean@4ray.co> */
/* Real production bodies with observable DMA, reference and lock peers. */
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>

#define HAS_TRY_API /* HAS_TRY_API */
#define REQUIRE(v) do { if (!(v)) { fprintf(stderr, "failed:%d:%s\n", __LINE__, #v); exit(86); } } while (0)
#define container_of(ptr, type, member) ((type *)((char *)(ptr) - offsetof(type, member)))
#define BIT(n) (1U << (n))
#define READ_ONCE(v) (v)
#define WRITE_ONCE(v, value) ((v) = (value))
#define dev_dbg(...) do { } while (0)
#define dev_err(...) do { } while (0)
#define TO_MHI_EXEC_STR(v) "peer"
#define write_lock_irq(p) do { (void)(p); } while (0)
#define write_unlock_irq(p) do { (void)(p); } while (0)
#define MHI_CH_STATE_DISABLED 0
#define MHI_CH_STATE_ENABLED 1
#define MHI_CH_STATE_TYPE_RESET 4
#define ESTALE 116

typedef uint64_t u64;
typedef int spinlock_t;
typedef int wait_queue_head_t;
typedef int atomic_t;
struct mutex { bool held; };
struct list_head { int unused; };
struct kref { int count; };
struct miscdevice { int unused; };
struct inode { int unused; };
struct file { void *private_data; };
struct device { void *drvdata; };
struct mhi_controller;
struct mhi_chan;
struct mhi_device {
	struct device dev;
	struct mhi_controller *mhi_cntrl;
	struct mhi_chan *ul_chan, *dl_chan;
	u64 recovery_generation;
};
struct mhi_ring { void *base; };
struct mhi_chan {
	struct mhi_device *mhi_dev;
	struct mutex mutex;
	struct mhi_ring tre_ring;
	unsigned int ee_mask;
	int ch_state, chan, lock;
	bool offload_ch, reset_ack;
};
struct mhi_controller { void *recovery, *mhi_ctxt; unsigned int ee; };
struct mhi_efs_rx_buf;

/* ACTUAL_STRUCT */

static struct mutex mhi_efs_global_lock;
static struct mhi_efs_dev *mhi_efs_endpoint;
static bool blocked, dma_fenced, detached, queue_error, queue_blocks;
static int readers, waits, requests, reset_calls, purges, buffers, freed_objects;
static int prepares, queue_calls, reset_result[2];
static struct mhi_device *child;

static void mutex_lock(struct mutex *lock)
{
	REQUIRE(!lock->held);
	lock->held = true;
}
static bool mutex_trylock(struct mutex *lock)
{
	if (lock->held)
		return false;
	lock->held = true;
	return true;
}
static void mutex_unlock(struct mutex *lock)
{
	REQUIRE(lock->held);
	lock->held = false;
}
static void atomic_set(atomic_t *value, int new_value) { *value = new_value; }
static void wake_up_interruptible(wait_queue_head_t *queue) { (*queue)++; }
static void kref_get(struct kref *ref) { REQUIRE(ref->count > 0); ref->count++; }
static void kref_put(struct kref *ref, void (*release)(struct kref *))
{
	REQUIRE(ref->count > 0);
	if (!--ref->count)
		release(ref);
}
static void kfree(void *object) { freed_objects++; free(object); }
static void *dev_get_drvdata(struct device *dev) { return dev->drvdata; }
static void misc_deregister(struct miscdevice *misc) { (void)misc; }
static int nonseekable_open(struct inode *inode, struct file *file) { return 0; }
static bool mhi_recovery_blocked(struct mhi_controller *c) { return c->recovery && blocked; }
static u64 mhi_recovery_context_generation(struct mhi_controller *c) { return 7; }
static bool mhi_recovery_buffer_safe(struct mhi_controller *c, u64 generation)
{
	REQUIRE(c->recovery && generation == child->recovery_generation);
	return dma_fenced;
}
static int mhi_recovery_request_generation(struct mhi_controller *c, u64 generation)
{
	REQUIRE(c->recovery && generation == child->recovery_generation);
	requests++;
	blocked = true;
	return 0;
}
static void mhi_recovery_wait_for_dma(struct mhi_controller *c, u64 generation)
{
	/* The real synchronous wait returns immediately for an existing proof. */
	if (dma_fenced)
		return;
	waits++;
	fprintf(stderr, "last close entered forbidden synchronous DMA-fence wait\n");
	exit(86);
}
static int mhi_recovery_user_get(struct mhi_device *dev, bool cleanup)
{
	REQUIRE(cleanup);
	if (!dev->mhi_cntrl->recovery)
		return 0;
	if (detached)
		return -ESHUTDOWN;
	readers++;
	return 1;
}
static void mhi_recovery_user_put(struct mhi_controller *c, int token)
{
	if (token) {
		REQUIRE(readers > 0);
		readers--;
	}
}
static int mhi_update_channel_state(struct mhi_controller *c, struct mhi_chan *ch, int state)
{
	REQUIRE(state == MHI_CH_STATE_TYPE_RESET && ch->mutex.held);
	reset_calls++;
	ch->ch_state = MHI_CH_STATE_DISABLED;
	ch->reset_ack = reset_result[ch->chan] == 0;
	return reset_result[ch->chan];
}
static void mhi_reset_chan(struct mhi_controller *c, struct mhi_chan *ch)
{
	REQUIRE(ch->mutex.held && ch->tre_ring.base);
	REQUIRE(!c->recovery || ch->reset_ack || dma_fenced);
}
static void mhi_deinit_chan_ctxt(struct mhi_controller *c, struct mhi_chan *ch)
{
	REQUIRE(ch->mutex.held && ch->tre_ring.base);
	REQUIRE(!c->recovery || ch->reset_ack || dma_fenced);
	ch->tre_ring.base = NULL;
}
static void mhi_efs_purge_rx(struct mhi_efs_dev *efs)
{
	REQUIRE(!efs->mhi_dev->ul_chan->tre_ring.base);
	REQUIRE(!efs->mhi_dev->dl_chan->tre_ring.base);
	purges++;
	buffers = 0;
}
static int mhi_prepare_for_transfer(struct mhi_device *dev)
{
	if (blocked || detached)
		return -ESHUTDOWN;
	REQUIRE(!buffers && !dev->ul_chan->tre_ring.base && !dev->dl_chan->tre_ring.base);
	dev->ul_chan->tre_ring.base = dev;
	dev->dl_chan->tre_ring.base = dev;
	dev->ul_chan->reset_ack = dev->dl_chan->reset_ack = false;
	prepares++;
	return 0;
}
static int mhi_get_free_desc_count(struct mhi_device *dev, int direction) { return 8; }
#define DMA_TO_DEVICE 0
static int mhi_efs_queue_rx(struct mhi_efs_dev *efs)
{
	queue_calls++;
	buffers = queue_error ? 3 : 8;
	if (queue_blocks)
		blocked = true;
	return queue_error ? -ENOMEM : 0;
}

/* ACTUAL_FUNCTIONS */

static struct mhi_efs_dev *setup(struct mhi_device *dev, struct file *file, unsigned int opens)
{
	struct mhi_efs_dev *efs = calloc(1, sizeof(*efs));
	REQUIRE(efs);
	efs->mhi_dev = dev;
	efs->present = true;
	efs->prepared = opens != 0;
	efs->open_count = opens;
	efs->ref.count = 1 + opens;
	dev->dev.drvdata = efs;
	mhi_efs_endpoint = efs;
	file->private_data = opens ? (void *)efs : (void *)&efs->miscdev;
	if (opens) {
		dev->ul_chan->tre_ring.base = dev;
		dev->dl_chan->tre_ring.base = dev;
		buffers = 8;
	}
	return efs;
}

int main(int argc, char **argv)
{
	struct mhi_controller c = { .recovery = &c, .mhi_ctxt = &c, .ee = 1 };
	struct mhi_device dev = { .mhi_cntrl = &c, .recovery_generation = 7 };
	struct mhi_chan ul = { .mhi_dev = &dev, .ee_mask = BIT(1), .chan = 0 };
	struct mhi_chan dl = { .mhi_dev = &dev, .ee_mask = BIT(1), .chan = 1 };
	struct file file;
	struct mhi_efs_dev *efs;
	bool multiple;
	REQUIRE(argc == 2);
	dev.ul_chan = &ul;
	dev.dl_chan = &dl;
	child = &dev;
	multiple = !strcmp(argv[1], "multiple-opens");
	efs = setup(&dev, &file, !strcmp(argv[1], "partial-open-error") ? 0 : multiple ? 2 : 1);
	if (!strcmp(argv[1], "healthy-close-reopen") || !strcmp(argv[1], "legacy")) {
		if (!strcmp(argv[1], "legacy"))
			c.recovery = NULL;
		REQUIRE(mhi_efs_release(NULL, &file) == 0);
		REQUIRE(purges == 1 && !buffers && efs->ref.count == 1);
		file.private_data = &efs->miscdev;
		REQUIRE(mhi_efs_open(NULL, &file) == 0 && prepares == 1 && buffers == 8);
		REQUIRE(mhi_efs_release(NULL, &file) == 0 && purges == 2 && efs->ref.count == 1);
	} else if (!strcmp(argv[1], "partial-open-error")) {
		queue_error = queue_blocks = true;
		REQUIRE(mhi_efs_open(NULL, &file) == -ENOMEM);
		REQUIRE(efs->ref.count == 1 && !efs->prepared && !efs->open_count);
		REQUIRE(buffers == 3 && !purges && !freed_objects);
	} else if (!strcmp(argv[1], "remove-before-close")) {
		dma_fenced = true;
		REQUIRE(mhi_unprepare_from_transfer_checked(&dev) == 0);
		mhi_efs_remove(&dev);
		REQUIRE(efs->ref.count == 1 && !efs->present && !freed_objects);
		REQUIRE(mhi_efs_release(NULL, &file) == 0 && freed_objects == 1);
		efs = NULL;
	} else {
		if (!strcmp(argv[1], "reset-ambiguous"))
			reset_result[1] = -EIO;
		else if (!strcmp(argv[1], "partial-two-channel"))
			reset_result[0] = -EIO;
		else if (!strcmp(argv[1], "channel-busy"))
			dl.mutex.held = true;
		else if (!strcmp(argv[1], "detached-close"))
			detached = true;
		else
			blocked = true;
		if (multiple) {
			REQUIRE(mhi_efs_release(NULL, &file) == 0 && efs->open_count == 1);
			REQUIRE(!purges && !requests && efs->ref.count == 2);
		}
		REQUIRE(mhi_efs_release(NULL, &file) == 0);
		REQUIRE(efs->open_count == 0 && !efs->prepared && efs->ref.count == 1);
		REQUIRE(buffers == 8 && !purges && !freed_objects && !readers);
#if HAS_TRY_API
		REQUIRE(efs->cleanup_pending);
#endif
		if (!strcmp(argv[1], "partial-two-channel")) {
			REQUIRE(reset_calls == 2 && !dl.tre_ring.base && ul.tre_ring.base);
			REQUIRE(requests == 1);
		}
		if (!strcmp(argv[1], "detached-close"))
			REQUIRE(!requests && !reset_calls);
		if (!strcmp(argv[1], "channel-busy")) {
			REQUIRE(!requests && !reset_calls);
			dl.mutex.held = false;
			file.private_data = &efs->miscdev;
			REQUIRE(mhi_efs_open(NULL, &file) == 0 && prepares == 1 && purges == 1);
			REQUIRE(mhi_efs_release(NULL, &file) == 0);
		} else if (!strcmp(argv[1], "pending-reopen-refused")) {
			file.private_data = &efs->miscdev;
			REQUIRE(mhi_efs_open(NULL, &file) < 0 && !prepares && !purges);
			REQUIRE(efs->ref.count == 1 && buffers == 8);
		} else if (!strcmp(argv[1], "fenced-old-close")) {
			dma_fenced = true;
			file.private_data = &efs->miscdev;
			REQUIRE(mhi_efs_open(NULL, &file) == -ESHUTDOWN);
			REQUIRE(purges == 1 && !buffers && !prepares && efs->ref.count == 1);
		}
	}
	REQUIRE(!readers && !waits);
	if (efs) {
		/* Only the device owner, after an actual fence, may now destroy it. */
		detached = blocked = false;
		dma_fenced = true;
		if (c.recovery)
			REQUIRE(mhi_unprepare_from_transfer_checked(&dev) == 0);
		mhi_efs_remove(&dev);
		REQUIRE(freed_objects == 1 && !buffers);
	}
	REQUIRE(!ul.mutex.held && !dl.mutex.held && !mhi_efs_global_lock.held);
	printf("PASS: EFS retained close %s\n", argv[1]);
	return 0;
}
