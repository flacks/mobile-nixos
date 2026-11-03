/* SPDX-License-Identifier: GPL-2.0-only */
/* Actual QCOM ownership entry/return, with a synthetic controller peer. */
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
typedef uint32_t u32;
typedef uint64_t u64;
#define CONFIG_PCIE_QCOM 1
#define IS_BUILTIN(v) (v)
#define PCIBIOS_DEVICE_NOT_FOUND 0x86
#define PCI_VENDOR_ID 0
#define PCI_COMMAND 4
#define PCI_COMMAND_MASTER 4
#define PCI_COMMAND_MEMORY 2
#define IOMMU_DOMAIN_DMA 3
#define PCI_DEVFN(slot, fn) (((slot) << 3) | (fn))
#define dev_info(...) ((void)0)
#define dev_err(dev, ...) ((void)(dev), (void)snprintf(NULL, 0, __VA_ARGS__))
#define ERR_PTR(e) ((void *)(intptr_t)(e))
#define IS_ERR(p) ((intptr_t)(p) < 0)
#define PTR_ERR(p) ((intptr_t)(p))
#define EXPORT_SYMBOL_GPL(n)
#define READ_ONCE(v) (v)
#define WRITE_ONCE(v, x) ((v) = (x))
struct device_driver { const char *name; };
struct device { struct device_driver *driver; void *data, *of_node; bool registered; };
struct list_head { unsigned int count; };
struct pci_bus;
struct pci_ops {
	int (*read)(struct pci_bus *, unsigned int, int, int, u32 *);
	void *(*map_bus)(struct pci_bus *, unsigned int, int);
	int (*write)(struct pci_bus *, unsigned int, int, int, u32);
};
struct pci_bus { struct pci_ops *ops; unsigned int number; struct list_head devices; };
struct pci_dev {
	struct device dev; struct pci_bus *bus;
	unsigned int devfn, vendor, device; bool is_virtfn;
};
struct pci_host_bridge {
	struct { struct device *parent; } dev;
	struct pci_bus *bus;
};
struct iommu_domain { int type; };
struct iommu_group { unsigned int identity; };
struct task_struct { unsigned int identity; };
struct dw_pcie {
	bool link;
	uint64_t dbi_phys_addr;
	struct {
		struct pci_host_bridge *bridge;
		bool ecam_enabled, use_imsi_rx, cfg0_io_shared;
	} pp;
};
struct qcom_pcie_cfg { bool firmware_managed; };
struct qcom_pcie_port { struct list_head perst; };
static struct qcom_pcie_cfg cfg_1_9_0;
static struct qcom_pcie_port fixture_port = { .perst.count = 1 };
#define list_first_entry(head, type, member) (&fixture_port)
struct qcom_pcie_retained_bhi { unsigned int identity; };
struct qcom_pcie {
	struct dw_pcie *pci;
	struct qcom_pcie_cfg *cfg;
	bool suspended, fast_link_on_active;
	struct list_head ports;
	bool retained_owned, retained_config_valid;
	bool retained_core_on, retained_phy_on;
	struct pci_dev *retained_endpoint, *retained_root;
	struct iommu_domain *retained_domain;
	struct pci_ops *retained_endpoint_ops, *retained_root_ops;
	struct pci_ops retained_safe_ops;
	struct qcom_pcie_retained_bhi *retained_bhi;
	struct iommu_group *recovery_group;
	struct device *recovery_device;
	struct task_struct *recovery_task;
	u64 recovery_generation;
	bool recovery_domain_user, recovery_owned;
};

static struct device_driver driver = { "qcom-pcie" };
static struct device host = { .driver = &driver, .registered = true };
static void *map_bus(struct pci_bus *bus, unsigned int devfn, int offset);
static unsigned hardware_config_reads, hardware_config_writes, effects_applied;
static int normal_read(struct pci_bus *bus, unsigned devfn, int off, int size, u32 *value)
{ hardware_config_reads++; *value = 0x030617cb; return 0; }
static int normal_write(struct pci_bus *bus, unsigned devfn, int off, int size, u32 value)
{ hardware_config_writes++; return 0; }
static struct pci_ops normal_ops = {
	.map_bus = map_bus, .read = normal_read, .write = normal_write,
};
static struct pci_ops qcom_pcie_retained_cfg_ops;
#define fenced_ops qcom_pcie_retained_cfg_ops
static struct pci_bus endpoint_bus = { .ops = &normal_ops, .number = 1, .devices.count = 1 };
static struct pci_bus root_bus = { .ops = &normal_ops, .devices.count = 1 };
static struct pci_dev endpoint = {
	.dev.registered = true, .bus = &endpoint_bus, .vendor = 0x17cb, .device = 0x0306,
};
static struct pci_dev root = { .dev.registered = true, .bus = &root_bus, .vendor = 0x17cb };
static struct pci_host_bridge bridge = { .dev.parent = &host, .bus = &root_bus };
static struct iommu_domain domain = { IOMMU_DOMAIN_DMA }, foreign = { IOMMU_DOMAIN_DMA };
static struct iommu_group group;
static struct task_struct worker, foreign_task, *current = &worker;
static struct dw_pcie dw = { .link = true, .dbi_phys_addr = 0x64000000, .pp.bridge = &bridge };
static struct qcom_pcie pcie = { .pci = &dw, .cfg = &cfg_1_9_0, .ports.count = 1 };
static unsigned int domain_users = 1, group_refs, device_refs, task_refs, cycles;
static unsigned int aborts, config_returns;
static unsigned int effect_consumptions;
static bool *trial_attempt;
static unsigned int offline_calls;
static bool interrupt_context;
static const char *testcase;

static bool is(const char *s) { return !strcmp(testcase, s); }
static bool in_interrupt(void) { return interrupt_context; }
static bool irqs_disabled(void) { return false; }
static bool list_is_singular(struct list_head *head) { return head->count == 1; }
static bool of_machine_is_compatible(const char *name) { return !is("board"); }
static bool of_device_is_compatible(void *node, const char *name) { return true; }
static int pci_domain_nr(struct pci_bus *bus) { return 2; }
static int of_property_count_u32_elems(void *node, const char *name) { return 8; }
static int of_property_read_u32_array(void *node, const char *name, u32 *map, unsigned int n)
{
	static const u32 expected[8] = {0, 7, 0x1d00, 1, 0x100, 7, 0x1d01, 1};
	assert(n == 8);
	memcpy(map, expected, sizeof(expected));
	return 0;
}
static struct pci_host_bridge *pci_find_host_bridge(struct pci_bus *b)
{ assert(b == &endpoint_bus); return &bridge; }
static struct pci_dev *pci_upstream_bridge(struct pci_dev *p)
{ assert(p == &endpoint); return &root; }
static void device_lock_assert(struct device *d) { assert(d); }
static void *dev_get_drvdata(struct device *d) { return d->data; }
static bool device_is_registered(struct device *d) { return d->registered; }
static struct iommu_domain *iommu_get_domain_for_dev(struct device *d)
{
	assert(d == &endpoint.dev);
	return is("foreign-domain") || (is("domain-after-hold") && domain_users > 1) ?
	       &foreign : &domain;
}
static struct iommu_group *iommu_group_get(struct device *d)
{
	assert(d == &endpoint.dev);
	if (is("group-failure"))
		return NULL;
	group_refs++;
	return &group;
}
static void iommu_group_put(struct iommu_group *g)
{ assert(g == &group && group_refs); group_refs--; }
static int iommu_device_use_default_domain(struct device *d)
{
	assert(d == &endpoint.dev);
	if (is("domain-use-failure"))
		return -EBUSY;
	domain_users++;
	return 0;
}
static void iommu_device_unuse_default_domain(struct device *d)
{ assert(d == &endpoint.dev && domain_users > 1); domain_users--; }
static struct device *get_device(struct device *d) { device_refs++; return d; }
static void put_device(struct device *d)
{ assert(d == &endpoint.dev && device_refs); device_refs--; }
static void get_task_struct(struct task_struct *t)
{ assert(t == &worker); task_refs++; }
static void put_task_struct(struct task_struct *t)
{ assert(t == &worker && task_refs); task_refs--; }
static void pci_bus_set_ops(struct pci_bus *bus, struct pci_ops *ops)
{ assert(ops == &normal_ops || ops == &fenced_ops);
  if (ops == &normal_ops) config_returns++;
  bus->ops = ops; }
static bool dw_pcie_link_up(struct dw_pcie *d)
{ assert(d == &dw); return !is("link-lost"); }

static int pci_read_config_dword(struct pci_dev *p, int off, u32 *value)
{
	assert(p == &root && off == PCI_VENDOR_ID);
	*value = (p->device << 16) | p->vendor;
	if (is("root-lost") && cycles)
		*value = UINT32_MAX;
	return 0;
}
static int qcom_pcie_retained_sid_check(struct qcom_pcie *p)
{
	assert(p == &pcie && cycles > 0);
	return is("sid-lost") ? -EIO : 0;
}
static int pci_save_state(struct pci_dev *p)
{ assert(p == &root); return is("no-effect") ? -EBUSY : 0; }
static int qcom_pcie_retained_safe_write(struct pci_bus *b, unsigned int d, int w, int s, u32 v)
{ return 0; }
static void *map_bus(struct pci_bus *b, unsigned int d, int o) { return &endpoint; }
static int consume_effect(void *data)
{
	assert(data == &effect_consumptions);
	assert(endpoint_bus.ops == &normal_ops && root_bus.ops == &normal_ops);
	assert(effects_applied == cycles);
	effect_consumptions++;
	return is("consume-refusal") ? -EBUSY : 0;
}
static void apply_effect(void *data)
{
	u32 value;
	struct pci_bus *buses[] = { &root_bus, &endpoint_bus };
	assert(data == &effect_consumptions && effect_consumptions == cycles + 1);
	assert(trial_attempt && *trial_attempt);
	assert(effects_applied == cycles);
	/* A concurrent public config access must return without touching hardware. */
	for (unsigned i = 0; i < 2; i++) {
		struct pci_bus *bus = buses[i];
		assert(bus->ops->read(bus, 0, PCI_VENDOR_ID, 4, &value) == PCIBIOS_DEVICE_NOT_FOUND);
		assert(value == UINT32_MAX);
		assert(bus->ops->write(bus, 0, PCI_COMMAND, 2, 0) == PCIBIOS_DEVICE_NOT_FOUND);
	}
	assert(!hardware_config_reads && !hardware_config_writes);
	effects_applied++;
}
static void qcom_pcie_retained_gate_config(struct qcom_pcie *p, bool block);
static int offline_effect(void *data)
{
	assert(data == &effect_consumptions && trial_attempt && *trial_attempt);
	assert(pcie.retained_owned && pcie.recovery_owned);
	assert(!pcie.retained_core_on && !pcie.retained_phy_on);
	assert(endpoint_bus.ops == &fenced_ops && root_bus.ops == &fenced_ops);
	assert(group_refs == 1 && device_refs == 1 && domain_users == 2 && task_refs == 1);
	offline_calls++;
	return is("offline-failure") ? -EREMOTEIO : 0;
}
static int qcom_pcie_retained_cycle(struct qcom_pcie *p,
				  int (*offline)(void *), void *data)
{
	assert(p == &pcie);
	if (is("legacy")) {
		assert(domain_users == 1 && !group_refs && !device_refs && !task_refs);
		assert(!effect_consumptions);
	} else {
		assert(group_refs == 1 && device_refs == 1);
		assert(domain_users == 2 && task_refs == 1);
		assert(effect_consumptions == cycles + 1 && effects_applied == cycles + 1);
		assert(endpoint_bus.ops == &fenced_ops && root_bus.ops == &fenced_ops);
	}
	cycles++;
	pcie.retained_owned = true;
	pcie.retained_core_on = pcie.retained_phy_on = true;
	endpoint_bus.ops = root_bus.ops = &fenced_ops;
	if (offline) {
		int ret;
		pcie.retained_core_on = pcie.retained_phy_on = false;
		ret = offline(data);
		if (ret)
			return ret;
		pcie.retained_core_on = pcie.retained_phy_on = true;
	}
	return is("cycle-failure") ? -EIO : 0;
}
/* Actual gate is extracted below. */
static int qcom_pcie_retained_perst(struct qcom_pcie *p, bool asserted)
{ assert(p == &pcie && asserted); return 0; }
static int qcom_pcie_retained_read_config(struct qcom_pcie *p, int off, int size, u32 *v)
{
	assert(p == &pcie && pcie.retained_owned);
	assert(endpoint_bus.ops == &fenced_ops && root_bus.ops == &fenced_ops);
	if (is("invalid-read")) {
		*v = UINT32_MAX;
		return 0;
	}
	if (off == PCI_VENDOR_ID) {
		assert(size == 4);
		*v = 0x030617cb;
	} else {
		assert(off == PCI_COMMAND && size == 2);
		*v = is("master-on") ? PCI_COMMAND_MEMORY | PCI_COMMAND_MASTER :
		     is("memory-off") ? 0 : PCI_COMMAND_MEMORY;
	}
	return 0;
}
static int qcom_pcie_retained_abort(struct pci_dev *p)
{
	assert(p == &endpoint && pcie.retained_owned);
	aborts++;
	pcie.retained_config_valid = false;
	return 0;
}

/* ACTUAL QCOM HANDOFF CODE */

int main(int argc, char **argv)
{
	bool attempted = false;
	int result;

	assert(argc == 2);
	testcase = argv[1];
	host.data = &pcie;
	trial_attempt = &attempted;
	if (is("legacy")) {
		assert(qcom_pcie_retained_diagnostic(&endpoint, &attempted) == 0);
		assert(attempted && cycles == 1 && !effect_consumptions);
		assert(pcie.retained_owned && !pcie.recovery_owned);
		assert(domain_users == 1 && !group_refs && !device_refs && !task_refs);
		assert(qcom_pcie_recovery_handoff(&endpoint, 2) < 0);
		printf("PASS: legacy diagnostic cannot acquire operational handback\n");
		return 0;
	}
	interrupt_context = is("irq-begin");
	result = qcom_pcie_recovery_begin(&endpoint, &domain, 2,
		is("missing-consumer") ? NULL : consume_effect,
		is("missing-apply") ? NULL : apply_effect,
		is("offline-success") || is("offline-failure") ? offline_effect : NULL,
		&effect_consumptions, &attempted);
	if (is("group-failure") || is("domain-use-failure") ||
	    is("foreign-domain") || is("domain-after-hold") ||
	    is("no-effect") || is("irq-begin") || is("board") ||
	    is("consume-refusal") || is("missing-consumer") || is("missing-apply")) {
		assert(result < 0 && !attempted && !cycles);
		assert(!pcie.recovery_owned && !pcie.retained_owned);
		assert(domain_users == 1 && !group_refs && !device_refs && !task_refs);
		assert(!config_returns && !aborts && !effects_applied);
		assert(endpoint_bus.ops == &normal_ops && root_bus.ops == &normal_ops);
		printf("PASS: handoff admission refusal %s\n", testcase);
		return 0;
	}
	assert(attempted && cycles == 1 && pcie.recovery_owned);
	assert(domain_users == 2 && group_refs == 1 && device_refs == 1 && task_refs == 1);
	assert(offline_calls == (is("offline-success") || is("offline-failure") ? 1U : 0U));
	if (is("offline-failure")) {
		assert(result == -EREMOTEIO && !pcie.retained_config_valid);
		assert(!pcie.retained_core_on && !pcie.retained_phy_on && !config_returns);
		assert(qcom_pcie_recovery_handoff(&endpoint, 2) < 0);
		assert(qcom_pcie_recovery_begin(&endpoint, &domain, 2,
			consume_effect, apply_effect, offline_effect, &effect_consumptions,
			&attempted) == -EALREADY);
		assert(cycles == 1 && offline_calls == 1 && !config_returns);
		assert(domain_users == 2 && group_refs == 1 && device_refs == 1 && task_refs == 1);
		printf("PASS: failed offline reset retains all original ownership\n");
		return 0;
	}
	if (is("cycle-failure") || is("abort")) {
		assert(result == (is("cycle-failure") ? -EIO : 0));
		assert(qcom_pcie_recovery_abort(&endpoint, 2) == 0);
		assert(aborts == 1 && !config_returns && pcie.retained_owned);
		assert(qcom_pcie_recovery_handoff(&endpoint, 2) < 0);
		assert(domain_users == 2 && group_refs == 1 && device_refs == 1 && task_refs == 1);
		printf("PASS: handoff failure retains original owners %s\n", testcase);
		return 0;
	}
	assert(result == 0);
	if (is("wrong-fence-domain") || is("check-generation")) {
		assert(qcom_pcie_recovery_check(&endpoint,
			is("wrong-fence-domain") ? &foreign : &domain,
			is("check-generation") ? 3 : 2) < 0);
		assert(pcie.recovery_owned && !config_returns && !aborts);
		printf("PASS: hardware fence ownership refusal %s\n", testcase);
		return 0;
	}
	if (is("wrong-task"))
		current = &foreign_task;
	if (is("irq-handoff"))
		interrupt_context = true;
	if (is("private-keeper"))
		pcie.retained_bhi = (void *)1;
	result = qcom_pcie_recovery_handoff(&endpoint, is("stale-handoff") ? 3 : 2);
	if (is("wrong-task") || is("irq-handoff") || is("private-keeper") ||
	    is("invalid-read") || is("master-on") || is("memory-off") ||
    is("link-lost") || is("stale-handoff") || is("sid-lost") || is("root-lost")) {
		assert(result < 0 && !config_returns && !aborts);
		assert(pcie.retained_owned && pcie.recovery_owned);
		assert(endpoint_bus.ops == &fenced_ops && root_bus.ops == &fenced_ops);
		assert(domain_users == 2 && group_refs == 1 && device_refs == 1 && task_refs == 1);
		printf("PASS: handoff rejects unsafe return %s\n", testcase);
		return 0;
	}
	assert(result == 0 && config_returns == 2 && !aborts);
	assert(!pcie.retained_owned && !pcie.recovery_owned);
	assert(endpoint_bus.ops == &normal_ops && root_bus.ops == &normal_ops);
	assert(domain_users == 1 && !group_refs && !device_refs && !task_refs);
	assert(qcom_pcie_recovery_handoff(&endpoint, 2) < 0);
	assert(qcom_pcie_recovery_begin(&endpoint, &domain, 2,
		consume_effect, apply_effect, NULL, &effect_consumptions, &attempted) == -ESTALE);
	assert(cycles == 1);
	if (is("repeated")) {
		assert(qcom_pcie_recovery_begin(&endpoint, &domain, 3,
			consume_effect, apply_effect, NULL, &effect_consumptions, &attempted) == 0);
		assert(qcom_pcie_recovery_handoff(&endpoint, 3) == 0);
		assert(cycles == 2 && config_returns == 4);
		assert(domain_users == 1 && !group_refs && !device_refs && !task_refs);
	}
	printf("PASS: checked controller ownership return %s\n", testcase);
	return 0;
}
