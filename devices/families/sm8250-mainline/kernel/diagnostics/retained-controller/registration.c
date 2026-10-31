/* Exercise the real PCI registration body and MHI attribute registration.
 * Driver-core and hardware callbacks are leaves; no device is reset here.
 */
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

typedef unsigned short umode_t;
struct module { int unused; };
struct attribute { const char *name; umode_t mode; };
struct device_attribute { struct attribute attr; };
struct device { void *driver_data; };
struct kobject { struct device *dev; };
struct attribute_group {
	struct attribute **attrs;
	umode_t (*is_visible)(struct kobject *, struct attribute *, int);
};
struct device_driver {
	const char *name, *mod_name;
	void *bus, *pm;
	struct module *owner;
	const struct attribute_group **groups, **dev_groups;
};
struct pci_driver {
	const char *name;
	void *id_table, *probe, *remove, *shutdown, *err_handler, *sriov_configure;
	struct device_driver driver;
	const struct attribute_group **groups, **dev_groups;
	struct { int lock, list; } dynids;
};
struct mhi_pci_device { const void *info; bool recovery_private; };
static bool retained_diagnostic;
static bool operational_recovery __attribute__((unused));
static bool retained_bootstrap,retained_probe_hold,retained_transport;
static int mhi_embedded_sdx55_info, generic_info, pci_bus_type;
static struct device *kobj_to_dev(struct kobject *k) { return k->dev; }
static void *dev_get_drvdata(struct device *dev) { return dev->driver_data; }
static int driver_register(struct device_driver *driver) { (void)driver; return 0; }
#define spin_lock_init(lock) ((void)(lock))
#define INIT_LIST_HEAD(list) ((void)(list))
#define DEVICE_ATTR(n, m, show, store) \
	struct device_attribute dev_attr_##n = { .attr = { .name = #n, .mode = m } }
#define mhi_pci_id_table NULL
#define mhi_pci_probe NULL
#define mhi_pci_remove NULL
#define mhi_pci_shutdown NULL
#define mhi_pci_err_handler (*(int *)NULL)
#define mhi_pci_pm_ops (*(int *)NULL)
#define pci_sriov_configure_simple NULL

/* ATTRIBUTE REGISTRATION */

/* PCI REGISTRATION */

int main(int argc, char **argv)
{
	struct mhi_pci_device p = { .info = &generic_info };
	struct device dev = { .driver_data = &p };
	struct kobject kobj = { .dev = &dev };
	umode_t visible = 0;
	unsigned int count = 0, total = 0;
	const struct attribute_group **groups;
	bool enabled_embedded, bootstrap;

	if (argc != 2)
		return 2;
	retained_diagnostic = strcmp(argv[1], "disabled") != 0;
	retained_transport = !strncmp(argv[1], "transport", 9);
	bootstrap = retained_transport || !strncmp(argv[1], "bootstrap", 9);
	retained_bootstrap = retained_probe_hold = bootstrap;
	if (!strcmp(argv[1], "transport-no-bootstrap"))retained_bootstrap=false;
	if (!strcmp(argv[1], "transport-disabled"))retained_diagnostic=false;
	if (!strcmp(argv[1], "bootstrap-no-hold")||!strcmp(argv[1], "transport-no-hold"))
		retained_probe_hold = false;
	if (strcmp(argv[1], "generic") && strcmp(argv[1], "bootstrap-generic") && strcmp(argv[1], "transport-generic"))
		p.info = &mhi_embedded_sdx55_info;
	enabled_embedded = !strcmp(argv[1], "embedded") || !strcmp(argv[1], "bootstrap") || !strcmp(argv[1], "transport");
	if (__pci_register_driver(&mhi_pci_driver, NULL, "fixture"))
		return 3;
	groups = mhi_pci_driver.driver.dev_groups;
	if (groups)
		for (; *groups; ++groups)
			for (struct attribute **a = (*groups)->attrs; *a; ++a) {
				umode_t mode = (*groups)->is_visible(&kobj, *a, 0);
				total += !!mode;
				if (mode && !strcmp((*a)->name, retained_transport?"retained_transport_once":bootstrap ? "retained_bootstrap_once" : "retained_diagnostic_once")) {
					visible = mode;
					++count;
				}
			}
	if (total != (enabled_embedded ? 1U : 0U) || count != (enabled_embedded ? 1U : 0U) ||
	    visible != (enabled_embedded ? 0600 : 0)) {
		fprintf(stderr, "FAIL: diagnostic visibility after PCI registration: %s count=%u mode=%o\n",
			argv[1], count, visible);
		return 42;
	}
	return 0;
}
