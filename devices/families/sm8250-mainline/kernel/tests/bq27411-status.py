#!/usr/bin/env python3
"""Exercise the patched gauge reporting paths without a battery or I2C writes."""
import os
from pathlib import Path
import re
import shlex
import subprocess
import sys
import tempfile


source = Path(sys.argv[1]).read_text()
functions = []
for name in ("bq27xxx_battery_is_full", "bq27xxx_battery_current_and_status",
             "bq27xxx_battery_capacity_level"):
    match, = re.findall(r"(?ms)^static [^{;]*\b" + name + r"\([^;]*?\n\{.*?^\}", source)
    functions.append(match)

defines = re.findall(r"(?m)^#define (?:BQ27000_FLAG_|BQ27XXX_FLAG_|BQ27Z561_FLAG_|"
                     r"BQ27XXX_O_ZERO|BQ27Z561_O_BITS|BQ27XXX_RS|BQ27XXX_CURRENT_CONSTANT).*", source)
program = r"""
#include <assert.h>
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
typedef int16_t s16;
#define BIT(n) (1U << (n))
#define dev_dbg(...) ((void)0)
#define dev_err(...) ((void)0)
enum { BQ27411, BQ27421, BQ27XXX_REG_AI, BQ27XXX_REG_FLAGS };
enum { POWER_SUPPLY_STATUS_DISCHARGING, POWER_SUPPLY_STATUS_CHARGING,
       POWER_SUPPLY_STATUS_NOT_CHARGING, POWER_SUPPLY_STATUS_FULL };
enum { POWER_SUPPLY_CAPACITY_LEVEL_NORMAL, POWER_SUPPLY_CAPACITY_LEVEL_FULL,
       POWER_SUPPLY_CAPACITY_LEVEL_LOW, POWER_SUPPLY_CAPACITY_LEVEL_CRITICAL };
union power_supply_propval { int intval; };
struct bq27xxx_reg_cache { int capacity, flags; };
struct bq27xxx_device_info { int chip, opts; struct bq27xxx_reg_cache cache; };
static int sample, flags;
static int bq27xxx_read(struct bq27xxx_device_info *di, int reg, bool single)
{
    (void)di;
    assert(!single);
    assert(reg == BQ27XXX_REG_AI || reg == BQ27XXX_REG_FLAGS);
    return reg == BQ27XXX_REG_AI ? sample : flags;
}
""" + "\n".join(defines + functions) + r"""

static void check(int chip, int percent, int ma, int status, int level)
{
    struct bq27xxx_device_info di = { .chip = chip };
    struct bq27xxx_reg_cache fresh = { percent, flags };
    union power_supply_propval st, current, cl;

    sample = (uint16_t)ma;
    /* During periodic refresh, the published cache still has the old SOC. */
    di.cache.capacity = percent == 100 ? 79 : 100;
    assert(!bq27xxx_battery_current_and_status(&di, &current, &st, &fresh));
    assert(st.intval == status && current.intval == ma * 1000);
    di.cache = fresh;
    assert(!bq27xxx_battery_current_and_status(&di, NULL, &st, NULL));
    assert(st.intval == status);
    assert(!bq27xxx_battery_capacity_level(&di, &cl));
    assert(cl.intval == level);
    assert(di.cache.capacity == percent && di.cache.flags == flags);
}

int main(void)
{
    flags = BQ27XXX_FLAG_FC;
    check(BQ27411, 79, 991, POWER_SUPPLY_STATUS_CHARGING, POWER_SUPPLY_CAPACITY_LEVEL_NORMAL);
    /* FC remained set while the gauge rose from 83 to 84 percent. */
    check(BQ27411, 83, 986, POWER_SUPPLY_STATUS_CHARGING, POWER_SUPPLY_CAPACITY_LEVEL_NORMAL);
    check(BQ27411, 84, 610, POWER_SUPPLY_STATUS_CHARGING, POWER_SUPPLY_CAPACITY_LEVEL_NORMAL);
    check(BQ27411, 84, 0, POWER_SUPPLY_STATUS_NOT_CHARGING, POWER_SUPPLY_CAPACITY_LEVEL_NORMAL);
    check(BQ27411, 99, 0, POWER_SUPPLY_STATUS_NOT_CHARGING, POWER_SUPPLY_CAPACITY_LEVEL_NORMAL);
    check(BQ27411, -1, 120, POWER_SUPPLY_STATUS_CHARGING, POWER_SUPPLY_CAPACITY_LEVEL_NORMAL);
    check(BQ27411, 83, 0, POWER_SUPPLY_STATUS_NOT_CHARGING, POWER_SUPPLY_CAPACITY_LEVEL_NORMAL);
    check(BQ27411, 83, -82, POWER_SUPPLY_STATUS_DISCHARGING, POWER_SUPPLY_CAPACITY_LEVEL_NORMAL);
    check(BQ27411, 100, 0, POWER_SUPPLY_STATUS_FULL, POWER_SUPPLY_CAPACITY_LEVEL_FULL);
    /* Real FC + 100% readings while the charger was still delivering current.
     * Capacity level describes the estimate, status describes the flow. */
    check(BQ27411, 100, 492, POWER_SUPPLY_STATUS_CHARGING, POWER_SUPPLY_CAPACITY_LEVEL_FULL);
    check(BQ27411, 100, 35, POWER_SUPPLY_STATUS_CHARGING, POWER_SUPPLY_CAPACITY_LEVEL_FULL);
    check(BQ27411, 100, 21, POWER_SUPPLY_STATUS_CHARGING, POWER_SUPPLY_CAPACITY_LEVEL_FULL);
    check(BQ27411, 100, 1, POWER_SUPPLY_STATUS_CHARGING, POWER_SUPPLY_CAPACITY_LEVEL_FULL);
    check(BQ27411, 100, -1, POWER_SUPPLY_STATUS_DISCHARGING, POWER_SUPPLY_CAPACITY_LEVEL_FULL);
    check(BQ27421, 79, 991, POWER_SUPPLY_STATUS_FULL, POWER_SUPPLY_CAPACITY_LEVEL_FULL);
    check(BQ27421, 100, 492, POWER_SUPPLY_STATUS_FULL, POWER_SUPPLY_CAPACITY_LEVEL_FULL);
    flags |= BQ27XXX_FLAG_SOC1;
    check(BQ27411, 8, -200, POWER_SUPPLY_STATUS_DISCHARGING, POWER_SUPPLY_CAPACITY_LEVEL_LOW);
    flags |= BQ27XXX_FLAG_SOCF;
    check(BQ27411, 1, -90, POWER_SUPPLY_STATUS_DISCHARGING, POWER_SUPPLY_CAPACITY_LEVEL_CRITICAL);
    /* A failed direct read must not be reported as zero current or Full. */
    struct bq27xxx_device_info di = { .chip = BQ27411, .cache.capacity = 100 };
    union power_supply_propval st = { .intval = -1 };
    sample = -5;
    assert(bq27xxx_battery_current_and_status(&di, NULL, &st, NULL) == -5);
    assert(st.intval == -1);
    sample = 991;
    flags = -5;
    assert(bq27xxx_battery_current_and_status(&di, NULL, &st, NULL) == -5);
    assert(st.intval == -1);
    flags = 0;
    check(BQ27411, 100, 0, POWER_SUPPLY_STATUS_NOT_CHARGING, POWER_SUPPLY_CAPACITY_LEVEL_NORMAL);
    check(BQ27411, 100, 50, POWER_SUPPLY_STATUS_CHARGING, POWER_SUPPLY_CAPACITY_LEVEL_NORMAL);
    check(BQ27411, 80, 0, POWER_SUPPLY_STATUS_NOT_CHARGING, POWER_SUPPLY_CAPACITY_LEVEL_NORMAL);
    return 0;
}
"""
with tempfile.TemporaryDirectory() as tmp:
    compiler = shlex.split(os.environ.get("HOST_CC", "cc"))
    binary = Path(tmp) / "status"
    subprocess.run(compiler + ["-Wall", "-Wextra", "-Werror", "-x", "c", "-", "-o", binary],
                   input=program, text=True, check=True)
    subprocess.run([binary], check=True)
print("BQ27411 status and capacity level checks passed")
