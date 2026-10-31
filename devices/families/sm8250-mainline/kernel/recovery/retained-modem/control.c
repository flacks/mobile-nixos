/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Jean Lucas <jean@4ray.co> */
/* Real parser/status/dispatch/request body. Sysfs/capability and hardware
 * actions are typed leaves here; real startup/recovery are composed separately.
 */
#include <stdarg.h>
#include <stddef.h>
#include <sys/types.h>
#define U64_MAX UINT64_MAX
#define CAP_SYS_ADMIN 21
#define PAGE_SIZE 4096
#define ERR_PTR(v) ((void *)(intptr_t)(v))
#define IS_ERR(v) ((intptr_t)(v) < 0)
#define PTR_ERR(v) ((intptr_t)(v))
#define container_of(v, type, member) ((type *)((char *)(v) - offsetof(type, member)))
typedef unsigned short umode_t;
struct attribute { const char *name; umode_t mode; };
struct device_attribute { struct attribute attr; };
struct attribute_group { struct attribute **attrs; umode_t (*is_visible)(struct kobject *,struct attribute *,int); };
#define DEVICE_ATTR(n,m,show,store) struct device_attribute dev_attr_##n = { .attr = { #n, m } }
static struct device *kobj_to_dev(struct kobject *k) { return container_of(k,struct device,kobj); }
enum { SYSTEM_RUNNING, SYSTEM_RESTART };
static int system_state = SYSTEM_RUNNING;
/* ACTUAL_FEATURE_PARAMETER */
static bool retained_bootstrap, retained_transport;
static struct mhi_pci_device *active_owner;
static struct kernfs_node directory_node = { 1 }, status_node = { 1 };
static unsigned node_gets, node_puts, notices, first_calls, start_calls, recover_calls;
static bool control_active, reentered;
/* ACTUAL_TYPES */
static int mhi_pci_recovery_observe(struct mhi_pci_device *p);
static bool capable(int cap) { REQUIRE(cap == CAP_SYS_ADMIN); return !is("write-no-cap"); }
static void *dev_get_drvdata(struct device *dev) { return dev->data; }
static int sysfs_emit(char *buf, const char *fmt, ...)
{ va_list ap; va_start(ap, fmt); int n = vsnprintf(buf, PAGE_SIZE, fmt, ap); va_end(ap); REQUIRE(n >= 0 && n < PAGE_SIZE); return n; }
static struct kernfs_node *sysfs_get_dirent(struct kernfs_node *parent, const char *name)
{
	REQUIRE(!spin_owner && parent == &directory_node && !strcmp(name, "operational_recovery_status"));
	node_gets++;
	if (is("write-missing-node")) return NULL;
	status_node.refs++;
	if (is("write-late-detach")) runtime.detached = true;
	if (is("observe-race") && !reentered) { reentered = true; REQUIRE(!mhi_pci_recovery_observe(active_owner)); }
	return &status_node;
}
static void sysfs_put(struct kernfs_node *node)
{ REQUIRE(!spin_owner && node == &status_node && node->refs > 1); node->refs--; node_puts++; }
static void sysfs_notify_dirent(struct kernfs_node *node)
{
	REQUIRE(!spin_owner && node == &status_node && node->refs >= 2);
	REQUIRE(control_active || runtime.operations.readers > 0);
	notices++;
}
static int srcu_read_lock(struct srcu_struct *s) { s->readers++; return 0; }
static void srcu_read_unlock(struct srcu_struct *s, int token) { REQUIRE(token == 0 && s->readers > 0); s->readers--; }
static int mhi_pci_recovery_first_start(struct mhi_pci_device *p, u64 generation)
{ REQUIRE(control_active && p == active_owner && generation == 1 && p->recovery_status_node); first_calls++; return is("write-cached-error") ? -EIO : 0; }
static int mhi_pci_recovery_start(struct mhi_pci_device *p, u64 generation)
{ REQUIRE(control_active && p == active_owner && p->recovery_status_node); start_calls++; return generation == runtime.epoch.generation ? 0 : -ESTALE; }
static int mhi_pci_recovery_run(struct mhi_pci_device *p, u64 generation)
{ REQUIRE(control_active && p == active_owner && p->recovery_status_node); recover_calls++; return generation == runtime.context_generation ? 0 : -ESTALE; }
/* ACTUAL_RUNTIME */
/* ACTUAL_CONTROL */
/* ACTUAL_VISIBILITY */
int main(int argc, char **argv)
{
	struct mhi_device md = { .dev.registered = true };
	struct mhi_pci_device p = { .mhi_cntrl = { .cntrl_dev = &endpoint.dev,
		.mhi_dev = &md, .recovery = &runtime }, .info = &mhi_embedded_sdx55_info,
		.recovery_private = true, .recovery_resources.published = true,
		.recovery_result = -ENODATA, .recovery_abort_result = -ENODATA };
	REQUIRE(argc == 2); mode = argv[1]; active_owner = &p; endpoint.dev.data = &p;
	if (is("feature-default")) { REQUIRE(!operational_recovery); return 0; }
	operational_recovery = true;
	endpoint.dev.kobj.sd = &directory_node;
	runtime.epoch.generation = runtime.context_generation = 1;
	runtime.epoch.endpoint = &endpoint.dev; runtime.epoch.domain = &domain;
	runtime.epoch.phase = MHI_RECOVERY_BOOTING;
	runtime.core_registered = runtime.irqs_registered = true;
	runtime.request = mhi_pci_recovery_requested;
	if (!strncmp(mode, "visible-", 8)) {
		struct attribute unknown = { "unknown", 0777 };
		struct attribute *attr = is("visible-control") ? &dev_attr_operational_recovery_control.attr :
			is("visible-unknown") ? &unknown : &dev_attr_operational_recovery_status.attr;
		if (is("visible-disabled")) operational_recovery = false;
		if (is("visible-generic")) p.info = NULL;
		if (is("visible-private")) p.recovery_private = false;
		if (is("visible-null")) endpoint.dev.data = NULL;
		if (is("visible-mixed")) retained_transport = true;
		umode_t value = mhi_pci_operational_visible(&endpoint.dev.kobj, attr, 0);
		REQUIRE(value == (is("visible-status") ? 0400 : is("visible-control") ? 0200 : 0));
	} else if (!strncmp(mode, "parse-", 6)) {
		struct mhi_pci_recovery_command command = { .generation = 88 };
		const char *text = "v1 start 1\n"; size_t length;
		if (is("parse-recover")) text = "v1 recover 2";
		if (is("parse-max")) text = "v1 recover 18446744073709551615\n";
		if (is("parse-empty")) text = "";
		if (is("parse-zero")) text = "v1 start 0";
		if (is("parse-leading-zero")) text = "v1 start 01";
		if (is("parse-overflow")) text = "v1 recover 18446744073709551616";
		if (is("parse-sign")) text = "v1 start +1";
		if (is("parse-version")) text = "v2 start 1";
		if (is("parse-action")) text = "v1 reset 1";
		if (is("parse-tab")) text = "v1 start\t1";
		if (is("parse-extra")) text = "v1 start 1 force";
		if (is("parse-double-newline")) text = "v1 start 1\n\n";
		if (is("parse-nul")) text = "v1 start 1\0force";
		if (is("parse-oversize")) text = "v1 start 11111111111111111111111111";
		if (is("parse-missing")) text = "v1 start ";
		length = is("parse-nul") ? 16 : strlen(text);
		int ret = mhi_pci_recovery_parse(is("parse-null") ? NULL : text, length, &command);
		bool ok = is("parse-start") || is("parse-recover") || is("parse-max");
		REQUIRE((ret == 0) == ok);
		if (ok) REQUIRE(command.generation == (is("parse-start") ? 1 : is("parse-max") ? U64_MAX : 2));
		else REQUIRE(command.generation == 88);
	} else if (!strncmp(mode, "status-", 7)) {
		char buf[PAGE_SIZE];
		if (!is("status-booting")) { runtime.epoch.phase = MHI_RECOVERY_TRANSPORT_READY; runtime.power_up_generation = 1; runtime.irqs_enabled = true; }
		if (is("status-blocked")) runtime.blocked = true;
		if (is("status-unclaimed")) runtime.power_up_generation = 0;
		if (is("status-detached")) runtime.detached = true;
		if (is("status-initializing")) runtime.initializing = true;
		if (is("status-no-runtime")) p.mhi_cntrl.recovery = NULL;
		if (is("status-unknown")) runtime.epoch.phase = 999;
		ssize_t n = operational_recovery_status_show(&endpoint.dev, NULL, buf);
		REQUIRE(n > 0 && n < PAGE_SIZE && !node_gets && !notices);
		fputs(buf, stdout);
	} else if (!strncmp(mode, "observe-", 8)) {
		REQUIRE(!mhi_pci_recovery_observe(&p) && p.recovery_status_node == &status_node);
		if (is("observe-duplicate")) REQUIRE(!mhi_pci_recovery_observe(&p));
		REQUIRE(status_node.refs == 2 && node_gets == (is("observe-race") ? 2u : 1u));
		REQUIRE(node_puts == (is("observe-race") ? 1u : 0u));
	} else if (!strncmp(mode, "notify-", 7)) {
		if (!is("notify-no-node")) REQUIRE(!mhi_pci_recovery_observe(&p));
		if (is("notify-detached")) runtime.detached = true;
		int ret = mhi_recovery_request_generation(&p.mhi_cntrl, is("notify-stale") ? 2 : 1);
		bool ok = !is("notify-stale") && !is("notify-detached");
		REQUIRE((ret == 0) == ok && !runtime.operations.readers);
		REQUIRE(notices == (unsigned)(ok && !is("notify-no-node")));
		if (ok) { REQUIRE(runtime.requested && runtime.blocked); REQUIRE(!mhi_recovery_request_generation(&p.mhi_cntrl, 1)); REQUIRE(notices == (unsigned)!is("notify-no-node")); }
	} else {
		const char *text = "v1 start 1\n";
		if (is("write-start2")) { text = "v1 start 2\n"; runtime.epoch.generation = 2; }
		if (is("write-recover")) text = "v1 recover 1\n";
		if (is("write-stale")) text = "v1 recover 2\n";
		if (is("write-disabled")) operational_recovery = false;
		if (is("write-diagnostic")) retained_diagnostic = true;
		if (is("write-hold")) retained_probe_hold = true;
		if (is("write-bootstrap")) retained_bootstrap = true;
		if (is("write-transport")) retained_transport = true;
		if (is("write-generic")) p.info = NULL;
		if (is("write-not-private")) p.recovery_private = false;
		if (is("write-wrong-device")) p.mhi_cntrl.cntrl_dev = &host;
		if (is("write-no-runtime")) p.mhi_cntrl.recovery = NULL;
		if (is("write-detached")) runtime.detached = true;
		if (is("write-initializing")) runtime.initializing = true;
		if (is("write-unpublished")) p.recovery_resources.published = false;
		if (is("write-shutdown")) system_state = SYSTEM_RESTART;
		if (is("write-malformed")) text = "v1 start 1 force";
		control_active = true;
		ssize_t ret = operational_recovery_control_store(&endpoint.dev, NULL, text, strlen(text));
		control_active = false;
		bool dispatched = is("write-start1") || is("write-start2") || is("write-recover") || is("write-stale") || is("write-cached-error");
		bool success = dispatched && !is("write-stale") && !is("write-cached-error");
		REQUIRE((ret >= 0) == success);
		REQUIRE(first_calls + start_calls + recover_calls == (unsigned)dispatched);
		if (dispatched) {
			REQUIRE(first_calls == (unsigned)(is("write-start1") || is("write-cached-error")));
			REQUIRE(start_calls == (unsigned)is("write-start2"));
			REQUIRE(recover_calls == (unsigned)(is("write-recover") || is("write-stale")));
		}
		if (success) REQUIRE(ret == (ssize_t)strlen(text));
		if (is("write-cached-error")) REQUIRE(ret == -EIO);
		if (!dispatched) REQUIRE(!notices);
		REQUIRE(status_node.refs == 1 + (p.recovery_status_node != NULL));
	}
	REQUIRE(!spin_owner && !runtime.operations.readers && !pm_gets && !dev_gets);
	return 0;
}
