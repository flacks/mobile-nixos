/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Jean Lucas <jean@4ray.co> */
/* SRCU/wait-queue host peers exercise the actual runtime implementation. */
#define _GNU_SOURCE
#include <assert.h>
#include <errno.h>
#include <limits.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

typedef uint64_t u64;
#define U64_MAX UINT64_MAX
#define EXPORT_SYMBOL_GPL(name)
#define READ_ONCE(v) __atomic_load_n(&(v), __ATOMIC_ACQUIRE)
#define WRITE_ONCE(v, value) __atomic_store_n(&(v), (value), __ATOMIC_RELEASE)
#define REQUIRE(v) do { if (!(v)) { fprintf(stderr, "failed:%d:%s\n", __LINE__, #v); abort(); } } while (0)
#define spin_lock_init(p) REQUIRE(pthread_mutex_init((p), NULL) == 0)
static _Thread_local int spin_depth;
#define spin_lock_irqsave(p, flags) do { (flags) = 0; REQUIRE(!pthread_mutex_lock(p)); spin_depth++; } while (0)
#define spin_unlock_irqrestore(p, flags) do { (void)(flags); spin_depth--; REQUIRE(!pthread_mutex_unlock(p)); } while (0)
#define might_sleep() REQUIRE(spin_depth == 0)
typedef pthread_mutex_t spinlock_t;
struct mutex { pthread_mutex_t lock; };
static void mutex_init(struct mutex *m) { REQUIRE(!pthread_mutex_init(&m->lock, NULL)); }
struct srcu_struct {
	pthread_mutex_t lock;
	pthread_cond_t changed;
	int readers;
};
typedef struct { pthread_mutex_t lock; pthread_cond_t changed; } wait_queue_head_t;
static int srcu_init_calls, srcu_fail_call, srcu_cleanup_calls;
static int init_srcu_struct(struct srcu_struct *s)
{
	if (++srcu_init_calls == srcu_fail_call)
		return -ENOMEM;
	REQUIRE(!pthread_mutex_init(&s->lock, NULL));
	REQUIRE(!pthread_cond_init(&s->changed, NULL));
	s->readers = 0;
	return 0;
}
static void cleanup_srcu_struct(struct srcu_struct *s)
{
	srcu_cleanup_calls++;
	REQUIRE(s->readers == 0);
	REQUIRE(!pthread_cond_destroy(&s->changed));
	REQUIRE(!pthread_mutex_destroy(&s->lock));
}
static int srcu_read_lock(struct srcu_struct *s)
{
	REQUIRE(!pthread_mutex_lock(&s->lock));
	s->readers++;
	REQUIRE(!pthread_mutex_unlock(&s->lock));
	return 0;
}
static void srcu_read_unlock(struct srcu_struct *s, int token)
{
	REQUIRE(token == 0);
	REQUIRE(!pthread_mutex_lock(&s->lock));
	REQUIRE(s->readers > 0);
	s->readers--;
	REQUIRE(!pthread_cond_broadcast(&s->changed));
	REQUIRE(!pthread_mutex_unlock(&s->lock));
}
static void synchronize_srcu(struct srcu_struct *s)
{
	might_sleep();
	REQUIRE(!pthread_mutex_lock(&s->lock));
	while (s->readers)
		REQUIRE(!pthread_cond_wait(&s->changed, &s->lock));
	REQUIRE(!pthread_mutex_unlock(&s->lock));
}
static void init_waitqueue_head(wait_queue_head_t *w)
{
	REQUIRE(!pthread_mutex_init(&w->lock, NULL));
	REQUIRE(!pthread_cond_init(&w->changed, NULL));
}
#define wait_event(w, condition) do { \
	might_sleep(); \
	REQUIRE(!pthread_mutex_lock(&(w).lock)); \
	while (!(condition)) REQUIRE(!pthread_cond_wait(&(w).changed, &(w).lock)); \
	REQUIRE(!pthread_mutex_unlock(&(w).lock)); \
} while (0)
static void wake_up_all(wait_queue_head_t *w)
{
	REQUIRE(!pthread_mutex_lock(&w->lock));
	REQUIRE(!pthread_cond_broadcast(&w->changed));
	REQUIRE(!pthread_mutex_unlock(&w->lock));
}
struct device { int identity; void *bus; struct device *child; };
struct iommu_domain { int identity; };
struct mhi_recovery_runtime;
struct mhi_controller {
	struct mhi_recovery_runtime *recovery;
	struct mhi_device *mhi_dev;
	bool mission_mode_done;
	int ee;
	uint32_t pm_state;
	void *mhi_ctxt;
	void *sfr, *fbc_image, *rddm_image;
	struct device *cntrl_dev;
};
struct mhi_device {
	struct device dev;
	struct mhi_controller *mhi_cntrl;
	u64 recovery_generation;
	bool recovery_retired;
};
static int mhi_bus_type;
#define to_mhi_device(p) ((struct mhi_device *)(p))
static int device_for_each_child(struct device *dev, void *data,
				int (*callback)(struct device *, void *))
{
	return dev->child ? callback(dev->child, data) : 0;
}

/* ACTUAL_MHI_CONSTANTS */
/* ACTUAL_POLICY_HEADER */
/* ACTUAL_RUNTIME_HEADER */
/* ACTUAL_POLICY */
/* ACTUAL_RUNTIME */

static atomic_int requests, wait_started, wait_finished, sync_started, sync_finished;
static atomic_ullong notified_generation;
static atomic_int hold_request, release_request, detach_finished;
static void request(struct mhi_controller *c, u64 generation)
{
	REQUIRE(c->recovery);
	notified_generation = generation;
	requests++;
	while (atomic_load(&hold_request) && !atomic_load(&release_request))
		usleep(1000);
}
static struct mhi_controller c;
static struct mhi_recovery_runtime r;
static struct device endpoint;
static struct iommu_domain domain;
static struct mhi_device parent, child;

static void setup(void)
{
	memset(&c, 0, sizeof(c));
	memset(&r, 0, sizeof(r));
	parent.mhi_cntrl = child.mhi_cntrl = &c;
	parent.dev.bus = child.dev.bus = &mhi_bus_type;
	c.mhi_dev = &parent;
	c.cntrl_dev = &endpoint;
	REQUIRE(!mhi_recovery_runtime_init(&c, &r, &endpoint, &domain, request));
	/* Typed metadata-constructor peer; dedicated core/IRQ suites run producers. */
	r.core_registered = r.irqs_registered = true;
	REQUIRE(!mhi_recovery_publish_initial(&c));
	mhi_recovery_child_init(&child);
	REQUIRE(child.recovery_generation == 1);
	REQUIRE(!mhi_recovery_transport_ready(&r.epoch, 1));
}
static struct mhi_recovery_witness reset_epoch(void)
{
	unsigned long flags;
	struct mhi_recovery_quiescence q = { .endpoint = &endpoint, .domain = &domain,
		.generation = 1, .submissions_blocked = true, .mmio_drained = true,
		.irqs_drained = true };
	struct mhi_recovery_witness proof = { .endpoint = &endpoint, .domain = &domain,
		.generation = 2, .source_generation = 1, .reset_asserted = true,
		.reset_hold_complete = true, .link_restored = true, .master_clear = true,
		.pbl_fresh = true, .contexts_cleared = true };
	spin_lock_irqsave(&r.lock, flags);
	REQUIRE(!mhi_recovery_admit(&r.epoch, 1));
	REQUIRE(!mhi_recovery_effect_begin(&r.epoch, &q));
	spin_unlock_irqrestore(&r.lock, flags);
	return proof;
}
static void *waiter(void *arg)
{
	(void)arg;
	wait_started = 1;
	mhi_recovery_wait_for_dma(&c, 1);
	wait_finished = 1;
	return NULL;
}
static void *joiner(void *arg)
{
	(void)arg;
	sync_started = 1;
	REQUIRE(!mhi_recovery_synchronize_users(&c));
	sync_finished = 1;
	return NULL;
}
static void *retirement_waiter(void *arg)
{
	(void)arg;
	wait_started = 1;
	mhi_recovery_wait_for_retirement(&c, 1);
	wait_finished = 1;
	return NULL;
}
static void await(atomic_int *value)
{
	for (int i = 0; i < 1000 && !atomic_load(value); i++)
		usleep(1000);
	REQUIRE(atomic_load(value));
}
static void *detacher(void *arg)
{
	(void)arg;
	REQUIRE(!mhi_recovery_detach(&c));
	detach_finished = 1;
	return NULL;
}
static void *requester(void *arg)
{
	(void)arg;
	REQUIRE(!mhi_recovery_request_generation(&c, 1));
	return NULL;
}
static void await_detached(void)
{
	for (int i = 0; i < 1000 && !READ_ONCE(r.detached); i++)
		usleep(1000);
	REQUIRE(READ_ONCE(r.detached));
}
static void finish(void)
{
	REQUIRE(r.operations.readers == 0);
	cleanup_srcu_struct(&r.operations);
	REQUIRE(r.users.readers == 0);
	cleanup_srcu_struct(&r.users);
	REQUIRE(!pthread_mutex_destroy(&r.lock));
	REQUIRE(!pthread_mutex_destroy(&r.irq_lock.lock));
	REQUIRE(!pthread_mutex_destroy(&r.retire_lock.lock));
	REQUIRE(!pthread_mutex_destroy(&r.drain_lock.lock));
	REQUIRE(!pthread_cond_destroy(&r.fence_event.changed));
	REQUIRE(!pthread_mutex_destroy(&r.fence_event.lock));
}

int main(int argc, char **argv)
{
	pthread_t thread;
	struct mhi_recovery_witness proof;
	struct mhi_device next;
	int token, ret;
	REQUIRE(argc == 2);
	parent.mhi_cntrl = child.mhi_cntrl = &c;
	if (!strcmp(argv[1], "legacy")) {
		REQUIRE(mhi_recovery_user_get(&child, false) == 0);
		mhi_recovery_user_put(&c, 0);
		REQUIRE(!mhi_recovery_blocked(&c));
		REQUIRE(mhi_recovery_operation_get(&c) == 0);
		mhi_recovery_operation_put(&c, 0);
		REQUIRE(mhi_recovery_detach(&c) == -EOPNOTSUPP);
		mhi_recovery_wait_for_dma(&c, 0);
		REQUIRE(requests == 0);
		return 0;
	}
	if (!strcmp(argv[1], "first-srcu-fails") || !strcmp(argv[1], "second-srcu-fails")) {
		srcu_fail_call = !strcmp(argv[1], "first-srcu-fails") ? 1 : 2;
		REQUIRE(mhi_recovery_runtime_init(&c, &r, &endpoint, &domain, request) == -ENOMEM);
		REQUIRE(!c.recovery && srcu_init_calls == srcu_fail_call);
		REQUIRE(srcu_cleanup_calls == srcu_fail_call - 1);
		return 0;
	}
	if (!strcmp(argv[1], "unpublished-runtime")) {
		c.mhi_dev = &parent;
		REQUIRE(!mhi_recovery_runtime_init(&c, &r, &endpoint, &domain, request));
		mhi_recovery_child_init(&child);
		REQUIRE(mhi_recovery_blocked(&c));
		REQUIRE(mhi_recovery_user_get(&child, false) == -ESHUTDOWN);
		REQUIRE(mhi_recovery_user_get(&child, true) == -ESHUTDOWN);
		REQUIRE(mhi_recovery_user_get(&parent, true) == -ESHUTDOWN);
		REQUIRE(mhi_recovery_request_generation(&c, 1) == -ESHUTDOWN && !requests);
		r.blocked = false; c.mhi_ctxt = &c;
		REQUIRE(mhi_recovery_power_up_begin(&c, 1) == -ESHUTDOWN && !r.power_up_generation);
		r.blocked = true; c.mhi_ctxt = NULL;
		token = mhi_recovery_operation_get(&c);
		REQUIRE(token > 0); /* Private metadata construction still owns short operations. */
		mhi_recovery_operation_put(&c, token);
		finish();
		return 0;
	}
	if (!strncmp(argv[1], "initial-", 8)) {
		const char *name = argv[1] + 8;
		c.mhi_dev = &parent; c.cntrl_dev = &endpoint;
		REQUIRE(!mhi_recovery_runtime_init(&c, &r, &endpoint, &domain, request));
		REQUIRE(r.initializing && r.blocked && !r.core_registered && !r.irqs_registered);
		r.core_registered = r.irqs_registered = true;
		if (!strcmp(name, "no-core")) r.core_registered = false;
		if (!strcmp(name, "no-irqs")) r.irqs_registered = false;
		if (!strcmp(name, "no-root")) c.mhi_dev = NULL;
		if (!strcmp(name, "enabled")) r.irqs_enabled = true;
		if (!strcmp(name, "context")) c.mhi_ctxt = &c;
		if (!strcmp(name, "sfr")) c.sfr = &c;
		if (!strcmp(name, "fbc")) c.fbc_image = &c;
		if (!strcmp(name, "rddm")) c.rddm_image = &c;
		if (!strcmp(name, "bhi")) r.bhi.image = (struct image_info *)&c;
		if (!strcmp(name, "inflight")) r.bhi.inflight = true;
		if (!strcmp(name, "requested")) r.requested = true;
		if (!strcmp(name, "draining")) r.draining = true;
		if (!strcmp(name, "generation")) r.context_generation = 2;
		if (!strcmp(name, "phase")) r.epoch.phase = MHI_RECOVERY_STARTING;
		if (!strcmp(name, "endpoint")) r.epoch.endpoint = &parent.dev;
		if (!strcmp(name, "domain")) r.epoch.domain = NULL;
		if (!strcmp(name, "detached")) REQUIRE(!mhi_recovery_detach(&c));
		ret = mhi_recovery_publish_initial(&c);
		if (!strcmp(name, "success") || !strcmp(name, "duplicate")) {
			REQUIRE(!ret && !r.initializing && !r.blocked);
			REQUIRE(!r.epoch.dma_fenced && !r.retired_generation && !r.power_up_generation);
			if (!strcmp(name, "duplicate"))
				REQUIRE(mhi_recovery_publish_initial(&c) == -EALREADY && !r.blocked);
		} else REQUIRE(ret < 0 && r.initializing && r.blocked);
		REQUIRE(!requests); finish(); return 0;
	}
	setup();
	if (!strcmp(argv[1], "operation-reader") || !strcmp(argv[1], "blocked-operation")) {
		if (!strcmp(argv[1], "blocked-operation")) mhi_recovery_block(&c);
		token = mhi_recovery_operation_get(&c);
		REQUIRE(token > 0 && r.operations.readers == 1 && !r.users.readers);
		mhi_recovery_operation_put(&c, token);
	} else if (!strcmp(argv[1], "detach-operation")) {
		int user = mhi_recovery_user_get(&child, true);
		token = mhi_recovery_operation_get(&c);
		REQUIRE(user > 0 && token > 0);
		REQUIRE(!pthread_create(&thread, NULL, detacher, NULL));
		await_detached();
		usleep(20000);
		REQUIRE(!detach_finished && r.blocked);
		REQUIRE(mhi_recovery_operation_get(&c) == -ESHUTDOWN);
		mhi_recovery_operation_put(&c, token);
		REQUIRE(!pthread_join(thread, NULL) && detach_finished);
		/* Long cleanup can still owe a physical fence; it cannot delay this gate. */
		REQUIRE(r.users.readers == 1 && !r.epoch.dma_fenced && !r.retired_generation);
		mhi_recovery_user_put(&c, user);
	} else if (!strcmp(argv[1], "detach-notification")) {
		pthread_t notification;
		hold_request = 1;
		REQUIRE(!pthread_create(&notification, NULL, requester, NULL));
		await(&requests);
		REQUIRE(!pthread_create(&thread, NULL, detacher, NULL));
		await_detached();
		usleep(20000);
		REQUIRE(!detach_finished && requests == 1);
		REQUIRE(mhi_recovery_request_generation(&c, 1) == -ESHUTDOWN);
		release_request = 1;
		REQUIRE(!pthread_join(notification, NULL));
		REQUIRE(!pthread_join(thread, NULL) && detach_finished && requests == 1);
	} else if (!strncmp(argv[1], "detached-", 9)) {
		REQUIRE(!mhi_recovery_detach(&c) && r.detached && r.blocked);
		REQUIRE(!mhi_recovery_detach(&c));
		REQUIRE(mhi_recovery_operation_get(&c) == -ESHUTDOWN);
		REQUIRE(!r.epoch.dma_fenced && !r.retired_generation);
		if (!strcmp(argv[1], "detached-users")) {
			REQUIRE(mhi_recovery_user_get(&child, false) == -ESHUTDOWN);
			REQUIRE(mhi_recovery_user_get(&child, true) == -ESHUTDOWN);
		} else if (!strcmp(argv[1], "detached-next")) {
			r.epoch.phase = MHI_RECOVERY_STARTING;
			r.epoch.old_retired = true;
			r.epoch.source_generation = 1;
			r.retired_generation = r.joined_generation = 1;
			r.draining = r.users_drained = true;
			REQUIRE(mhi_recovery_open_next(&c) == -ESHUTDOWN && r.blocked);
		} else if (!strcmp(argv[1], "detached-start")) {
			r.epoch.phase = MHI_RECOVERY_BOOTING;
			c.mhi_ctxt = &c;
			r.blocked = false; /* Isolate the permanent gate from ordinary blocking. */
			REQUIRE(mhi_recovery_power_up_begin(&c, 1) == -ESHUTDOWN && !r.power_up_generation);
		} else if (!strcmp(argv[1], "detached-mission")) {
			c.mission_mode_done = true; c.ee = MHI_EE_AMSS; c.pm_state = MHI_PM_M0;
			r.power_up_generation = 1;
			r.blocked = false;
			REQUIRE(mhi_recovery_mission_ready(&c, 1) == -ESHUTDOWN);
		} else REQUIRE(false);
	} else if (!strcmp(argv[1], "active-reader")) {
		token = mhi_recovery_user_get(&child, false);
		REQUIRE(token > 0 && r.users.readers == 1);
		mhi_recovery_user_put(&c, token);
	} else if (!strcmp(argv[1], "blocked-new-use")) {
		mhi_recovery_block(&c);
		REQUIRE(mhi_recovery_user_get(&child, false) == -ESHUTDOWN);
		REQUIRE(r.users.readers == 0);
	} else if (!strcmp(argv[1], "blocked-cleanup")) {
		mhi_recovery_block(&c);
		token = mhi_recovery_user_get(&child, true);
		REQUIRE(token > 0);
		mhi_recovery_user_put(&c, token);
	} else if (!strcmp(argv[1], "retired-child")) {
		mhi_recovery_child_retired(&child);
		REQUIRE(mhi_recovery_user_get(&child, true) == -ESTALE);
		REQUIRE(mhi_recovery_user_get(&child, false) == -ESTALE);
	} else if (!strcmp(argv[1], "stale-child")) {
		child.recovery_generation = 0;
		REQUIRE(mhi_recovery_user_get(&child, true) == -ESTALE);
	} else if (!strcmp(argv[1], "fence-wait") ||
		   !strcmp(argv[1], "bad-witness") ||
		   !strcmp(argv[1], "failed-fence-retained")) {
		REQUIRE(!pthread_create(&thread, NULL, waiter, NULL));
		await(&wait_started);
		await(&requests);
		REQUIRE(mhi_recovery_blocked(&c) && wait_finished == 0);
		proof = reset_epoch();
		if (!strcmp(argv[1], "bad-witness")) {
			proof.domain = NULL;
			REQUIRE(mhi_recovery_publish_dma(&c, &proof) == -EXDEV);
			REQUIRE(wait_finished == 0);
			proof.domain = &domain;
		}
		if (!strcmp(argv[1], "failed-fence-retained")) {
			proof.contexts_cleared = false;
			REQUIRE(mhi_recovery_publish_dma(&c, &proof) == -EAGAIN);
			usleep(20000);
			REQUIRE(wait_finished == 0 && requests == 1);
			/* No timeout/error lets a synchronous buffer owner return. */
			proof.contexts_cleared = true;
		}
		REQUIRE(!mhi_recovery_publish_dma(&c, &proof));
		REQUIRE(!pthread_join(thread, NULL));
		REQUIRE(wait_finished == 1 && requests == 1);
	} else if (!strcmp(argv[1], "reader-drain")) {
		token = mhi_recovery_user_get(&child, true);
		REQUIRE(token > 0);
		mhi_recovery_child_retired(&child);
		mhi_recovery_block(&c);
		REQUIRE(!pthread_create(&thread, NULL, joiner, NULL));
		await(&sync_started);
		usleep(20000);
		REQUIRE(sync_finished == 0);
		mhi_recovery_user_put(&c, token);
		REQUIRE(!pthread_join(thread, NULL));
		REQUIRE(sync_finished == 1);
	} else if (!strcmp(argv[1], "next-generation") ||
		   !strcmp(argv[1], "stale-request")) {
		mhi_recovery_block(&c);
		proof = reset_epoch();
		REQUIRE(!mhi_recovery_publish_dma(&c, &proof));
		proof.callbacks_drained = true;
		REQUIRE(!mhi_recovery_fence_complete(&r.epoch, &proof));
		mhi_recovery_child_retired(&child);
		REQUIRE(!mhi_recovery_synchronize_users(&c));
		/* This isolated runtime fixture models the old worker as joined;
		 * test-drain.py executes the actual receipt-producing join path.
		 */
		r.joined_generation = 1;
		REQUIRE(!mhi_recovery_mark_retired(&c));
		REQUIRE(!mhi_recovery_starting(&r.epoch));
		REQUIRE(!mhi_recovery_open_next(&c));
		REQUIRE(mhi_recovery_context_generation(&c) == 2);
		REQUIRE(mhi_recovery_user_get(&child, true) == -ESTALE);
		next.mhi_cntrl = &c;
		mhi_recovery_child_init(&next);
		token = mhi_recovery_user_get(&next, false);
		REQUIRE(token > 0);
		mhi_recovery_user_put(&c, token);
		if (!strcmp(argv[1], "stale-request")) {
			REQUIRE(mhi_recovery_request_generation(&c, 1) == -ESTALE);
			REQUIRE(requests == 0 && !r.blocked && !r.requested);
			REQUIRE(!mhi_recovery_request_generation(&c, 2));
			REQUIRE(requests == 1 && notified_generation == 2 && r.blocked);
		}
	} else if (!strcmp(argv[1], "early-reopen")) {
		mhi_recovery_block(&c);
		ret = mhi_recovery_open_next(&c);
		REQUIRE(ret == -EPERM && mhi_recovery_blocked(&c));
	} else if (!strcmp(argv[1], "live-child-refusal")) {
		mhi_recovery_block(&c);
		parent.dev.child = &child.dev;
		REQUIRE(mhi_recovery_synchronize_users(&c) == -EBUSY);
		REQUIRE(!r.draining && !r.users_drained);
	} else if (!strcmp(argv[1], "retirement-not-fence")) {
		mhi_recovery_block(&c);
		REQUIRE(!pthread_create(&thread, NULL, retirement_waiter, NULL));
		await(&wait_started);
		proof = reset_epoch();
		REQUIRE(!mhi_recovery_publish_dma(&c, &proof));
		usleep(20000);
		REQUIRE(wait_finished == 0);
		mhi_recovery_child_retired(&child);
		REQUIRE(!mhi_recovery_synchronize_users(&c));
		proof.callbacks_drained = true;
		REQUIRE(!mhi_recovery_fence_complete(&r.epoch, &proof));
		usleep(20000);
		REQUIRE(wait_finished == 0);
		r.joined_generation = 1;
		REQUIRE(!mhi_recovery_mark_retired(&c));
		REQUIRE(mhi_recovery_request_generation(&c, 1) == -ESTALE);
		REQUIRE(requests == 0);
		REQUIRE(!pthread_join(thread, NULL));
		REQUIRE(wait_finished == 1);
	} else if (!strcmp(argv[1], "completed-buffer-fence")) {
		mhi_recovery_block(&c);
		proof = reset_epoch();
		REQUIRE(!mhi_recovery_publish_dma(&c, &proof));
		mhi_recovery_child_retired(&child);
		REQUIRE(!mhi_recovery_synchronize_users(&c));
		proof.callbacks_drained = true;
		REQUIRE(!mhi_recovery_fence_complete(&r.epoch, &proof));
		r.joined_generation = 1;
		REQUIRE(!mhi_recovery_mark_retired(&c));
		/* Completed retirement is stronger than the earlier DMA fence.
		 * The pure current-epoch policy must still reject a retired ring.
		 */
		REQUIRE(!mhi_recovery_can_return_buffer(&r.epoch, 1));
		REQUIRE(mhi_recovery_buffer_safe(&c, 1));
		REQUIRE(!mhi_recovery_buffer_safe(&c, 0));
		REQUIRE(!mhi_recovery_buffer_safe(&c, 2));
		mhi_recovery_wait_for_dma(&c, 1);
		REQUIRE(!requests);
	} else if (!strcmp(argv[1], "premature-retire")) {
		mhi_recovery_block(&c);
		REQUIRE(mhi_recovery_mark_retired(&c) == -EPERM);
	} else if (!strcmp(argv[1], "worker-not-joined") ||
		   !strcmp(argv[1], "start-without-worker-receipt")) {
		mhi_recovery_block(&c);
		proof = reset_epoch();
		REQUIRE(!mhi_recovery_publish_dma(&c, &proof));
		mhi_recovery_child_retired(&child);
		REQUIRE(!mhi_recovery_synchronize_users(&c));
		proof.callbacks_drained = true;
		REQUIRE(!mhi_recovery_fence_complete(&r.epoch, &proof));
		REQUIRE(r.users_drained && !r.joined_generation);
		REQUIRE(mhi_recovery_mark_retired(&c) == -EPERM && !r.retired_generation);
		if (!strcmp(argv[1], "start-without-worker-receipt")) {
			/* Isolate the final start guard from the prior retirement gate. */
			REQUIRE(!mhi_recovery_retired(&r.epoch));
			r.retired_generation = 1;
			REQUIRE(!mhi_recovery_starting(&r.epoch));
			REQUIRE(mhi_recovery_open_next(&c) == -EPERM && r.blocked);
		}
	} else {
		REQUIRE(false);
	}
	finish();
	printf("PASS: actual runtime lifetime %s\n", argv[1]);
	return 0;
}
