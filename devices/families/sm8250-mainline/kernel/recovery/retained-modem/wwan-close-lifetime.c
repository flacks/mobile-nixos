/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Jean Lucas <jean@4ray.co> */
/* Production FD, port, driver and cleanup bodies; hardware/ownership peers. */
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>

#define HAS_PENDING /* HAS_PENDING */
#define REQUIRE(v) do { if (!(v)) { fprintf(stderr, "failed:%d:%s\n", __LINE__, #v); exit(86); } } while (0)
#define BIT(n) (1UL << (n))
#define dev_dbg(...) do { } while (0)
#define dev_err(...) do { } while (0)
#define TO_MHI_EXEC_STR(v) "peer"
#define write_lock_irq(p) do { (void)(p); } while (0)
#define write_unlock_irq(p) do { (void)(p); } while (0)
#define MHI_CH_STATE_DISABLED 0
#define MHI_CH_STATE_ENABLED 1
#define MHI_CH_STATE_TYPE_RESET 4
#define DMA_FROM_DEVICE 1
#define IS_ERR(p) false
#define PTR_ERR(p) (-ENODEV)

typedef uint64_t u64;
typedef int spinlock_t;
struct mutex { bool held; };
struct work_struct { bool pending; };
struct inode { unsigned minor; };
struct file { void *private_data; };
struct device { void *drvdata; unsigned references; };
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
	unsigned int ee_mask, submitted;
	int ch_state, chan, lock;
	bool offload_ch, reset_ack;
};
struct mhi_controller { void *recovery, *mhi_ctxt; unsigned int ee; };
struct sk_buff_shared_info { void *destructor_arg; };
struct sk_buff { struct sk_buff_shared_info shinfo; };
#define skb_shinfo(skb) (&(skb)->shinfo)
struct wwan_port;
struct wwan_port_ops {
	int (*start)(struct wwan_port *);
	void (*stop)(struct wwan_port *);
	int (*tx)(struct wwan_port *, struct sk_buff *);
};
struct sk_buff_head { unsigned delivered; };
struct wwan_port {
	struct mutex ops_lock;
	unsigned start_count;
	const struct wwan_port_ops *ops;
	struct sk_buff_head rxq;
	struct device dev;
	void *data;
};

/* ACTUAL_ENUM */
/* ACTUAL_STRUCT */

static bool blocked, dma_fenced, detached;
static unsigned readers, waits, requests, resets, deinitializes, prepares, cancels, purges, schedules;
static int reset_result[2];
static struct mhi_device *child;
static struct wwan_port *active_port;
static struct mhi_wwan_dev *active_driver;

static void mutex_lock(struct mutex *lock) { REQUIRE(!lock->held); lock->held = true; }
static bool mutex_trylock(struct mutex *lock)
{
	if (lock->held) return false;
	lock->held = true;
	return true;
}
static void mutex_unlock(struct mutex *lock) { REQUIRE(lock->held); lock->held = false; }
static void spin_lock_bh(spinlock_t *lock) { REQUIRE(!*lock); *lock = 1; }
static void spin_unlock_bh(spinlock_t *lock) { REQUIRE(*lock); *lock = 0; }
static void set_bit(unsigned bit, unsigned long *flags) { *flags |= BIT(bit); }
static void clear_bit(unsigned bit, unsigned long *flags) { *flags &= ~BIT(bit); }
static bool test_bit(unsigned bit, unsigned long *flags) { return (*flags & BIT(bit)) != 0; }
static bool schedule_work(struct work_struct *work) { schedules++; work->pending = true; return true; }
static void *wwan_port_get_drvdata(struct wwan_port *port) { return port->data; }
static void cancel_work_sync(struct work_struct *work)
{
	REQUIRE(!test_bit(MHI_WWAN_RX_REFILL, &active_driver->flags));
	work->pending = false;
	cancels++;
}
static bool mhi_recovery_blocked(struct mhi_controller *c) { return c->recovery && blocked; }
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
	if (dma_fenced) return;
	waits++;
	fprintf(stderr, "WWAN last close entered forbidden synchronous DMA-fence wait\n");
	exit(86);
}
static int mhi_recovery_user_get(struct mhi_device *dev, bool cleanup)
{
	REQUIRE(cleanup);
	if (!dev->mhi_cntrl->recovery) return 0;
	if (detached) return -ESHUTDOWN;
	readers++;
	return 1;
}
static void mhi_recovery_user_put(struct mhi_controller *c, int token)
{
	if (token) { REQUIRE(readers); readers--; }
}
static int mhi_update_channel_state(struct mhi_controller *c, struct mhi_chan *ch, int state)
{
	REQUIRE(state == MHI_CH_STATE_TYPE_RESET && ch->mutex.held);
	resets++;
	ch->reset_ack = reset_result[ch->chan] == 0;
	return reset_result[ch->chan];
}
static void mhi_reset_chan(struct mhi_controller *c, struct mhi_chan *ch)
{
	REQUIRE(ch->mutex.held && ch->tre_ring.base);
	REQUIRE(!c->recovery || ch->reset_ack || dma_fenced);
	ch->submitted = 0;
}
static void mhi_deinit_chan_ctxt(struct mhi_controller *c, struct mhi_chan *ch)
{
	REQUIRE(ch->mutex.held && ch->tre_ring.base && !ch->submitted);
	REQUIRE(!c->recovery || ch->reset_ack || dma_fenced);
	ch->tre_ring.base = NULL;
	deinitializes++;
}
static int mhi_prepare_for_transfer(struct mhi_device *dev)
{
	if (blocked || detached) return -ESHUTDOWN;
	REQUIRE(!dev->ul_chan->tre_ring.base && !dev->dl_chan->tre_ring.base);
	dev->ul_chan->tre_ring.base = dev;
	dev->dl_chan->tre_ring.base = dev;
	dev->ul_chan->reset_ack = dev->dl_chan->reset_ack = false;
	prepares++;
	return 0;
}
static int mhi_get_free_desc_count(struct mhi_device *dev, int direction) { return 8; }
static void mhi_wwan_ctrl_refill_work(struct work_struct *work)
{
	REQUIRE(test_bit(MHI_WWAN_RX_REFILL, &active_driver->flags));
	REQUIRE(child->dl_chan->tre_ring.base);
	child->dl_chan->submitted = 8;
}
static int mhi_wwan_ctrl_tx(struct wwan_port *port, struct sk_buff *skb) { abort(); }
static void wwan_port_txon(struct wwan_port *port)
{
	REQUIRE(child->ul_chan->tre_ring.base && child->dl_chan->tre_ring.base);
}
static unsigned iminor(struct inode *inode) { return 0; }
static struct wwan_port *wwan_port_get_by_minor(unsigned minor)
{
	active_port->dev.references++;
	return active_port;
}
static int stream_open(struct inode *inode, struct file *file) { return 0; }
static void put_device(struct device *dev) { REQUIRE(dev->references > 1); dev->references--; }
static void skb_queue_purge(struct sk_buff_head *queue)
{
	REQUIRE(!test_bit(MHI_WWAN_RX_REFILL, &active_driver->flags));
	REQUIRE(!active_driver->rx_refill.pending);
	queue->delivered = 0;
	purges++;
}

/* ACTUAL_FUNCTIONS */

int main(int argc, char **argv)
{
	struct mhi_controller c = { .recovery = &c, .mhi_ctxt = &c, .ee = 1 };
	struct mhi_device dev = { .mhi_cntrl = &c, .recovery_generation = 7 };
	struct mhi_chan ul = { .mhi_dev = &dev, .ee_mask = BIT(1), .chan = 0 };
	struct mhi_chan dl = { .mhi_dev = &dev, .ee_mask = BIT(1), .chan = 1 };
	struct mhi_wwan_dev driver = { .mhi_dev = &dev, .mtu = 0x8000 };
	struct wwan_port port = { .ops = &wwan_pops, .data = &driver, .dev.references = 1 };
	struct file file = {0}, other = {0};
	bool healthy, multiple;
	REQUIRE(argc == 2);
	healthy = !strcmp(argv[1], "healthy-close-reopen") || !strcmp(argv[1], "legacy");
	multiple = !strcmp(argv[1], "multiple-opens");
	if (!strcmp(argv[1], "legacy")) c.recovery = NULL;
	dev.ul_chan = &ul; dev.dl_chan = &dl;
	active_port = &port; active_driver = &driver; child = &dev;
	set_bit(MHI_WWAN_DL_CAP, &driver.flags); set_bit(MHI_WWAN_UL_CAP, &driver.flags);
	REQUIRE(!wwan_port_fops_open(NULL, &file));
	REQUIRE(port.start_count == 1 && port.dev.references == 2 && prepares == 1);
	ul.submitted = 2; port.rxq.delivered = 1; driver.rx_refill.pending = true;
	if (multiple) {
		REQUIRE(!wwan_port_fops_open(NULL, &other) && port.start_count == 2 && prepares == 1);
		REQUIRE(!wwan_port_fops_release(NULL, &other));
		REQUIRE(port.start_count == 1 && port.dev.references == 2 && !cancels && !purges);
	}
	if (!healthy) {
		if (!strcmp(argv[1], "channel-busy")) dl.mutex.held = true;
		else if (!strcmp(argv[1], "detached-close")) detached = true;
		else if (!strcmp(argv[1], "partial-two-channel")) reset_result[0] = -EIO;
		else blocked = true;
	}
	REQUIRE(!wwan_port_fops_release(NULL, &file));
	REQUIRE(!port.start_count && port.dev.references == 1 && cancels == 1 && purges == 1);
	REQUIRE(!waits && !readers && !port.ops_lock.held && !driver.rx_refill.pending);
	if (healthy) {
		REQUIRE(!ul.tre_ring.base && !dl.tre_ring.base && !ul.submitted && !dl.submitted);
		REQUIRE(!wwan_port_fops_open(NULL, &file) && prepares == 2);
		REQUIRE(!wwan_port_fops_release(NULL, &file) && port.dev.references == 1);
	} else {
		struct sk_buff delivered = { .shinfo.destructor_arg = &driver };
		/* A delivered packet can outlive the FD; its callback cannot refill. */
		__mhi_skb_destructor(&delivered);
		REQUIRE(!schedules && !driver.rx_refill.pending);
#if HAS_PENDING
		REQUIRE(driver.cleanup_pending);
#endif
		REQUIRE(ul.tre_ring.base && ul.submitted == 2);
		if (!strcmp(argv[1], "partial-two-channel")) REQUIRE(!dl.tre_ring.base && !dl.submitted);
		else REQUIRE(dl.tre_ring.base && dl.submitted == 8);
		if (!strcmp(argv[1], "channel-busy")) {
			REQUIRE(wwan_port_fops_open(NULL, &file) == -EBUSY && prepares == 1 && port.dev.references == 1);
			dl.mutex.held = false;
			REQUIRE(!wwan_port_fops_open(NULL, &file) && prepares == 2);
			REQUIRE(!wwan_port_fops_release(NULL, &file));
		} else if (!strcmp(argv[1], "fenced-retry")) {
			dma_fenced = true;
			REQUIRE(wwan_port_fops_open(NULL, &file) == -ESHUTDOWN && prepares == 1);
			REQUIRE(!ul.tre_ring.base && !dl.tre_ring.base && !ul.submitted && !dl.submitted);
		} else if (!strcmp(argv[1], "pending-reopen-refused")) {
			REQUIRE(wwan_port_fops_open(NULL, &file) < 0 && prepares == 1 && port.dev.references == 1);
			REQUIRE(ul.submitted == 2 && dl.submitted == 8);
		}
		/* Administrative destruction keeps its original fence requirement. */
		blocked = detached = false; dma_fenced = true;
		REQUIRE(!mhi_unprepare_from_transfer_checked(&dev));
	}
	REQUIRE(!ul.mutex.held && !dl.mutex.held && !port.ops_lock.held);
	REQUIRE(!waits && !readers && !ul.submitted && !dl.submitted);
	REQUIRE(!ul.tre_ring.base && !dl.tre_ring.base && port.dev.references == 1);
	printf("PASS: WWAN close %s\n", argv[1]);
	return 0;
}
