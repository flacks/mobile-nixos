/* SPDX-License-Identifier: GPL-2.0-only */
/* Hardware peers are explicit; ownership and transaction code comes from driver. */
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef uint8_t u8;
typedef uint32_t u32;
typedef uint64_t u64;
#define U64_MAX UINT64_MAX
#define GFP_KERNEL 0
#define EXPORT_SYMBOL_GPL(n)
#define dev_info(...) ((void)0)
struct mutex { bool held; };
struct delayed_work { int unused; };
struct device_node { int kind; };
struct device_driver { const char *name; };
struct device {
	struct device_driver *driver;
	struct device_node *of_node;
	struct device *parent;
	void *data;
	bool locked, registered;
	unsigned refs;
};
struct platform_device { struct device dev; };
struct pci_bus { unsigned number; };
struct pci_dev {
	struct device dev;
	struct pci_bus *bus;
	unsigned devfn, vendor, device, subsystem_vendor, subsystem_device;
	bool is_virtfn;
};
struct pci_host_bridge { struct { struct device *parent; } dev; };
struct spmi_controller { unsigned nr; struct device dev; };
struct spmi_device { unsigned usid; struct spmi_controller *ctrl; struct device dev; };
struct gpio_desc { int value; };
struct task_struct { unsigned refs; };
/* ACTUAL STRUCTURES */
static const char *testcase;
static bool is(const char *s) { return !strcmp(testcase, s); }
static struct device_node nodes[4];
static struct device_driver host_driver = {"qcom-pcie"};
static struct device_driver provider_driver = {"instantnoodle-sdx55-lifecycle"};
static struct device_driver arbiter_driver = {"spmi_pmic_arb"};
static struct device_driver bad_driver = {"foreign"};
static struct platform_device host, provider, arbiter;
static struct pci_bus bus = {1};
static struct pci_dev endpoint, other_endpoint;
static struct pci_host_bridge bridge;
static struct spmi_controller controller;
static struct spmi_device parent, modem;
static struct gpio_desc status_gpio = {1}, error_gpio;
static struct task_struct owner, other_task, *current = &owner;
static struct instantnoodle_sdx55 state;
static unsigned node_refs, parent_refs, modem_refs, allocations, writes, directions;
static unsigned elapsed_us, last_reset_us, reads, assertions;
static char releases[32];
static unsigned release_count;
static void released(char c) { releases[release_count++] = c; }
static void *kzalloc(size_t size, int flags)
{ if (is("allocation")) return NULL; allocations++; return calloc(1, size); }
static void kfree(void *p) { assert(allocations); allocations--; free(p); }
static bool in_interrupt(void) { return is("irq"); }
static bool irqs_disabled(void) { return false; }
static bool of_machine_is_compatible(const char *s)
{ assert(!strcmp(s,"oneplus,instantnoodle")); return !is("board"); }
static struct device_node *of_find_node_by_path(const char *s)
{
	int kind;
	if (!strcmp(s,"/soc@0/pcie@1c10000")) kind=0;
	else if (!strcmp(s,"/sdx55-lifecycle")) kind=1;
	else if (!strcmp(s,"/soc@0/spmi@c440000")) kind=2;
	else { assert(!strcmp(s,"/soc@0/spmi@c440000/pmic@0")); kind=3; }
	if ((kind==0 && is("host-path")) || (kind==1 && is("provider-missing")) ||
	    (kind==2 && is("arbiter-missing")) || (kind==3 && is("parent-missing"))) return NULL;
	node_refs++; nodes[kind].kind=kind; return &nodes[kind];
}
static void of_node_put(struct device_node *n) { assert(n && node_refs); node_refs--; }
static bool of_device_is_compatible(struct device_node *n, const char *s)
{
	const char *names[]={"qcom,pcie-sm8250","oneplus,instantnoodle-sdx55-lifecycle","qcom,spmi-pmic-arb"};
	assert(n && n->kind<3 && !strcmp(s,names[n->kind]));
	return !(is("host-compatible") && !n->kind) && !(is("provider-compatible") && n->kind==1) &&
	       !(is("arbiter-compatible") && n->kind==2);
}
static struct platform_device *of_find_device_by_node(struct device_node *n)
{
	assert(n->kind==1 || n->kind==2);
	if ((n->kind==1 && is("provider-device")) || (n->kind==2 && is("arbiter-device"))) return NULL;
	struct platform_device *p=n->kind==1 ? &provider : &arbiter; p->dev.refs++; return p;
}
static int pci_domain_nr(struct pci_bus *b) { assert(b==&bus); return is("domain") ? 3 : 2; }
static struct pci_host_bridge *pci_find_host_bridge(struct pci_bus *b)
{ assert(b==&bus); return is("host-missing") ? NULL : &bridge; }
static bool device_is_registered(struct device *d) { return d->registered; }
static void device_lock_assert(struct device *d) { assert(d && d->locked); assertions++; }
static bool device_trylock(struct device *d)
{ if (d->locked) return false; d->locked=true; return true; }
static void device_unlock(struct device *d)
{ assert(d->locked); d->locked=false; released(d==&provider.dev ? 'P' : 'A'); }
static struct device *get_device(struct device *d) { d->refs++; return d; }
static void put_device(struct device *d) { assert(d->refs); d->refs--; }
static void *dev_get_drvdata(struct device *d) { return d->data; }
static bool mutex_trylock(struct mutex *m)
{ if (m->held) return false; m->held=true; return true; }
static void mutex_unlock(struct mutex *m) { assert(m->held); m->held=false; released('R'); }
static void lockdep_assert_held(struct mutex *m) { assert(m->held); }
static void get_task_struct(struct task_struct *t) { t->refs++; }
static void put_task_struct(struct task_struct *t) { assert(t->refs); t->refs--; }
static struct spmi_device *spmi_find_device_by_of_node(struct device_node *n)
{
	assert(n->kind==3 && arbiter.dev.locked && state.reset_lock.held);
	parent_refs++; return &parent;
}
static struct spmi_device *spmi_device_alloc(struct spmi_controller *c)
{
	assert(c==&controller && arbiter.dev.locked);
	if (is("modem-allocation")) return NULL;
	modem_refs++; modem.ctrl=c; return &modem;
}
static void spmi_device_put(struct spmi_device *p)
{
	if (p==&modem) { assert(modem_refs); modem_refs--; released('m'); }
	else { assert(p==&parent && parent_refs); parent_refs--; released('p'); }
}
static int spmi_ext_register_readl(struct spmi_device *m, unsigned a, u8 *v, size_t n)
{
	assert(m==&modem && m->usid==8 && n==8 && arbiter.dev.locked && writes%8==0);
	reads++; if ((a==0x100 && is("revision-read")) || (a==0x800 && is("pon-read"))) return -EIO;
	memset(v,0,n);
	if (a==0x100) {v[4]=is("revision") ? 0 : 0x51;v[5]=0x2a;}
	else {assert(a==0x800);v[4]=1;v[5]=is("pon") ? 0 : 4;}
	return 0;
}
static int gpiod_get_value_cansleep(struct gpio_desc *g)
{
	assert(state.reset_lock.held && arbiter.dev.locked);
	if (g==&error_gpio) return g->value;
	assert(g==&status_gpio);
	if (is("status-read") && !directions) return -EIO;
	if (is("low-readback") && directions==1) return 1;
	if (is("high-readback") && directions==2) return 0;
	return g->value;
}
static int gpiod_direction_output(struct gpio_desc *g, int value)
{
	assert(g==&status_gpio && state.reset_lock.held && state.reset_attempted);
	assert(state.retained_reset_generation==1 || state.retained_reset_generation==2);
	assert(arbiter.dev.locked && provider.dev.locked && owner.refs==1);
	directions++;
	if ((!value && is("low-write")) || (value && is("high-write"))) return -EIO;
	g->value=value;return 0;
}
static int spmi_ext_register_writel(struct spmi_device *m, unsigned a, const u8 *v, size_t n)
{
	const unsigned addresses[]={0x863,0x862,0x863,0x864}; const u8 values[]={0,1,0x80,0xa5};
	assert(m==&modem && n==1 && !status_gpio.value && !error_gpio.value);
	assert(arbiter.dev.locked && provider.dev.locked && state.reset_lock.held);
	assert(a==addresses[writes%4] && *v==values[writes%4]);
	if (writes==4 || writes==12) assert(elapsed_us-last_reset_us>=150000);
	writes++; if (writes%4==0) last_reset_us=elapsed_us;
	char name[16];snprintf(name,sizeof(name),"write-%u",writes);return is(name) ? -EIO : 0;
}
static void usleep_range(unsigned low, unsigned high)
{ assert(low==500 && high==600); elapsed_us+=low; }
static void msleep(unsigned ms)
{ assert(ms==150 && writes%4==0);elapsed_us+=ms*1000; }
/* ACTUAL FUNCTIONS */

static void fixture(void)
{
	host.dev=(struct device){.driver=&host_driver,.of_node=&nodes[0],.locked=true,.registered=true};
	provider.dev=(struct device){.driver=&provider_driver,.of_node=&nodes[1],.registered=true};
	arbiter.dev=(struct device){.driver=&arbiter_driver,.of_node=&nodes[2],.registered=true};
	endpoint=(struct pci_dev){.dev={.locked=true,.registered=true},.bus=&bus,.vendor=0x17cb,
		.device=0x0306,.subsystem_vendor=0x17cb,.subsystem_device=0x010c};
	bridge.dev.parent=&host.dev;controller.dev.parent=&arbiter.dev;parent.ctrl=&controller;
	state.dev=&provider.dev;state.ap2mdm_status=&status_gpio;state.ap2mdm_errfatal=&error_gpio;
	provider.dev.data=&state;
	if(is("endpoint")) endpoint.device=1;
	if(is("subsystem")) endpoint.subsystem_device=1;
	if(is("vf")) endpoint.is_virtfn=true;
	if(is("host-unbound")) host.dev.driver=NULL;
	if(is("provider-unbound")) provider.dev.driver=NULL;
	if(is("provider-driver")) provider.dev.driver=&bad_driver;
	if(is("provider-data")) provider.dev.data=NULL;
	if(is("provider-state")) state.dev=&host.dev;
	if(is("provider-busy")) provider.dev.locked=true;
	if(is("reset-busy")) state.reset_lock.held=true;
	if(is("stale-source")) state.retained_reset_generation=1;
	if(is("arbiter-unbound")) arbiter.dev.driver=NULL;
	if(is("arbiter-driver")) arbiter.dev.driver=&bad_driver;
	if(is("arbiter-busy")) arbiter.dev.locked=true;
	if(is("parent-usid")) parent.usid=1;
	if(is("controller-number")) controller.nr=1;
	if(is("controller-parent")) controller.dev.parent=&provider.dev;
	if(is("errfatal")) error_gpio.value=1;
	if(is("errfatal-read")) error_gpio.value=-EIO;
	if(is("cold-consumed")) state.reset_attempted=true;
}
static void all_released(void)
{
	assert(!allocations && !node_refs && !parent_refs && !modem_refs && !owner.refs);
	assert(!endpoint.dev.refs && !host.dev.refs && !provider.dev.refs && !arbiter.dev.refs);
	assert(provider.dev.locked==is("provider-busy"));
	assert(arbiter.dev.locked==is("arbiter-busy"));
	assert(state.reset_lock.held==is("reset-busy"));
	assert(host.dev.locked && endpoint.dev.locked);
}
int main(int argc,char **argv)
{
	assert(argc==2);testcase=argv[1];fixture();
	struct instantnoodle_sdx55_reset *reset=(void *)(uintptr_t)1;
	u64 source=is("generation-zero") ? 0 : is("generation-overflow") ? U64_MAX : 1;
	u64 target=is("generation-gap") ? 3 : source+1;
	int ret=instantnoodle_sdx55_reset_get(is("null-endpoint") ? NULL : &endpoint,source,target,
		is("no-output") ? NULL : &reset);
	bool effect_case=is("success") || is("later-generation") || is("overlap") || is("cold-consumed") ||
		is("release-prepared") || is("wrong-task") || is("wrong-endpoint") ||
		is("wrong-generation") || is("wrong-put-task") || is("low-write") ||
		is("low-readback") || is("high-write") || is("high-readback") ||
		is("apply-errfatal") || is("apply-errfatal-read") || !strncmp(testcase,"write-",6);
	if(!effect_case) {
		assert(ret<0 && !writes && !directions && !state.reset_attempted);
		if(!is("no-output")) assert(!reset);
		all_released();printf("PASS: lifecycle preparation refusal %s\n",testcase);return 0;
	}
	assert(ret==0 && reset && !writes && !directions);
	assert(provider.dev.locked && state.reset_lock.held && arbiter.dev.locked);
	assert(owner.refs==1 && host.dev.refs==1 && endpoint.dev.refs==1);
	if (is("overlap")) {
		struct instantnoodle_sdx55_reset *second=(void *)(uintptr_t)1;
		assert(instantnoodle_sdx55_reset_get(&endpoint,1,2,&second)==-EBUSY && !second);
		assert(owner.refs==1 && allocations==1 && modem_refs==1 && !writes && !directions);
	}
	if(is("release-prepared")) {
		assert(!instantnoodle_sdx55_reset_put(reset));assert(!state.retained_reset_generation);
		all_released();assert(!strcmp(releases,"mpARP"));return 0;
	}
	if(is("wrong-task") || is("wrong-put-task")) current=&other_task;
	if(is("wrong-put-task")) {assert(instantnoodle_sdx55_reset_put(reset)==-EPERM);current=&owner;}
	if(is("apply-errfatal")) error_gpio.value=1;
	if(is("apply-errfatal-read")) error_gpio.value=-EIO;
	ret=instantnoodle_sdx55_reset_apply(reset,is("wrong-endpoint") ? &other_endpoint : &endpoint,
		1,is("wrong-generation") ? 3 : 2);
	bool refused=is("wrong-task") || is("wrong-endpoint") || is("wrong-generation");
	bool success=is("success") || is("later-generation") || is("overlap") || is("cold-consumed") || is("wrong-put-task");
	if(refused) assert(ret<0 && !writes && !directions && !state.retained_reset_generation);
	else {
		assert(state.retained_reset_generation==1);
		if(success) assert(!ret && writes==8 && directions==2 && status_gpio.value==1 &&
			elapsed_us-last_reset_us>=150000);
		else {
			assert(ret<0);
			if (!strncmp(testcase,"write-",6)) {
				assert(writes==(unsigned)atoi(testcase+6) && directions==1);
				assert(status_gpio.value==0);
			} else if (is("low-write") || is("low-readback"))
				assert(!writes && directions==1);
			else if (is("high-write") || is("high-readback"))
				assert(writes==8 && directions==2);
			else assert(!writes && !directions);
		}
		unsigned saved_writes=writes,saved_directions=directions;
		assert(instantnoodle_sdx55_reset_apply(reset,&endpoint,1,2)==-EALREADY);
		assert(writes==saved_writes && directions==saved_directions);
	}
	current=&owner;assert(!instantnoodle_sdx55_reset_put(reset));all_released();
	assert(!strcmp(releases,"mpARP"));
	if(!refused) {
		unsigned saved_writes=writes,saved_directions=directions;
		reset=(void *)(uintptr_t)1;assert(instantnoodle_sdx55_reset_get(&endpoint,1,2,&reset)==-ESTALE);
		assert(!reset && writes==saved_writes && directions==saved_directions);all_released();
	}
	if(is("later-generation")) {
		assert(!instantnoodle_sdx55_reset_get(&endpoint,2,3,&reset));
		assert(!instantnoodle_sdx55_reset_apply(reset,&endpoint,2,3));
		assert(writes==16 && directions==4 && state.retained_reset_generation==2);
		assert(!instantnoodle_sdx55_reset_put(reset));all_released();
	}
	printf("PASS: lifecycle reset %s\n",testcase);return 0;
}
