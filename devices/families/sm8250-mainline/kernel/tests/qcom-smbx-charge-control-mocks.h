/* Host-only injected I/O and clock fixture for the actual driver C. */
#include <limits.h>
#include <stdbool.h>
#include <stdint.h>
typedef int64_t s64;
typedef uint64_t u64;
#define S64_MAX INT64_MAX
#define S64_MIN INT64_MIN
#define U64_MAX UINT64_MAX
static bool hold_balance;
static bool watchdog_afp;
static bool sleep_monitor;
static unsigned int io_ops;
static u64 test_clock_offset;
#define ktime_get_boottime() ((u64)(jiffies + test_clock_offset))
#define ktime_to_ms(value) (value)
#define dev_dbg(dev, ...)                                                      \
  do {                                                                         \
    if (0)                                                                     \
      printf(__VA_ARGS__);                                                     \
  } while (0)

#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define BIT(n) (1U << (n))
#define GENMASK(h, l) (((~0U) << (l)) & ((~0U) >> (31 - (h))))
#define guard(...) (void)
#define dev_err_ratelimited(dev, ...)                                          \
  do {                                                                         \
    if (0)                                                                     \
      printf(__VA_ARGS__);                                                     \
  } while (0)
#define dev_info(...) ((void)0)
#define dev_err(...) ((void)0)
static int queued, cancels;
#define system_wq 0
static bool work_pending;
static long work_delay;
static int mock_mod(unsigned long delay) { work_pending = true; work_delay = delay; return queued++; }
static int mock_queue(unsigned long delay) { if (work_pending) return 0; mock_mod(delay); return 1; }
#define mod_delayed_work(wq, work, delay) ((void)(wq), (void)(work), mock_mod(delay))
#define queue_delayed_work(wq, work, delay) ((void)(wq), (void)(work), mock_queue(delay))
static void (*cancel_hook)(void);
static int mock_cancel(void) {
  if (cancel_hook) { void (*hook)(void) = cancel_hook; cancel_hook = NULL; hook(); }
  return cancels++;
}
#define cancel_delayed_work_sync(work) ((void)(work), mock_cancel())
struct device {
  void *data, *node;
  struct device *parent;
  bool may_wake;
};
#define dev_get_drvdata(dev) ((dev)->data)
struct platform_device { struct device dev; };
#define platform_get_drvdata(pdev) ((pdev)->dev.data)
enum { SMB2, SMB5 };
#define power_supply_changed(...) ((void)0)
enum smb_charge_control_action {
  SMB_CHARGE_CONTROL_KEEP,
  SMB_CHARGE_CONTROL_ENABLE,
  SMB_CHARGE_CONTROL_DISABLE
};
enum power_supply_property {
  POWER_SUPPLY_PROP_PRESENT,
  POWER_SUPPLY_PROP_VOLTAGE_NOW,
  POWER_SUPPLY_PROP_CURRENT_NOW,
  POWER_SUPPLY_PROP_TEMP,
  POWER_SUPPLY_PROP_CAPACITY,
  PROP_COUNT,
  POWER_SUPPLY_PROP_ONLINE = 100,
  POWER_SUPPLY_PROP_USB_TYPE,
  POWER_SUPPLY_PROP_VOLTAGE_MIN,
  POWER_SUPPLY_PROP_VOLTAGE_MAX,
  POWER_SUPPLY_PROP_CURRENT_MAX,
  POWER_SUPPLY_PROP_INPUT_CURRENT_LIMIT,
  POWER_SUPPLY_PROP_STATUS,
  POWER_SUPPLY_PROP_CONSTANT_CHARGE_VOLTAGE_MAX,
  POWER_SUPPLY_PROP_VOLTAGE_MAX_DESIGN,
  POWER_SUPPLY_PROP_CONSTANT_CHARGE_CURRENT_MAX
};
enum {
  POWER_SUPPLY_HEALTH_GOOD = 1,
  POWER_SUPPLY_HEALTH_OVERHEAT,
  POWER_SUPPLY_HEALTH_OVERVOLTAGE
};
union power_supply_propval {
  int intval;
};

static bool enable_afp, require_cutoff_reads;
static bool input_cut_read, charge_cut_read;
static int unsafe_disarms, unprotected_releases, afp_sets, afp_clears;
#define READ_ONCE(x) (x)

static int apsd_change_after, apsd_reads, apsd_new_value;
static unsigned long jiffies, io_delay;
static int delay_read_addr = -1, delay_write_addr = -1, delay_prop = -1;
static void (*gauge_hook)(int prop, int read_count);
#define time_after_eq(a, b) ((long)((a) - (b)) >= 0)
struct fake_io {
  unsigned int regs[0x1000];
  int props[PROP_COUNT], prop_error, read_error, write_error, ignored_write;
  int prop_reads[PROP_COUNT];
  int read_error_after_write;
  int health, health_error, pets, input_writes, charge_writes;
};

typedef int irqreturn_t;
#define IRQ_HANDLED 1
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#define min(a, b) ((a) < (b) ? (a) : (b))
#define min_t(t, a, b) min((t)(a), (t)(b))
#define dev_warn(...) ((void)0)
#define current get_current()
#define msecs_to_jiffies(x) (x)
#define schedule_delayed_work(work, delay) ((void)(work), (void)(delay))
#define time_before(a, b) ((long)((a) - (b)) < 0)
#pragma GCC diagnostic ignored "-Wunused-parameter"

struct power_supply {
  struct device dev;
  void *drv_data;
  int num_supplies;
};
static void *power_supply_get_drvdata(struct power_supply *psy) {
  return psy->drv_data;
}
enum {
  POWER_SUPPLY_USB_TYPE_C,
  POWER_SUPPLY_USB_TYPE_PD,
  POWER_SUPPLY_USB_TYPE_PD_PPS,
  POWER_SUPPLY_USB_TYPE_PD_SPR_AVS,
  POWER_SUPPLY_USB_TYPE_PD_PPS_SPR_AVS
};
static struct {
  int values[110], error, counts[110], change_prop, change_value, change_count;
} supplier;
static int
power_supply_get_property_from_supplier(void *psy, int prop,
                                        union power_supply_propval *val) {
  io_ops++;
  supplier.counts[prop]++;
  if (supplier.error == prop)
    return -ENODEV;
  val->intval = supplier.values[prop];
  if (supplier.change_prop == prop &&
      supplier.counts[prop] == (supplier.change_count ? supplier.change_count : 2))
    val->intval = supplier.change_value;
  return 0;
}
static int skin_value, skin_error, skin_reads, skin_channel_error;
static __attribute__((unused)) void *devm_iio_channel_get(void *dev, const char *name)
{
  (void)dev; if (strcmp(name, "charging_skin")) abort();
  return skin_channel_error ? (void *)(intptr_t)skin_channel_error : &skin_value;
}
static unsigned long skin_delay;
static void (*skin_hook)(void);
static bool watch_rate_changes;
static int uncut_rate_changes;
static int __attribute__((unused)) iio_read_channel_processed(void *channel, int *value)
{
  (void)channel; skin_reads++; io_ops++; jiffies += skin_delay;
  *value = skin_value;
  if (skin_hook) skin_hook();
  return skin_error;
}
/* @hold_balance_types@ */
struct work_struct { int unused; };
struct delayed_work { struct work_struct work; };
struct notifier_block { int unused; };
struct smb_match_data {
  int gen;
  unsigned int icl_max_ua, icl_step_ua, icl_status, usbin_current_scale;
  unsigned int fcc_step_ua;
  unsigned int fcc_max_ua, fv_min_uv, fv_max_uv, fv_step_uv;
};
struct power_supply_battery_info {
  int temp_alert_min, temp_alert_max, voltage_max_design_uv;
  int constant_charge_voltage_max_uv, constant_charge_current_max_ua;
};
static struct power_supply_battery_info battery_info;
static int battery_info_refs, battery_info_error;
static int power_supply_get_battery_info(struct power_supply *psy,
                                        struct power_supply_battery_info **info)
{ if (battery_info_error) return battery_info_error; *info = &battery_info; battery_info_refs++; return 0; }
static void power_supply_put_battery_info(struct power_supply *psy,
                                         struct power_supply_battery_info *info)
{ if (info != &battery_info || battery_info_refs != 1) abort(); battery_info_refs--; }
static bool power_supply_battery_info_has_prop(struct power_supply_battery_info *info,
                                              enum power_supply_property prop)
{
  if (prop == POWER_SUPPLY_PROP_CONSTANT_CHARGE_VOLTAGE_MAX)
    return info->constant_charge_voltage_max_uv > 0;
  if (prop == POWER_SUPPLY_PROP_VOLTAGE_MAX_DESIGN)
    return info->voltage_max_design_uv > 0;
  if (prop == POWER_SUPPLY_PROP_CONSTANT_CHARGE_CURRENT_MAX)
    return info->constant_charge_current_max_ua > 0;
  abort();
}
typedef u64 ktime_t;
struct alarm { u64 deadline; bool armed; };
struct wakeup_source { bool active; unsigned int wakes; };
static bool rtc_present;
static int sleep_source_count, sleep_source_refs, sleep_source_error;
static struct power_supply sleep_supply;
static bool sleep_source_present;
static unsigned int hard_wakes, alarm_cancels;
#define ms_to_ktime(ms) (ms)
static void alarm_start(struct alarm *alarm, ktime_t deadline)
{ alarm->deadline = deadline; alarm->armed = true; }
static int alarm_cancel(struct alarm *alarm)
{ int prior = alarm->armed; alarm->armed = false; alarm_cancels++; return prior; }
static void *alarmtimer_get_rtcdev(void)
{ return rtc_present ? &rtc_present : NULL; }
static void __pm_stay_awake(struct wakeup_source *ws)
{ if (ws) { ws->active = true; ws->wakes++; } }
static void __pm_relax(struct wakeup_source *ws)
{ if (ws) ws->active = false; }
static void wakeup_source_unregister(struct wakeup_source *ws)
{ if (ws) ws->active = false; }
static void pm_system_wakeup(void) { hard_wakes++; }
static bool device_may_wakeup(struct device *dev)
{ return dev && dev->may_wake; }
static int boot_input_cells = 1;
static int taper_cells = 1;
static int device_property_count_u32(void *dev, const char *name)
{
  (void)dev;
  if (!strcmp(name, "qcom,boot-input-current-microamp")) return boot_input_cells;
  if (!strcmp(name, "qcom,higher-current-taper-microvolt")) return taper_cells;
  if (strcmp(name, "power-supplies")) abort();
  return sleep_source_count;
}
struct smb_chip {
  const struct smb_match_data *match_data;
  unsigned int icl_status, usbin_current_scale;
  struct fwnode_handle *usb_current_node;
  struct notifier_block psy_nb;
  struct delayed_work charge_control_work;
  struct smb_hold_balance hold_balance;
  bool hold_balance_monitoring;
  bool safety_feed_valid;
  bool sleep_enabled, sleep_prepared, sleep_source_changed, sleep_input_off;
  bool sleep_usb_independent;
  struct alarm sleep_alarm;
  struct wakeup_source *sleep_ws;
  u64 safety_feed_deadline_ms;
  bool safety_afp_enabled, safety_afp_armed;
  int status_change_work;
  unsigned long safety_start_after;
  bool source_control;
  bool usb_hold_enabled, usb_hold_armed, usb_hold_blocked;
  unsigned long usb_hold_after;
  unsigned int input_max_ua, input_requested_ua, input_programmed_ua;
  unsigned int icl_step_ua, icl_max_ua;

  struct fake_io *regmap;
  void *battery_psy;
  void *dev, *chg_psy;
  int base, charge_control_lock, charge_control_start, charge_control_end;
  int gen, initial_charge_enable, initial_usb_suspend;
  bool charge_control_inhibited, safety_enabled, safety_ready, safety_stopped;
  bool safety_user_suspend, safety_input_held;
  int safety_fault_latch;
  int safety_error, safety_temp_min, safety_temp_max, safety_voltage_max,
      safety_current_max;
  unsigned int safety_fv_sel, safety_fcc_sel;
  unsigned int active_fcc_ua, legacy_fcc_ua, fcc_audit_limit_ua;
  bool active_fcc_temperature_ready;
  unsigned int higher_input_ua, higher_fcc_ua;
  unsigned int taper_voltage_uv;
  bool taper_bulk_ready, taper_latched, taper_terminated;
  unsigned int taper_prime_count;
  u64 taper_prime_last_ms, taper_prime_started_ms;
  bool higher_temperature_ready, higher_icl_invalid;
  unsigned long higher_awake_after;
  u64 higher_ready_after_ms;
  bool higher_source_valid, higher_source_changed;
  int higher_source_values[6];
  void *charging_skin_chan;
  bool fcc_transition, fcc_resume_active, fcc_config_invalid;
  unsigned long fcc_ready_after;
};
static struct {
  bool safety, gauge, supplier, ceiling, hold, active;
  unsigned int limit, active_limit, higher_input, higher_fcc;
  bool higher_input_present, higher_fcc_present;
  int limit_error, active_error;
  bool boot_present;
  unsigned int boot_input;
  int boot_error;
  bool taper_present;
  unsigned int taper_uv;
  int taper_error;
} probe_properties;
static bool device_property_read_bool(void *dev, const char *name) {
  if (!strcmp(name, "qcom,software-charge-safety")) return probe_properties.safety;
  if (!strcmp(name, "qcom,usb-powered-charge-hold")) return probe_properties.hold;
  abort();
}
static bool device_property_present(void *dev, const char *name) {
  if (!strcmp(name, "qcom,higher-current-taper-microvolt")) return probe_properties.taper_present;
  if (!strcmp(name, "qcom,boot-input-current-microamp")) return probe_properties.boot_present;
  if (!strcmp(name, "qcom,fuel-gauge")) return probe_properties.gauge;
  if (!strcmp(name, "power-supplies")) return probe_properties.supplier;
  if (!strcmp(name, "input-current-limit-microamp")) return probe_properties.ceiling;
  if (!strcmp(name, "qcom,active-charge-current-microamp")) return probe_properties.active;
  if (!strcmp(name, "qcom,higher-input-current-microamp")) return probe_properties.higher_input_present;
  if (!strcmp(name, "qcom,higher-charge-current-microamp")) return probe_properties.higher_fcc_present;
  abort();
}
static int device_property_read_u32(void *dev, const char *name, unsigned int *value) {
  if (!strcmp(name, "qcom,higher-current-taper-microvolt")) {
    if (probe_properties.taper_error) return probe_properties.taper_error;
    *value = probe_properties.taper_uv;return 0;
  }
  if (!strcmp(name, "qcom,boot-input-current-microamp")) {
    if (probe_properties.boot_error) return probe_properties.boot_error;
    *value = probe_properties.boot_input;
    return 0;
  }
  if (!strcmp(name, "qcom,active-charge-current-microamp")) {
    if (probe_properties.active_error) return probe_properties.active_error;
    *value = probe_properties.active_limit;
    return 0;
  }
  if (!strcmp(name, "qcom,higher-input-current-microamp")) { if (!probe_properties.higher_input_present) return -EINVAL; *value = probe_properties.higher_input; return 0; }
  if (!strcmp(name, "qcom,higher-charge-current-microamp")) { if (!probe_properties.higher_fcc_present) return -EINVAL; *value = probe_properties.higher_fcc; return 0; }
  if (strcmp(name, "input-current-limit-microamp")) abort();
  if (probe_properties.limit_error) return probe_properties.limit_error;
  *value = probe_properties.limit;
  return 0;
}
#define dev_err_probe(dev, error, ...) (error)
static int regmap_read(struct fake_io *io, unsigned int addr,
                       unsigned int *val) {
  io_ops++;
  if ((int)addr == delay_read_addr) {
    jiffies += io_delay;
    delay_read_addr = -1;
  }
  if ((int)addr == io->read_error)
    return -EIO;

  *val = io->regs[addr];
  if (addr == 0x308 && apsd_change_after && ++apsd_reads == apsd_change_after)
    *val = apsd_new_value;
  if (addr == 0x340 && (*val & 1))
    input_cut_read = true;
  if (addr == 0x42 && !(*val & 1))
    charge_cut_read = true;
  return 0;
}
static int regmap_update_bits(struct fake_io *io, unsigned int addr,
                              unsigned int mask, unsigned int val) {
  io_ops++;
  if ((int)addr == delay_write_addr) {
    jiffies += io_delay;
    delay_write_addr = -1;
  }

  if (watch_rate_changes && (addr == 0x61 || addr == 0x370 || addr == 0x366 ||
      addr == 0x342 || addr == 0x365) &&
      ((io->regs[addr] & mask) != (val & mask)) &&
      (!(io->regs[0x340] & 1) || (io->regs[0x42] & 1)))
    uncut_rate_changes++;
  if (enable_afp && addr == 0x340 && !(val & mask & 1) &&
      !(io->regs[0x651] & 0x80))
    unprotected_releases++;
  if (addr == 0x651 && (mask & 0x80)) {
    if (val & 0x80)
      afp_sets++;
    else {
      afp_clears++;
      if (require_cutoff_reads && (!input_cut_read || !charge_cut_read))
        unsafe_disarms++;
    }
  }
  if (addr == 0x340)
    io->input_writes++;
  if (addr == 0x42)
    io->charge_writes++;
  if ((int)addr == io->write_error)
    return -EIO;
  if ((int)addr != io->ignored_write)
    io->regs[addr] = (io->regs[addr] & ~mask) | (val & mask);
  if ((int)addr == io->read_error_after_write)
    io->read_error = addr;
  return 0;
}
static int regmap_write(struct fake_io *io, unsigned int addr,
                        unsigned int val) {
  io_ops++;
  if ((int)addr == delay_write_addr) {
    jiffies += io_delay;
    delay_write_addr = -1;
  }
  if ((int)addr == io->write_error)
    return -EIO;
  if (addr == 0x643)
    io->pets++;
  io->regs[addr] = val;
  return 0;
}

#include <assert.h>
#include <stddef.h>
#define ERR_PTR(e) ((void *)(intptr_t)(e))
#define IS_ERR(p) ((uintptr_t)(p) >= (uintptr_t)-4095)
#define IS_ERR_OR_NULL(p) (!(p) || IS_ERR(p))
#define PTR_ERR(p) ((int)(intptr_t)(p))
#define container_of(p, t, m) ((t *)((char *)(p) - offsetof(t, m)))
#define NOTIFY_OK 1
#define PSY_EVENT_PROP_CHANGED 1
#define dev_warn_ratelimited(...) ((void)0)
struct fwnode_handle { int id; };
static struct fwnode_handle budget_node;
static struct device budget_device;
static struct power_supply budget_supply;
static bool provider_exists, provider_busy, provider_bound, supply_exists, provider_locked;
static int budget_value, budget_error, budget_reads, change_after, changed_value;
static int device_refs, supply_refs, supply_error, notify_at_read;
static int platform_bus_type;
static void *dev_fwnode(struct device *d) { return d->node; }
static struct device *bus_find_device_by_fwnode(void *bus, void *node)
{
 assert(bus == &platform_bus_type && node == &budget_node);
 if (!provider_exists) return NULL;
 device_refs++; return &budget_device;
}
static bool device_trylock(struct device *d)
{ assert(d == &budget_device); if (provider_busy) return false; assert(!provider_locked); provider_locked = true; return true; }
static bool device_is_bound(struct device *d)
{ assert(d == &budget_device && provider_locked); return provider_bound; }
static struct power_supply *power_supply_get_by_reference(void *node, const char *property)
{
 if (!strcmp(property, "power-supplies")) {
   if (sleep_source_error) return ERR_PTR(sleep_source_error);
   if (!sleep_source_present) return NULL;
   sleep_source_refs++; return &sleep_supply;
 }
 assert(node == &budget_node && !strcmp(property, "qcom,usb-current-provider"));
 assert(provider_locked && provider_bound);
 if (supply_error) return ERR_PTR(supply_error);
 if (!supply_exists) return NULL;
 supply_refs++; return &budget_supply;
}
static void power_supply_put(struct power_supply *p)
{ if (p == &sleep_supply) { assert(sleep_source_refs == 1); sleep_source_refs--; return; }
  assert(p == &budget_supply && provider_locked && supply_refs == 1); supply_refs--; }
static void device_unlock(struct device *d)
{ assert(d == &budget_device && provider_locked && supply_refs == 0); provider_locked = false; }
static void put_device(struct device *d)
{ assert(d == &budget_device && !provider_locked && device_refs == 1); device_refs--; }

static int power_supply_get_property(void *object, int prop,
                                     union power_supply_propval *val) {
  io_ops++;
  if (object == &budget_supply) {
    assert(provider_locked && supply_refs == 1 && prop == POWER_SUPPLY_PROP_CURRENT_MAX);
    budget_reads++;
    if (budget_error) return budget_error;
    val->intval = budget_value;
    if (budget_reads == change_after) budget_value = changed_value;
    if (budget_reads == notify_at_read) mock_mod(0);
    return 0;
  }
  struct fake_io *io = object;
  io->prop_reads[prop]++;
  if (gauge_hook) gauge_hook(prop, io->prop_reads[prop]);
  if (prop == delay_prop) {
    jiffies += io_delay;
    delay_prop = -1;
  }
  if (io->prop_error == prop)
    return -EIO;
  val->intval = io->props[prop];
  return 0;
}
static int smb_get_prop_health(struct smb_chip *chip, int *health) {
  *health = chip->regmap->health;
  return chip->regmap->health_error;
}
