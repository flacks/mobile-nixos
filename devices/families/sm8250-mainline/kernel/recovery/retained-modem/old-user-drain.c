/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Jean Lucas <jean@4ray.co> */
/* Worker/driver/SRCU peers check ordering; they do not prove physical DMA stop. */
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define REQUIRE(v) do { if (!(v)) { fprintf(stderr, "failed:%d:%s\n", __LINE__, #v); exit(86); } } while (0)
typedef uint64_t u64;
typedef int spinlock_t;
typedef int wait_queue_head_t;
struct mutex { int held; };
static void mutex_lock(struct mutex *m) { REQUIRE(!m->held); m->held = 1; }
static void mutex_unlock(struct mutex *m) { REQUIRE(m->held); m->held = 0; }
struct srcu_struct { int readers; };
struct work_struct { int busy; };
struct list_head { bool empty; };
#define U64_MAX UINT64_MAX
#define EXPORT_SYMBOL_GPL(v)
#define READ_ONCE(v) (v)
#define WRITE_ONCE(v, x) ((v) = (x))
#define BIT(n) (1U << (n))
#define dev_dbg(dev, ...) ((void)(dev))
static int spin_depth;
#define spin_lock_irqsave(p, f) do { (void)(p); (f) = 0; spin_depth++; } while (0)
#define spin_unlock_irqrestore(p, f) do { (void)(p); (void)(f); spin_depth--; } while (0)
#define lockdep_assert_not_held(p) REQUIRE(!(p)->held)
#define might_sleep() REQUIRE(!spin_depth)
#define atomic_read(p) (*(p))
static bool list_empty(struct list_head *list) { return list->empty; }
static bool work_busy(struct work_struct *work) { return work->busy; }
enum mhi_ee_type { MHI_EE_MAX = 8 };
#define MHI_DEVICE_CONTROLLER 0
#define MHI_DEVICE_XFER 1
struct device { void *bus; struct device *child; int refs; };
struct iommu_domain { int identity; };
struct mhi_controller;
struct mhi_chan;
struct mhi_device {
	struct device dev;
	struct mhi_controller *mhi_cntrl;
	struct mhi_chan *ul_chan, *dl_chan;
	int dev_type, dev_wake;
	bool recovery_retired;
};
struct mhi_chan { struct mhi_device *mhi_dev; unsigned ee_mask; };
#define to_mhi_device(dev) ((struct mhi_device *)(dev))
static int mhi_bus_type;
/* ACTUAL_POLICY_HEADER */
/* ACTUAL_RUNTIME_HEADER */
/* ACTUAL_POLICY */
struct mhi_controller {
	struct mhi_recovery_runtime *recovery;
	struct device *cntrl_dev;
	struct mhi_device *mhi_dev;
	struct work_struct st_worker;
	struct mutex pm_mutex;
	spinlock_t transition_lock;
	struct list_head transition_list;
	int dev_wake, pending_pkts;
};
static struct mhi_controller *active;
static struct device endpoint;
static struct iommu_domain domain, foreign;
static struct iommu_domain *current_domain = &domain;
static struct work_struct *running_work;
static unsigned stage, worker_joins, driver_joins, srcu_joins;
static const char *mode;
static struct work_struct *current_work(void) { return running_work; }
static struct iommu_domain *iommu_get_domain_for_dev(struct device *dev)
{ REQUIRE(dev == &endpoint); return current_domain; }
static void flush_work(struct work_struct *work)
{
	REQUIRE(work == &active->st_worker && current_work() != work);
	REQUIRE(!spin_depth && !active->pm_mutex.held && !active->recovery->retire_lock.held);
	REQUIRE(mhi_recovery_can_return_buffer(&active->recovery->epoch, 1));
	REQUIRE(active->recovery->blocked && !active->recovery->irqs_enabled);
	REQUIRE(stage++ == 0); worker_joins++;
	work->busy = !strcmp(mode, "worker-busy");
	if (!strcmp(mode, "late-domain-change")) current_domain = &foreign;
}
static void device_del(struct device *dev)
{
	REQUIRE(dev == active->mhi_dev->dev.child && stage++ == 1);
	REQUIRE(!spin_depth && !active->pm_mutex.held && !active->recovery->retire_lock.held);
	REQUIRE(mhi_recovery_can_return_buffer(&active->recovery->epoch, 1));
	driver_joins++;
}
static void put_device(struct device *dev)
{ REQUIRE(dev->refs > 0); dev->refs--; }
static int device_for_each_child(struct device *dev, void *data,
				 int (*callback)(struct device *, void *))
{
	REQUIRE(dev == &active->mhi_dev->dev);
	if (!strcmp(mode, "child-error")) return -EIO;
	return dev->child ? callback(dev->child, data) : 0;
}
static void synchronize_srcu(struct srcu_struct *srcu)
{
	REQUIRE(!spin_depth && !active->pm_mutex.held && !active->recovery->retire_lock.held);
	REQUIRE(stage++ == 2 && driver_joins == 1 && active->recovery->draining);
	/* A real concurrent SRCU join is covered by test-runtime.py. Here the
	 * peer finishes an old reader after the joined driver's removal.
	 */
	srcu->readers = 0;
	srcu_joins++;
}

/* ACTUAL_FUNCTIONS */

int main(int argc, char **argv)
{
	struct mhi_recovery_runtime r = { .context_generation = 1, .blocked = true };
	struct mhi_device parent = { .dev_type = MHI_DEVICE_CONTROLLER };
	struct mhi_device child = { .dev = { .bus = &mhi_bus_type, .refs = 4 },
		.dev_type = MHI_DEVICE_XFER };
	struct mhi_chan ul = { .mhi_dev = &child }, dl = { .mhi_dev = &child };
	struct mhi_controller c = { .recovery = &r, .cntrl_dev = &endpoint,
		.mhi_dev = &parent, .transition_list = { .empty = true } };
	struct mhi_recovery_quiescence q = { .endpoint = &endpoint, .domain = &domain,
		.generation = 1, .submissions_blocked = true, .mmio_drained = true,
		.irqs_drained = true };
	struct mhi_recovery_witness proof = { .endpoint = &endpoint, .domain = &domain,
		.source_generation = 1, .generation = 2, .reset_asserted = true,
		.reset_hold_complete = true, .link_restored = true, .master_clear = true,
		.pbl_fresh = true, .contexts_cleared = true };
	u64 expected = 1;
	int ret;
	REQUIRE(argc == 2); mode = argv[1]; active = &c;
	parent.mhi_cntrl = child.mhi_cntrl = &c;
	parent.dev.child = &child.dev;
	child.ul_chan = &ul; child.dl_chan = &dl;
	REQUIRE(!mhi_recovery_init(&r.epoch, &endpoint, &domain));
	REQUIRE(!mhi_recovery_admit(&r.epoch, 1));
	REQUIRE(!mhi_recovery_effect_begin(&r.epoch, &q));
	if (strcmp(mode, "before-fence")) REQUIRE(!mhi_recovery_record_dma_fence(&r.epoch, &proof));
	if (!strcmp(mode, "disabled")) c.recovery = NULL;
	if (!strcmp(mode, "stale-generation")) expected = 0;
	if (!strcmp(mode, "wrong-domain")) current_domain = &foreign;
	if (!strcmp(mode, "irqs-active")) r.irqs_enabled = true;
	if (!strcmp(mode, "self-worker")) running_work = &c.st_worker;
	if (!strcmp(mode, "pending-transition")) c.transition_list.empty = false;
	if (!strcmp(mode, "live-child")) child.dev_type = MHI_DEVICE_CONTROLLER;
	if (!strcmp(mode, "outstanding-wake")) c.dev_wake = 1;
	if (!strcmp(mode, "parent-wake")) parent.dev_wake = 1;
	if (!strcmp(mode, "pending-packets")) c.pending_pkts = 1;
	if (!strcmp(mode, "bhi-inflight")) r.bhi.inflight = true;
	ret = mhi_recovery_drain_old_users(&c, expected);
	if (!strcmp(mode, "qualified") || !strcmp(mode, "duplicate")) {
		REQUIRE(!ret && worker_joins == 1 && driver_joins == 1 && srcu_joins == 1);
		REQUIRE(r.users_drained && r.draining && child.recovery_retired);
		/* The held old device ref is stale, while the controller survives. */
		REQUIRE(child.dev.refs == 1 && !ul.mhi_dev && !dl.mhi_dev && c.mhi_dev == &parent);
		REQUIRE(r.joined_generation == 1);
		if (!strcmp(mode, "duplicate")) {
			REQUIRE(!mhi_recovery_drain_old_users(&c, expected));
			REQUIRE(worker_joins == 1 && driver_joins == 1 && srcu_joins == 1 && child.dev.refs == 1);
		}
	} else REQUIRE(ret < 0 && !r.joined_generation);
	if (!strcmp(mode, "disabled") || !strcmp(mode, "before-fence") ||
	    !strcmp(mode, "stale-generation") || !strcmp(mode, "wrong-domain") ||
	    !strcmp(mode, "irqs-active") || !strcmp(mode, "self-worker"))
		REQUIRE(!worker_joins && !driver_joins && !srcu_joins);
	if (!strcmp(mode, "worker-busy") || !strcmp(mode, "pending-transition"))
		REQUIRE(!driver_joins && !srcu_joins);
	REQUIRE(!r.epoch.retirement_verified && !r.epoch.old_retired && !r.retired_generation);
	REQUIRE(!spin_depth && !r.drain_lock.held);
	printf("PASS: actual old-user drain %s\n", mode);
	return 0;
}
