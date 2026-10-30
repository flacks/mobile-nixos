/* SPDX-License-Identifier: GPL-2.0-only */
/* Host plumbing substitutes hardware; callback bodies come from the kernel. */
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct device { int unused; };
struct work_struct { int unused; };
struct mhi_controller { struct device *cntrl_dev; bool embedded_sbl; void *recovery; };
struct mhi_pci_device {
	bool retained_owned;
	struct mhi_controller mhi_cntrl;
	struct work_struct recovery_work;
	int health_check_timer;
	unsigned long status;
	void *pci_state;
};
struct pci_dev { struct device dev; bool is_virtfn; void *data; };

#define container_of(p, type, member) \
	((type *)((char *)(p) - offsetof(type, member)))
#define to_pci_dev(p) container_of(p, struct pci_dev, dev)
#define pci_get_drvdata(p) ((p)->data)
#define READ_ONCE(x) (x)
#define MHI_PCI_DEV_STARTED 0
#define PCI_D0 0
#define HEALTH_CHECK_PERIOD 2
#define jiffies 1
#define dev_warn(...) ((void)0)
#define dev_dbg(...) ((void)0)
#define dev_err(...) ((void)0)

static bool alive, prepared, powered, polling, mission;
static void mhi_recovery_request(struct mhi_controller *c)
{
	(void)c;
	assert(!"legacy callback must not use an operational owner");
}
static int prepare_error, start_error, async_calls, sync_calls;
static int reset_calls, unprepare_calls, timer_calls, power_down_calls;

static void set_bit(int bit, unsigned long *status) { *status |= 1UL << bit; }
static bool test_bit(int bit, const unsigned long *status)
{
	return *status & (1UL << bit);
}

static bool test_and_clear_bit(int bit, unsigned long *status)
{
	bool was_set = test_bit(bit, status);

	*status &= ~(1UL << bit);
	return was_set;
}

static void timer_delete(int *timer) { (void)timer; }
static void pm_runtime_forbid(struct device *dev) { (void)dev; }
static void pci_set_power_state(struct pci_dev *pdev, int state)
{
	(void)pdev;
	(void)state;
}
static void pci_load_saved_state(struct pci_dev *pdev, void *state)
{
	(void)pdev;
	(void)state;
}
static void pci_restore_state(struct pci_dev *pdev) { (void)pdev; }
static bool mhi_pci_is_alive(struct mhi_controller *cntrl)
{
	(void)cntrl;
	return alive;
}
static int mhi_prepare_for_power_up(struct mhi_controller *cntrl)
{
	(void)cntrl;
	assert(!prepared);
	if (!prepare_error)
		prepared = true;
	return prepare_error;
}
static void mhi_unprepare_after_power_down(struct mhi_controller *cntrl)
{
	(void)cntrl;
	assert(prepared && !powered);
	prepared = false;
	unprepare_calls++;
}
static void mhi_power_down(struct mhi_controller *cntrl, bool graceful)
{
	(void)cntrl;
	(void)graceful;
	assert(prepared);
	powered = false;
	mission = false;
	power_down_calls++;
}
static int mhi_async_power_up(struct mhi_controller *cntrl)
{
	(void)cntrl;
	assert(prepared && !powered);
	async_calls++;
	if (!start_error)
		powered = true;
	return start_error;
}
static int mhi_sync_power_up(struct mhi_controller *cntrl)
{
	int ret;

	sync_calls++;
	ret = mhi_async_power_up(cntrl);
	if (ret)
		return ret;
	/* Mission cannot arrive before the caller releases the loader/poller. */
	if (cntrl->embedded_sbl) {
		mhi_power_down(cntrl, false);
		return -ETIMEDOUT;
	}
	mission = true;
	return 0;
}
static void mhi_pci_poll_stop(struct mhi_pci_device *pdev)
{
	(void)pdev;
	polling = false;
}
static void mhi_pci_poll_start(struct mhi_pci_device *pdev)
{
	assert(test_bit(MHI_PCI_DEV_STARTED, &pdev->status));
	assert(prepared && powered);
	polling = true;
}
static void mod_timer(int *timer, int expiry)
{
	(void)timer;
	(void)expiry;
	timer_calls++;
}
static int pci_try_reset_function(struct pci_dev *pdev)
{
	(void)pdev;
	assert(!prepared && !powered && !polling);
	reset_calls++;
	return -EIO;
}

/* RECOVERY CALLBACKS */

int main(int argc, char **argv)
{
	struct mhi_pci_device mhi = { 0 };
	struct pci_dev pci = { .data = &mhi };
	bool recovery, success;

	assert(argc == 3);
	recovery = !strcmp(argv[1], "recovery");
	success = !strcmp(argv[2], "embedded") || !strcmp(argv[2], "generic");
	mhi.mhi_cntrl.cntrl_dev = &pci.dev;
	mhi.mhi_cntrl.embedded_sbl = strcmp(argv[2], "generic") != 0;
	alive = strcmp(argv[2], "offline") != 0;
	prepare_error = !strcmp(argv[2], "prepare-failure") ? -ENOMEM : 0;
	start_error = !strcmp(argv[2], "start-failure") ? -EIO : 0;
	if (!strcmp(argv[2], "owned")) {
		mhi.retained_owned = true;
		mhi_pci_recovery_work(&mhi.recovery_work);
		mhi_pci_reset_done(&pci);
		assert(!prepared && !powered && !polling && !timer_calls);
		assert(!reset_calls && !async_calls && !sync_calls && !unprepare_calls);
		printf("PASS: quarantine blocks %s\n", argv[1]);
		return 0;
	}
	if (recovery) {
		prepared = powered = polling = true;
		set_bit(MHI_PCI_DEV_STARTED, &mhi.status);
		mhi_pci_recovery_work(&mhi.recovery_work);
	} else {
		mhi_pci_reset_done(&pci);
	}
	if (success) {
		if (!test_bit(MHI_PCI_DEV_STARTED, &mhi.status) || !polling) {
			fprintf(stderr, "%s/%s: firmware loader cannot progress after callback\n",
				argv[1], argv[2]);
			return 1;
		}
		assert(prepared && powered && timer_calls == 1 && !reset_calls);
		assert(async_calls == 1);
		assert(sync_calls == !mhi.mhi_cntrl.embedded_sbl);
		if (mhi.mhi_cntrl.embedded_sbl) {
			assert(!mission);
			/* Deferred loader is now allowed to complete firmware transfer. */
			mission = true;
		}
		assert(mission);
	} else {
		assert(!prepared && !powered && !polling && !timer_calls);
		assert(!test_bit(MHI_PCI_DEV_STARTED, &mhi.status));
		assert(reset_calls == recovery);
		assert(async_calls == (start_error != 0));
		assert(unprepare_calls == recovery + (start_error != 0));
	}
	printf("PASS: %s/%s\n", argv[1], argv[2]);
	return 0;
}
