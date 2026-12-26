#!/usr/bin/env python3
"""Compile the diagnostic and standard BQ27411 reads against scripted gauge data."""

import os
from pathlib import Path
import re
import shlex
import subprocess
import sys
import tempfile


source = (Path(sys.argv[1]) / "drivers/power/supply/bq27xxx_battery.c").read_text()
assert "#define bq27411_regs bq27421_regs" in source
registers, = re.findall(r"(?ms)^\s*bq27421_regs\[BQ27XXX_REG_MAX\] = \{(.*?)^\s*\},", source)
for key, address in (("NAC", "08"), ("RC", "0c"), ("FCC", "0e"), ("SOC", "1c")):
    assert f"[BQ27XXX_REG_{key}] = 0x{address}," in registers
assert "static DEVICE_ATTR_ADMIN_RO(bq27411_capacities);" in source
assert re.search(r'if \(di->chip == BQ27411\) \{\s*ret = device_create_file\(&di->bat->dev, '
                 r'&dev_attr_bq27411_capacities\);', source)
assert re.search(r'if \(di->chip == BQ27411\)\s*device_remove_file\(&di->bat->dev, '
                 r'&dev_attr_bq27411_capacities\);', source)

functions = []
for name in ["bq27xxx_battery_read_" + field for field in ("soc", "charge", "nac", "rc", "fcc")] + [
        "bq27411_read_capacities", "bq27411_capacities_show"]:
    fn, = re.findall(r"(?ms)^static [^{;]*\b" + name + r"\([^;]*?\n\{.*?^\}", source)
    functions.append(fn)

program = r"""
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/types.h>

typedef uint8_t u8;
enum { BQ27XXX_REG_SOC, BQ27XXX_REG_NAC, BQ27XXX_REG_RC, BQ27XXX_REG_FCC };
enum { BQ27XXX_O_SOC_SI = 1, BQ27XXX_O_ZERO = 2, BQ27XXX_CURRENT_CONSTANT = 3570, BQ27XXX_RS = 20 };
struct bq27xxx_device_info { int opts; bool lock, removed; };
struct power_supply { struct bq27xxx_device_info *di; };
struct device { struct power_supply *psy; };
struct device_attribute;
union power_supply_propval { int intval; };

#define dev_get_drvdata(dev) ((dev)->psy)
#define power_supply_get_drvdata(psy) ((psy)->di)
#define dev_dbg(...) ((void)0)
#define sysfs_emit(buf, ...) snprintf(buf, 80, __VA_ARGS__)
static void mutex_lock(bool *lock) { assert(!*lock); *lock = true; }
static void mutex_unlock(bool *lock) { assert(*lock); *lock = false; }

static int values[] = {52, 2178, 1734, 3348, 52};
static int pos, fail;
static int bq27xxx_read(struct bq27xxx_device_info *di, u8 reg, bool single)
{
    assert(di->lock && !single && pos < 5 && reg == pos % 4);
    int n = pos++;
    return n == fail ? -EREMOTEIO : values[n];
}
""" + "\n".join(functions) + r"""

static void check(int error, int count)
{
    struct bq27xxx_device_info di = { .removed = error == -ENODEV };
    struct power_supply psy = { &di };
    struct device dev = { &psy };
    char buf[80] = "";
    pos = 0;
    ssize_t n = bq27411_capacities_show(&dev, NULL, buf);
    assert(!di.lock && pos == count);
    if (error)
        assert(n == error && !*buf);
    else
        assert(n == (ssize_t)strlen(buf) && !strcmp(buf, "52 2178000 1734000 3348000\n"));
}

int main(void)
{
    for (fail = 0; fail < 5; ++fail)
        check(-EREMOTEIO, fail + 1);
    check(-ENODEV, 0);
    check(0, 5);
    values[4] = 53;
    check(-EAGAIN, 5);
    return 0;
}
"""
with tempfile.TemporaryDirectory() as tmp:
    binary = Path(tmp) / "test"
    compiler = shlex.split(os.environ.get("HOST_CC", "cc"))
    subprocess.run(compiler + ["-Wall", "-Wextra", "-Werror", "-Wno-unused-parameter",
                               "-x", "c", "-", "-o", binary], check=True, input=program, text=True)
    subprocess.run([binary], check=True)
print("BQ27411 capacity snapshot checks passed")
