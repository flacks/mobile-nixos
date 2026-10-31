/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Jean Lucas <jean@4ray.co> */
/* Typed lock/PM peers check exact ownership; no physical reset is modeled. */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#define REQUIRE(v) do { if (!(v)) { fprintf(stderr, "failed:%d:%s\n", __LINE__, #v); exit(86); } } while (0)
#define __maybe_unused __attribute__((unused))
typedef uint64_t u64;
typedef int spinlock_t;
typedef int wait_queue_head_t;
struct mutex { bool held; };
struct srcu_struct { int unused; };
struct work_struct { int unused; };
struct list_head { bool singular; };
struct device_driver { const char *name; };
struct device {
	struct device *parent;
	int id, refs;
	bool registered;
	struct device_driver *driver;
	void *data;
	struct { int lock, usage_count, runtime_status, runtime_error;
		unsigned int disable_depth:3;
		bool idle_notification, request_pending; } power;
};
struct pci_bus { int number, domain; struct list_head devices; };
struct pci_dev { struct device dev; struct pci_bus *bus; unsigned vendor, device,
	subsystem_vendor, subsystem_device, devfn; bool is_virtfn; int current_state; };
struct pci_host_bridge { struct { struct device *parent; } dev; };
struct pci_driver { struct device_driver driver; bool driver_managed_dma; };
struct iommu_domain { int type; };
struct mhi_controller;
struct mhi_device { struct device dev; };
/* ACTUAL_POLICY_HEADER */
/* ACTUAL_RUNTIME_HEADER */
struct mhi_controller { struct device *cntrl_dev; struct mhi_device *mhi_dev;
	struct mhi_recovery_runtime *recovery; bool embedded_sbl, diagnostic_probe_hold,
	fbc_download; unsigned rddm_size; size_t seg_len; struct work_struct st_worker; };
struct mhi_pci_device {
	struct mhi_controller mhi_cntrl;
	void *info, *pci_state;
	bool retained_owned, recovery_private;
	u64 recovery_handoff_generation;
	struct device *recovery_pm_devs[3];
	struct iommu_domain *recovery_pm_domain;
	u64 recovery_pm_context;
	unsigned recovery_pm_held, recovery_pm_disabled;
	int recovery_result, recovery_abort_result;
	bool recovery_attempted;
};
#define ARRAY_SIZE(v) (sizeof(v) / sizeof((v)[0]))
#define READ_ONCE(v) (v)
#define WRITE_ONCE(v, x) ((v) = (x))
#define IOMMU_DOMAIN_DMA 3
#define PCI_D0 0
#define RPM_ACTIVE 0
#define atomic_read(p) (*(p))
static struct mutex retained_diagnostic_lock;
static bool retained_diagnostic, retained_probe_hold;
static int mhi_embedded_sdx55_info;
static struct device_driver host_driver = { .name = "qcom-pcie" };
static struct pci_driver mhi_pci_driver = { .driver.name = "mhi-pci-generic" };
static struct device host = { .id = 0, .refs = 1, .registered = true,
	.driver = &host_driver, .power = { .usage_count = 2 } };
static struct pci_bus root_bus = { .domain = 2, .devices = { true } };
static struct pci_bus endpoint_bus = { .number = 1, .domain = 2, .devices = { true } };
static struct pci_dev root = { .dev = { .id = 1, .refs = 1, .registered = true,
	.power = { .usage_count = 1, .disable_depth = 2 } }, .bus = &root_bus };
static struct pci_dev endpoint = { .dev = { .id = 2, .refs = 1, .registered = true },
	.bus = &endpoint_bus, .vendor = 0x17cb, .device = 0x0306,
	.subsystem_vendor = 0x17cb, .subsystem_device = 0x010c };
static struct pci_host_bridge bridge = { .dev.parent = &host };
static struct iommu_domain domain = { IOMMU_DOMAIN_DMA }, foreign = { IOMMU_DOMAIN_DMA };
static struct mhi_recovery_runtime runtime;
static bool locks[6], probe_mode;
static void *spin_owner;
static unsigned pm_gets, pm_puts, disables, enables, dev_gets, dev_puts, domain_reads;
static const char *mode;
static bool board = true, injecting = true;
static bool is(const char *name)
{ const char *test = !strncmp(mode, "shutdown-", 9) ? mode + 9 : mode;
  return injecting && !strcmp(test, name); }
static bool in_interrupt(void) { return is("atomic-context"); }
static bool irqs_disabled(void) { return is("irqs-disabled"); }
static void spin_enter(void *lock) { REQUIRE(!spin_owner); spin_owner = lock; }
static void spin_leave(void *lock) { REQUIRE(spin_owner == lock); spin_owner = NULL; }
#define spin_lock_irqsave(p, f) do { (f) = 0; spin_enter(p); } while (0)
#define spin_unlock_irqrestore(p, f) do { (void)(f); spin_leave(p); } while (0)
#define lockdep_assert_held(p) do { if ((void *)(p) == &retained_diagnostic_lock) REQUIRE(retained_diagnostic_lock.held); else REQUIRE(spin_owner == (void *)(p)); } while (0)
static bool mutex_trylock(struct mutex *m)
{ REQUIRE(m == &retained_diagnostic_lock && !m->held); if (is("lock-serial")) return false; return locks[0] = m->held = true; }
static void mutex_unlock(struct mutex *m)
{ REQUIRE(m->held && locks[0] && !locks[1]); locks[0] = m->held = false; }
static bool trylock_system_sleep(unsigned *flags)
{ REQUIRE(locks[0]); if (is("lock-sleep")) return false; *flags = 42; return locks[1] = true; }
static void unlock_system_sleep(unsigned flags)
{ REQUIRE(flags == 42 && locks[1] && !locks[2]); locks[1] = false; }
static bool device_trylock(struct device *d)
{ REQUIRE(d == &host && locks[1]); if (is("lock-host")) return false; return locks[2] = true; }
static void device_unlock(struct device *d)
{ REQUIRE(d == &host && locks[2] && !locks[3]); locks[2] = false; }
static bool pci_trylock_rescan_remove(void)
{ REQUIRE(locks[2]); if (is("lock-rescan")) return false; return locks[3] = true; }
static void pci_unlock_rescan_remove(void)
{ REQUIRE(locks[3] && (!locks[4] || !strncmp(mode, "shutdown-", 9))); locks[3] = false; }
static bool pci_dev_trylock(struct pci_dev *dev)
{ unsigned i = dev == &root ? 4 : 5; REQUIRE(locks[i - 1]); if (locks[i] || is(i == 4 ? "lock-root" : "lock-endpoint")) return false; return locks[i] = true; }
static void pci_dev_unlock(struct pci_dev *dev)
{ unsigned i = dev == &root ? 4 : 5; REQUIRE(strncmp(mode, "shutdown-", 9)); REQUIRE(locks[i] && (i == 5 || !locks[5] || probe_mode)); locks[i] = false; }
static bool of_machine_is_compatible(const char *name)
{ REQUIRE(!strcmp(name, "oneplus,instantnoodle")); return board; }
static struct pci_dev *to_pci_dev(struct device *d)
{ REQUIRE(d == &endpoint.dev); return &endpoint; }
static void *pci_get_drvdata(struct pci_dev *dev) { return dev->dev.data; }
static struct pci_host_bridge *pci_find_host_bridge(struct pci_bus *bus)
{ REQUIRE(bus == &endpoint_bus); return &bridge; }
static struct pci_dev *pci_upstream_bridge(struct pci_dev *dev)
{ REQUIRE(dev == &endpoint); return &root; }
static bool device_is_registered(struct device *dev) { return dev->registered; }
static int pci_domain_nr(struct pci_bus *bus) { return bus->domain; }
static bool list_is_singular(struct list_head *list) { return list->singular; }
static struct iommu_domain *iommu_get_domain_for_dev(struct device *dev)
{
	REQUIRE(dev == &endpoint.dev); domain_reads++;
	if (is("domain-null")) return NULL;
	if (is("domain-change") && domain_reads > 1) return &foreign;
	if (is("late-detach") && domain_reads > 1) runtime.detached = true;
	if (is("adopt-domain")) return &foreign;
	return &domain;
}
static void all_locked(void) { for (unsigned i = 0; i < 6; i++) REQUIRE(locks[i]); }
static struct device *get_device(struct device *d)
{ all_locked(); d->refs++; dev_gets++; return d; }
static void put_device(struct device *d)
{ REQUIRE(locks[0] && locks[1] && !spin_owner && d->refs > 1); d->refs--; dev_puts++; }
static void pm_runtime_get_noresume(struct device *d)
{ all_locked(); REQUIRE(spin_owner == &d->power.lock); d->power.usage_count++; pm_gets++; }
static void __pm_runtime_disable(struct device *d, bool resume)
{
	all_locked(); REQUIRE(!spin_owner && !resume && d->power.usage_count > 0);
	REQUIRE(d->power.runtime_status == RPM_ACTIVE && !d->power.runtime_error);
	REQUIRE(!d->power.idle_notification && !d->power.request_pending);
	d->power.disable_depth++; disables++;
}
static void pm_runtime_enable(struct device *d)
{ all_locked(); REQUIRE(!spin_owner && d->power.disable_depth > 0); d->power.disable_depth--; enables++; }
static void pm_runtime_put_noidle(struct device *d)
{ REQUIRE(locks[0] && locks[1] && !spin_owner && d->power.usage_count > 0); d->power.usage_count--; pm_puts++; }

/* ACTUAL_FRAME */
/* ACTUAL_FUNCTIONS */

static void baseline(void)
{
	struct device *devs[] = { &host, &root.dev, &endpoint.dev };
	int usages[] = { 2, 1, 0 }, depths[] = { 0, 2, 0 };
	if (!strcmp(mode, "adopt-owned-full")) depths[0] = 6;
	for (unsigned i = 0; i < 3; i++) {
		char full[64];
		snprintf(full, sizeof(full), "depth-full-%s", (const char *[]){ "host", "root", "endpoint" }[i]);
		if (is(full)) depths[i] = 7;
		REQUIRE(devs[i]->refs == 1 && devs[i]->power.usage_count == usages[i]);
		REQUIRE(devs[i]->power.disable_depth == depths[i]);
	}
	for (unsigned i = 0; i < 6; i++) REQUIRE(!locks[i]);
	REQUIRE(!spin_owner && pm_gets == pm_puts && disables == enables && dev_gets == dev_puts);
}

int main(int argc, char **argv)
{
	struct mhi_device md = { .dev.registered = true };
	struct mhi_pci_device p = { .mhi_cntrl = { .cntrl_dev = &endpoint.dev,
		.mhi_dev = &md, .embedded_sbl = true, .recovery = &runtime },
		.info = &mhi_embedded_sdx55_info, .pci_state = &endpoint };
	struct mhi_pci_recovery_frame frame;
	u64 expected = 1;
	int ret;
	REQUIRE(argc == 2); mode = argv[1];
	endpoint.dev.driver = &mhi_pci_driver.driver; endpoint.dev.data = &p;
	runtime.context_generation = runtime.epoch.generation = 1;
	runtime.epoch.endpoint = &endpoint.dev; runtime.epoch.domain = &domain;
	if (is("disabled")) p.mhi_cntrl.recovery = NULL;
	if (is("detached")) runtime.detached = true;
	if (is("diagnostic")) retained_diagnostic = true;
	if (is("wrong-board")) board = false;
	if (is("wrong-device")) endpoint.device = 0;
	if (is("wrong-subsystem")) endpoint.subsystem_device = 0;
	if (is("vf")) endpoint.is_virtfn = true;
	if (is("bad-profile")) p.mhi_cntrl.fbc_download = true;
	if (is("missing-baseline")) p.pci_state = NULL;
	if (is("wrong-host")) host_driver.name = "other";
	if (is("removed")) endpoint.dev.registered = false;
	if (is("wrong-rc")) endpoint_bus.domain = 0;
	if (is("extra-endpoint")) endpoint_bus.devices.singular = false;
	if (is("foreign-pci-owner")) endpoint.dev.data = &runtime;
	if (is("foreign-driver")) endpoint.dev.driver = &host_driver;
	if (is("managed-dma")) mhi_pci_driver.driver_managed_dma = true;
	if (is("domain-type")) domain.type = 0;
	if (is("stale-context")) expected = 0;
	struct device *devs[] = { &host, &root.dev, &endpoint.dev };
	const char *names[] = { "host", "root", "endpoint" };
	for (unsigned i = 0; i < 3; i++) {
		char name[64];
		snprintf(name, sizeof(name), "inactive-%s", names[i]); if (is(name)) devs[i]->power.runtime_status = 1;
		snprintf(name, sizeof(name), "error-%s", names[i]); if (is(name)) devs[i]->power.runtime_error = -EIO;
		snprintf(name, sizeof(name), "idle-%s", names[i]); if (is(name)) devs[i]->power.idle_notification = true;
		snprintf(name, sizeof(name), "pending-%s", names[i]); if (is(name)) devs[i]->power.request_pending = true;
		snprintf(name, sizeof(name), "depth-full-%s", names[i]); if (is(name)) devs[i]->power.disable_depth = 7;
	}
	if (!strncmp(mode, "shutdown-", 9)) {
		bool success = is("restart") || is("halt") || is("poweroff") ||
			is("retain") || is("duplicate-release") || is("adopted");
		system_state = is("halt") ? SYSTEM_HALT : is("poweroff") ? SYSTEM_POWER_OFF :
			is("running") ? SYSTEM_RUNNING : is("suspend") ? SYSTEM_SUSPEND : SYSTEM_RESTART;
		endpoint.dev.parent = is("parent") ? &host : &root.dev;
		locks[4] = locks[5] = true;
		ret = mhi_pci_recovery_shutdown_frame_get(&p, expected, &frame);
		if (success) {
			REQUIRE(!ret && !frame.root_locked && !frame.endpoint_locked);
			REQUIRE(pm_gets == 3 && disables == 3 && dev_gets == 3);
			mhi_pci_recovery_frame_put(&frame, is("retain") || is("adopted"));
			if (is("duplicate-release")) mhi_pci_recovery_frame_put(&frame, false);
			if (is("retain") || is("adopted")) {
				REQUIRE(p.recovery_pm_held == 3 && p.recovery_pm_context == 1);
				injecting = false;
				REQUIRE(!mhi_pci_recovery_shutdown_frame_get(&p, 1, &frame));
				REQUIRE(frame.adopted && pm_gets == 3 && dev_gets == 3);
				mhi_pci_recovery_frame_put(&frame, false);
			}
		} else {
			REQUIRE(ret < 0 && !p.recovery_pm_held);
		}
		REQUIRE(locks[4] && locks[5]);
		locks[4] = locks[5] = false;
		baseline();
		printf("PASS: actual borrowed shutdown frame %s\n", mode);
		return 0;
	}

	/* Retained-frame faults are applied only after the first successful get. */
	bool retention = is("retain") || is("duplicate-retain") || is("forced-retain") || !strncmp(mode, "adopt-", 6) || is("partial-retained-record");
	if (retention) injecting = false;
	ret = mhi_pci_recovery_frame_get(&p, expected, &frame);
	if (!strncmp(mode, "pre-runtime-", 12)) {
		REQUIRE(!ret && pm_gets == 3 && disables == 3 && dev_gets == 3);
		p.mhi_cntrl.recovery = NULL;
		p.recovery_private = true;
		p.retained_owned = !is("pre-runtime-release");
		mhi_pci_recovery_frame_put(&frame, is("pre-runtime-retain"));
		if (is("pre-runtime-release")) baseline();
		else {
			REQUIRE(p.recovery_pm_held == 3 && p.recovery_pm_disabled == 3);
			REQUIRE(p.recovery_pm_context == 0 && p.recovery_pm_domain == &domain);
			REQUIRE(!pm_puts && !enables && !dev_puts);
			for (unsigned i = 0; i < 6; i++) REQUIRE(!locks[i]);
			if (is("pre-runtime-duplicate")) {
				mhi_pci_recovery_frame_put(&frame, false);
				REQUIRE(p.recovery_pm_held == 3 && !pm_puts);
			}
			/* Fixture-only cleanup restores the artificial state used to
			 * obtain the frame. Production cannot promote context-zero votes.
			 */
			p.mhi_cntrl.recovery = &runtime; p.recovery_pm_context = 1;
			p.retained_owned = false;
			REQUIRE(!mhi_pci_recovery_frame_get(&p, 1, &frame));
			mhi_pci_recovery_frame_put(&frame, false); baseline();
		}
	} else if (!strcmp(mode, "success") || !strcmp(mode, "duplicate-release") || is("launched-release")) {
		REQUIRE(!ret && pm_gets == 3 && disables == 3 && dev_gets == 3);
		if (is("launched-release")) mhi_pci_recovery_frame_launch(&frame);
		mhi_pci_recovery_frame_put(&frame, false); baseline();
		if (is("duplicate-release")) { mhi_pci_recovery_frame_put(&frame, false); baseline(); }
	} else if (retention) {
		REQUIRE(!ret); injecting = true;
		bool launched = !strncmp(mode, "adopt-launched", 14);
		unsigned prefix = launched ? 0 : is("adopt-prefix-one") || is("adopt-missing-disable") ? 1 : is("adopt-prefix-two") ? 2 : 3;
		if (launched) mhi_pci_recovery_frame_launch(&frame);
		else while (frame.disabled > prefix) pm_runtime_enable(frame.pm_devs[--frame.disabled]);
		if (is("forced-retain")) runtime.blocked = p.retained_owned = true;
		mhi_pci_recovery_frame_put(&frame, !is("forced-retain"));
		if (is("duplicate-retain")) mhi_pci_recovery_frame_put(&frame, false);
		REQUIRE(p.recovery_pm_held == 3 && p.recovery_pm_disabled == prefix);
		REQUIRE(pm_gets == 3 && !pm_puts && enables == 3 - prefix && !dev_puts);
		for (unsigned i = 0; i < 6; i++) REQUIRE(!locks[i]);
		if (is("adopt-context")) runtime.context_generation = expected = 2;
		if (is("adopt-device")) p.recovery_pm_devs[0] = &root.dev;
		if (is("adopt-inactive")) host.power.runtime_status = 1;
		if (is("partial-retained-record")) p.recovery_pm_held = 2;
		if (is("adopt-disabled-overflow")) p.recovery_pm_disabled = 4;
		if (is("adopt-missing-disable")) host.power.disable_depth = 0;
		if (is("adopt-owned-full")) host.power.disable_depth = 7;
		bool bad_launched = false;
		for (unsigned i = 0; i < 3; i++) {
			char name[64];
			snprintf(name, sizeof(name), "adopt-launched-inactive-%s", names[i]);
			if (is(name)) { devs[i]->power.runtime_status = 1; bad_launched = true; }
			snprintf(name, sizeof(name), "adopt-launched-no-usage-%s", names[i]);
			if (is(name)) { devs[i]->power.usage_count = 0; bad_launched = true; }
			snprintf(name, sizeof(name), "adopt-launched-depth-full-%s", names[i]);
			if (is(name)) { devs[i]->power.disable_depth = 7; bad_launched = true; }
		}
		ret = mhi_pci_recovery_frame_get(&p, expected, &frame);
		if (is("retain") || is("duplicate-retain") || is("forced-retain") ||
			(launched && !bad_launched) || is("adopt-prefix-one") || is("adopt-prefix-two") || is("adopt-owned-full")) {
			REQUIRE(!ret && !p.recovery_pm_held && pm_gets == 3 && disables == 6 - prefix && dev_gets == 3);
			if (is("forced-retain")) {
				runtime.epoch.old_retired = true; runtime.epoch.generation = 2;
				runtime.epoch.source_generation = 1;
				runtime.retired_generation = 1; p.recovery_handoff_generation = 2;
			}
			mhi_pci_recovery_frame_put(&frame, false);
		} else {
			REQUIRE(ret < 0 && p.recovery_pm_held && pm_gets == 3 && !pm_puts && enables == 3 - prefix && !dev_puts);
			/* Repair only injected metadata/state to release the test lease. */
			injecting = false; runtime.context_generation = 1;
			p.recovery_pm_devs[0] = &host; p.recovery_pm_held = 3;
			if (!strcmp(mode, "adopt-disabled-overflow")) p.recovery_pm_disabled = 3;
			if (!strcmp(mode, "adopt-missing-disable")) host.power.disable_depth = 1;
			int owned_usages[] = { 3, 2, 1 };
			for (unsigned i = 0; i < 3; i++) {
				devs[i]->power.runtime_status = RPM_ACTIVE;
				devs[i]->power.usage_count = owned_usages[i];
				char name[64];
				snprintf(name, sizeof(name), "adopt-launched-depth-full-%s", names[i]);
				if (!strcmp(mode, name)) devs[i]->power.disable_depth = (i == 1 ? 2 : 0) + (i < p.recovery_pm_disabled);
			}
			REQUIRE(!mhi_pci_recovery_frame_get(&p, 1, &frame));
			mhi_pci_recovery_frame_put(&frame, false);
		}
		baseline();
	} else {
		REQUIRE(ret < 0 && !p.recovery_pm_held);
		if (is("detached")) REQUIRE(!pm_gets && !domain_reads);
		baseline();
	}
	printf("PASS: actual owner frame %s\n", mode);
	return 0;
}
