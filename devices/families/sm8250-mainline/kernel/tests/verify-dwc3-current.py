#!/usr/bin/env python3
"""Ad-hoc host verification of the actual DWC3 provider implementation.

Kernel services are mocked; this does not prove IRQ timing or hardware behavior.
"""
import argparse
import datetime
import hashlib
import json
from pathlib import Path
import subprocess
import tempfile


MOCKS = r'''
#define _GNU_SOURCE
#include <assert.h>
#include <errno.h>
#include <limits.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#define GFP_KERNEL 0
#define ERR_PTR(e) ((void *)(intptr_t)(e))
#define IS_ERR(p) ((uintptr_t)(p) >= (uintptr_t)-4095)
#define IS_ERR_OR_NULL(p) (!(p) || IS_ERR(p))
#define PTR_ERR(p) ((int)(intptr_t)(p))
typedef pthread_mutex_t spinlock_t;
#define spin_lock_init(l) assert(!pthread_mutex_init((l), NULL))
#define spin_lock_irqsave(l, f) do { (f) = 0; assert(!pthread_mutex_lock(l)); } while (0)
#define spin_unlock_irqrestore(l, f) do { (void)(f); assert(!pthread_mutex_unlock(l)); } while (0)
enum usb_role { USB_ROLE_NONE, USB_ROLE_HOST, USB_ROLE_DEVICE };
enum power_supply_property { POWER_SUPPLY_PROP_ONLINE, POWER_SUPPLY_PROP_CURRENT_MAX,
 POWER_SUPPLY_PROP_SCOPE, UNKNOWN_PROPERTY };
enum { POWER_SUPPLY_SCOPE_DEVICE, POWER_SUPPLY_TYPE_USB };
union power_supply_propval { int intval; };
struct device { bool role_switch; };
struct power_supply;
struct power_supply_desc {
 const char *name; int type; enum power_supply_property *properties;
 size_t num_properties;
 int (*get_property)(struct power_supply *, enum power_supply_property, union power_supply_propval *);
};
struct power_supply_config { void *drv_data, *fwnode; bool no_wakeup_source; };
struct power_supply { void *data; struct power_supply_desc *desc; bool removed; };
struct dwc3 { struct device *dev; struct dwc3_current_supply *current_supply;
 void *role_sw, *usb2_phy; const char *usb_psy_name; };
void dwc3_current_supply_unregister(struct dwc3 *dwc);
static struct { void (*function)(void *); void *data; } actions[16];
static int action_count, action_error;
static int devm_add_action_or_reset(struct device *dev, void (*function)(void *), void *data)
{
 (void)dev;
 if (action_error) { function(data); return action_error; }
 assert(action_count < 16); actions[action_count].function = function;
 actions[action_count++].data = data; return 0;
}
static void *allocations[256];
static int allocation_count, fail_allocation, registration_error, changes, registrations, removals;
static void *managed(void *p) { assert(allocation_count < 256); allocations[allocation_count++] = p; return p; }
static void *devm_kzalloc(struct device *dev, size_t n, int flags)
{ (void)dev; (void)flags; return fail_allocation ? NULL : managed(calloc(1, n)); }
static char *devm_kasprintf(struct device *dev, int flags, const char *fmt, ...)
{
 (void)dev; (void)flags; if (fail_allocation) return NULL;
 char *p = NULL; va_list ap; va_start(ap, fmt); assert(vasprintf(&p, fmt, ap) >= 0); va_end(ap);
 return managed(p);
}
static bool device_property_read_bool(struct device *d, const char *p)
{ assert(!strcmp(p, "usb-role-switch")); return d->role_switch; }
static const char *dev_name(struct device *d) { (void)d; return "test-controller"; }
static void *dev_fwnode(struct device *d) { return d; }
static void *power_supply_get_drvdata(struct power_supply *p) { return p->data; }
static struct power_supply *power_supply_register(struct device *d, struct power_supply_desc *desc,
                                                 struct power_supply_config *cfg)
{
 if (registration_error) return ERR_PTR(registration_error);
 assert(cfg->fwnode == d && cfg->no_wakeup_source);
 assert(desc->num_properties == 3 && desc->type == POWER_SUPPLY_TYPE_USB);
 struct power_supply *p = managed(calloc(1, sizeof(*p)));
 p->data = cfg->drv_data; p->desc = desc;
 union power_supply_propval v;
 /* The kernel may invoke get_property before register returns. */
 assert(!desc->get_property(p, POWER_SUPPLY_PROP_CURRENT_MAX, &v));
 assert(v.intval >= 0);
 registrations++; return p;
}
static void power_supply_changed(struct power_supply *p) { assert(!p->removed); changes++; }
static void power_supply_unregister(struct power_supply *p)
{ assert(!p->removed); p->removed = true; removals++; }
'''

CASES = r'''
static int checks;
#define CHECK(c) do { checks++; if (!(c)) { fprintf(stderr, "Failed line %d: %s\n", __LINE__, #c); abort(); } } while (0)
static int read_property(struct power_supply *p, enum power_supply_property prop)
{ union power_supply_propval v; CHECK(!dwc3_current_get_property(p, prop, &v)); return v.intval; }
static void budget(struct power_supply *p, int expected)
{ CHECK(read_property(p, POWER_SUPPLY_PROP_CURRENT_MAX) == expected); }
int main(void)
{
 struct device dev = { .role_switch = true };
 struct dwc3 d = { .dev = &dev, .role_sw = &dev };
 fail_allocation = 1; CHECK(dwc3_current_supply_init(&d) == -ENOMEM);
 fail_allocation = 0; CHECK(!dwc3_current_supply_init(&d));
 registration_error = -ENOMEM; CHECK(dwc3_current_supply_register(&d) == -ENOMEM);
 registration_error = 0;
 fail_allocation = 1; CHECK(dwc3_current_supply_register(&d) == -ENOMEM);
 fail_allocation = 0;
 CHECK(!dwc3_current_supply_register(&d));
 struct power_supply *p = d.current_supply->psy;
 CHECK(registrations == 1); CHECK(!read_property(p, POWER_SUPPLY_PROP_ONLINE));
 CHECK(read_property(p, POWER_SUPPLY_PROP_SCOPE) == POWER_SUPPLY_SCOPE_DEVICE);
 union power_supply_propval v;
 CHECK(dwc3_current_get_property(p, UNKNOWN_PROPERTY, &v) == -EINVAL);
 budget(p, 0); CHECK(dwc3_current_set_draw(&d, 500) == -ENOTCONN);
 dwc3_current_set_role(&d, USB_ROLE_DEVICE); budget(p, 0);
 dwc3_current_set_running(&d, true); budget(p, 100000);
 CHECK(read_property(p, POWER_SUPPLY_PROP_ONLINE) == 1);
 CHECK(!dwc3_current_set_draw(&d, 500)); budget(p, 500000);
 int n = changes;
 dwc3_current_set_role(&d, USB_ROLE_DEVICE); budget(p, 500000);
 dwc3_current_set_running(&d, true); budget(p, 500000); CHECK(changes == n);
 CHECK(!dwc3_current_set_draw(&d, 2)); budget(p, 2000);
 dwc3_current_set_role(&d, USB_ROLE_DEVICE); budget(p, 2000);
 CHECK(!dwc3_current_set_draw(&d, 100)); budget(p, 100000);
 CHECK(!dwc3_current_set_draw(&d, 500)); budget(p, 500000);
 CHECK(dwc3_current_set_draw(&d, UINT_MAX) == -ERANGE); budget(p, 500000);
 CHECK(!dwc3_current_set_draw(&d, 0)); budget(p, 0);
 CHECK(!dwc3_current_set_draw(&d, 500));
 dwc3_current_set_role(&d, USB_ROLE_NONE); budget(p, 0);
 CHECK(dwc3_current_set_draw(&d, 500) == -ENOTCONN); budget(p, 0);
 CHECK(!dwc3_current_set_draw(&d, 0)); budget(p, 0);
 /* A consumer handling a delayed notification sees the new attachment. */
 dwc3_current_set_role(&d, USB_ROLE_DEVICE); budget(p, 100000);
 CHECK(!dwc3_current_set_draw(&d, 500));
 dwc3_current_set_role(&d, USB_ROLE_HOST); budget(p, 0);
 CHECK(dwc3_current_set_draw(&d, 500) == -ENOTCONN);
 dwc3_current_set_role(&d, USB_ROLE_DEVICE); budget(p, 100000);
 CHECK(!dwc3_current_set_draw(&d, 500));
 dwc3_current_set_running(&d, false); budget(p, 0);
 CHECK(dwc3_current_set_draw(&d, 500) == -ENOTCONN);
 dwc3_current_set_running(&d, true); budget(p, 100000);
 dwc3_current_supply_unregister(&d); n = changes;
 dwc3_current_set_running(&d, true);
 dwc3_current_set_role(&d, USB_ROLE_HOST);
 dwc3_current_set_role(&d, USB_ROLE_DEVICE);
 CHECK(dwc3_current_set_draw(&d, 500) == -ESHUTDOWN);
 CHECK(dwc3_current_set_draw(&d, 0) == -ESHUTDOWN);
 budget(p, 0); CHECK(changes == n);
 dwc3_current_supply_unregister(&d); CHECK(removals == 1);
 /* Probe a fresh controller after removal; no previous permission survives. */
 struct dwc3 second = { .dev = &dev, .role_sw = &dev };
 CHECK(!dwc3_current_supply_init(&second));
 dwc3_current_set_role(&second, USB_ROLE_DEVICE);
 dwc3_current_set_running(&second, true);
 CHECK(!dwc3_current_set_draw(&second, 2));
 CHECK(!dwc3_current_supply_register(&second));
 budget(second.current_supply->psy, 2000);
 dwc3_current_supply_unregister(&second);
 /* Existing paths and controllers without a role switch are unchanged. */
 struct dwc3 legacy = { .dev = &dev, .role_sw = &dev };
 dev.role_switch = false; CHECK(!dwc3_current_supply_init(&legacy));
 CHECK(!legacy.current_supply);
 CHECK(dwc3_current_set_draw(&legacy, 500) == -EOPNOTSUPP);
 dwc3_current_set_role(&legacy, USB_ROLE_DEVICE);
 dwc3_current_set_running(&legacy, true);
 dwc3_current_supply_unregister(&legacy);
 dev.role_switch = true; CHECK(!dwc3_current_supply_init(&legacy));
 void **slots[] = { &legacy.usb2_phy, (void **)&legacy.usb_psy_name };
 for (size_t i = 0; i < ARRAY_SIZE(slots); i++) {
  *slots[i] = &dev;
  CHECK(dwc3_current_set_draw(&legacy, 500) == -EOPNOTSUPP);
  CHECK(!dwc3_current_supply_register(&legacy)); CHECK(!legacy.current_supply->psy);
  *slots[i] = NULL;
 }
 legacy.role_sw = ERR_PTR(-ENODEV);
 CHECK(dwc3_current_set_draw(&legacy, 500) == -EOPNOTSUPP);
 CHECK(!dwc3_current_supply_register(&legacy));
 struct dwc3 fault = { .dev = &dev, .role_sw = &dev };
 CHECK(!dwc3_current_supply_init(&fault));
 action_error = -ENOMEM;
 CHECK(dwc3_current_supply_register(&fault) == -ENOMEM);
 CHECK(!fault.current_supply->psy && fault.current_supply->removed);
 action_error = 0;
 struct dwc3 fallback = { .dev = &dev, .role_sw = &dev };
 CHECK(!dwc3_current_supply_init(&fallback));
 CHECK(!dwc3_current_supply_register(&fallback));
 dwc3_current_set_role(&fallback, USB_ROLE_DEVICE);
 dwc3_current_set_running(&fallback, true);
 CHECK(!dwc3_current_set_draw(&fallback, 500));
 struct power_supply *last = fallback.current_supply->psy;
 /* devres handles a glue remove path that skips explicit core cleanup. */
 for (int i = action_count - 1; i >= 0; i--) actions[i].function(actions[i].data);
 CHECK(last->removed && !fallback.current_supply->psy);
 budget(last, 0);
 struct dwc3 *controllers[] = { &d, &second, &legacy, &fault, &fallback };
 for (size_t i = 0; i < ARRAY_SIZE(controllers); i++)
  CHECK(!pthread_mutex_destroy(&controllers[i]->current_supply->lock));
 for (int i = 0; i < allocation_count; i++) free(allocations[i]);
 printf("%d provider assertions passed\n", checks);
 return 0;
}
'''

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--source', required=True, type=Path)
    parser.add_argument('--report', type=Path)
    args = parser.parse_args()
    source = args.source.read_text()
    body = '\n'.join(line for line in source.splitlines() if not line.startswith('#include'))
    with tempfile.TemporaryDirectory(prefix='oneplus8-usb-current-test-', dir='/dev/shm') as td:
        src = Path(td) / 'provider.c'
        binary = Path(td) / 'provider-test'
        src.write_text(MOCKS + body + CASES)
        argv = ['gcc', '-std=gnu11', '-Wall', '-Wextra', '-Werror', '-pthread',
                '-fsanitize=address,undefined', '-g', str(src), '-o', str(binary)]
        build = subprocess.run(argv, text=True, capture_output=True)
        run = subprocess.run([str(binary)], text=True, capture_output=True) if build.returncode == 0 else None
        result = {
            'checked_utc': datetime.datetime.now(datetime.timezone.utc).isoformat(),
            'source_sha256': hashlib.sha256(source.encode()).hexdigest(),
            'test_sha256': hashlib.sha256(Path(__file__).read_bytes()).hexdigest(),
            'compile_exit_code': build.returncode,
            'compile_output': build.stdout + build.stderr,
            'run_exit_code': run.returncode if run else None,
            'run_output': run.stdout + run.stderr if run else None,
            'passed': bool(run and run.returncode == 0),
            'limits': 'Mocked kernel services; sequential lifecycle tests, not IRQ concurrency or hardware proof.',
        }
        if args.report:
            args.report.write_text(json.dumps(result, indent=2) + '\n')
        print(json.dumps(result, indent=2))
        raise SystemExit(0 if result['passed'] else 1)

if __name__ == '__main__':
    main()
