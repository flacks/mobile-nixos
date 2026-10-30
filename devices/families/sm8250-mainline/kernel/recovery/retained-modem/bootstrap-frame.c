/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Jean Lucas <jean@4ray.co> */
/* Real bootstrap acquisition and frame release; endpoint lock is borrowed. */
#define EPROBE_DEFER 517
#define device_lock_assert(d) REQUIRE((d) == &endpoint.dev && locks[5])
static bool mhi_pci_recovery_registration_ready(void) { return !is("registration-not-ready"); }
/* ACTUAL_FRAME */
/* ACTUAL_FUNCTIONS */
int main(int argc, char **argv)
{
	struct mhi_pci_device p = { .mhi_cntrl = { .cntrl_dev = &endpoint.dev,
		.embedded_sbl = true }, .info = &mhi_embedded_sdx55_info,
		.recovery_private = true, .retained_owned = true };
	struct mhi_pci_recovery_frame frame;
	struct mhi_device md = { .dev.registered = true };
	int ret;
	REQUIRE(argc == 2); mode = argv[1]; probe_mode = true; locks[5] = true;
	endpoint.dev.driver = &mhi_pci_driver.driver; endpoint.dev.data = &p;
	if (is("not-private")) p.recovery_private = false;
	if (is("not-closed")) p.retained_owned = false;
	if (is("has-runtime")) p.mhi_cntrl.recovery = &runtime;
	if (is("has-mhi-device")) p.mhi_cntrl.mhi_dev = &md;
	if (is("has-saved-state")) p.pci_state = &endpoint;
	if (is("has-retained-votes")) p.recovery_pm_held = 3;
	if (is("diagnostic")) retained_diagnostic = true;
	if (is("wrong-board")) board = false;
	if (is("wrong-device")) endpoint.device = 0;
	if (is("wrong-subsystem")) endpoint.subsystem_device = 0;
	if (is("vf")) endpoint.is_virtfn = true;
	if (is("bad-profile")) p.mhi_cntrl.fbc_download = true;
	if (is("wrong-host")) host_driver.name = "other";
	if (is("removed")) endpoint.dev.registered = false;
	if (is("wrong-rc")) endpoint_bus.domain = 0;
	if (is("extra-endpoint")) endpoint_bus.devices.singular = false;
	if (is("foreign-pci-owner")) endpoint.dev.data = &runtime;
	if (is("foreign-driver")) endpoint.dev.driver = &host_driver;
	if (is("managed-dma")) mhi_pci_driver.driver_managed_dma = true;
	if (is("domain-type")) domain.type = 0;
	struct device *devs[] = { &host, &root.dev, &endpoint.dev };
	const char *names[] = { "host", "root", "endpoint" };
	unsigned saved_depths[] = { 0, 2, 0 };
	for (unsigned i = 0; i < 3; i++) {
		char name[64];
		snprintf(name, sizeof(name), "inactive-%s", names[i]); if (is(name)) devs[i]->power.runtime_status = 1;
		snprintf(name, sizeof(name), "error-%s", names[i]); if (is(name)) devs[i]->power.runtime_error = -EIO;
		snprintf(name, sizeof(name), "idle-%s", names[i]); if (is(name)) devs[i]->power.idle_notification = true;
		snprintf(name, sizeof(name), "pending-%s", names[i]); if (is(name)) devs[i]->power.request_pending = true;
		snprintf(name, sizeof(name), "depth-full-%s", names[i]); if (is(name)) saved_depths[i] = devs[i]->power.disable_depth = 7;
	}
	ret = mhi_pci_recovery_probe_frame_get(&p, &frame);
	bool success = is("success") || is("park-pre-runtime");
	REQUIRE((ret == 0) == success);
	if (success) {
		REQUIRE(frame.held == 3 && frame.disabled == 3 && frame.domain == &domain);
		REQUIRE(!frame.endpoint_locked && frame.context_generation == 0);
	}
	if (is("park-pre-runtime")) {
		mhi_pci_recovery_frame_put(&frame, true);
		REQUIRE(p.recovery_pm_held == 3 && !p.recovery_pm_context && !pm_puts);
		REQUIRE(p.recovery_pm_domain == &domain && p.recovery_pm_disabled == 3);
		/* Fixture cleanup only; these context-zero refs cannot be promoted. */
		for (unsigned i = 0; i < 3; i++) {
			devs[i]->refs--; devs[i]->power.usage_count--; devs[i]->power.disable_depth--;
		}
		pm_puts = pm_gets; enables = disables; dev_puts = dev_gets;
	} else {
		/* No owner was reserved, and no PCI resources/runtime were created.
		 * The real constructor may drop this empty admission on preflight fail.
		 */
		p.mhi_cntrl.recovery = NULL; p.retained_owned = false;
		mhi_pci_recovery_frame_put(&frame, false);
	}
	for (unsigned i = 0; i < 5; i++) REQUIRE(!locks[i]);
	REQUIRE(locks[5] && !spin_owner);
	int usages[] = { 2, 1, 0 };
	for (unsigned i = 0; i < 3; i++)
		REQUIRE(devs[i]->refs == 1 && devs[i]->power.usage_count == usages[i] &&
			devs[i]->power.disable_depth == saved_depths[i]);
	REQUIRE(pm_gets == pm_puts && disables == enables && dev_gets == dev_puts);
	printf("PASS: actual borrowed-endpoint bootstrap frame %s\n", mode);
	return 0;
}
