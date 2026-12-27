#!/usr/bin/env python3
"""Run the optional OnePlus gauge identity helper against a scripted bus."""

import os
from pathlib import Path
import re
import shlex
import subprocess
import sys
import tempfile


if not __debug__:
    raise SystemExit("enable assertions")
root = Path(sys.argv[1]) / "drivers/power/supply"
source = (root / "bq27xxx_battery.c").read_text()
bus = (root / "bq27xxx_battery_i2c.c").read_text()
assert "if (ret != ARRAY_SIZE(msg))\n\t\treturn -EIO;" in bus
assert "if (ret != 1)\n\t\treturn -EINVAL;" in bus
assert "#define bq27411_regs bq27421_regs" in source
registers, = re.findall(r"(?ms)^\s*bq27421_regs\[BQ27XXX_REG_MAX\] = \{(.*?)^\s*\},", source)
for key, address in (("CTRL", "00"), ("FLAGS", "06")):
    assert f"[BQ27XXX_REG_{key}] = 0x{address}," in registers

# Keep the query private to the probe and independent of power-supply registration.
setup, = re.findall(r"(?ms)^int bq27xxx_battery_setup\(.*?^\}", source)
assert source.count("bq27411_identity(di);") == 1
assert source.count("bq27xxx_battery_settings(di);") == 1
assert setup.index("di->regs") < setup.index("bq27411_identity(di)") < setup.index("devm_power_supply_register")
assert """bool identity_only = di->chip == BQ27411 &&
		of_machine_is_compatible("oneplus,instantnoodle") &&
		of_device_is_compatible(di->dev->of_node, "ti,bq27411");""" in setup
assert "if (identity_only)\n\t\tbq27411_identity(di);" in setup
assert "if (!identity_only)\n\t\tbq27xxx_battery_settings(di);\n\tbq27xxx_battery_update(di);" in setup
assert setup.count("identity_only") == 3
functions = source[source.index("static int bq27411_identity_word("):source.index(setup)]
program = r"""
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef uint16_t u16;
typedef int atomic_t;
#define ATOMIC_INIT(x) (x)
static int atomic_xchg(int *p, int n) { int old = *p; *p = n; return old; }
struct bq27xxx_device_info { int dev; };
enum { BQ27XXX_REG_CTRL, BQ27XXX_REG_FLAGS = 6 };
static char result[120];
static int logs, step, failed, injected, override, delay;
static const int sequence[] = {0, -1, 1, -1, -6, 0, -1, 2, -1, 0, -1, -6};
static const int values[] = {0, 0x238e, 0, 0x421, 0x108, 0, 0x238e, 0, 0x110, 0, 0x238e, 0x108};
static int transfer(int op)
{
    int i = step++;
    assert(i < 12 && i <= failed && op == sequence[i]);
    if (op >= 0) {
        assert(!delay);
        delay = i != failed;
    } else {
        assert(delay == (op == -1 ? 2 : 0));
        delay = 0;
    }
    return i == failed ? -EIO : i == injected ? override : values[i];
}
static int bq27xxx_write(struct bq27xxx_device_info *di, int reg, u16 value, bool single)
{
    assert(di && !single && reg == 0 && value <= 2);
    return transfer(value);
}
static int bq27xxx_read(struct bq27xxx_device_info *di, int reg, bool single)
{
    assert(di && !single && (reg == 0 || reg == 6));
    return transfer(reg == 0 ? -1 : -6);
}
#define BQ27XXX_MSLEEP(n) do { assert((n) == 10 && delay == 1); delay = 2; } while (0)
#define dev_info(dev, ...) do { (void)(dev); logs++; snprintf(result, sizeof(result), __VA_ARGS__); } while (0)
#define dev_warn dev_info
""" + functions + r"""
int main(void)
{
    struct bq27xxx_device_info di = {0};
    char expect[120];
    int count;
    assert(scanf("%d%d%d%d %119[^\n]", &failed, &injected, &override, &count, expect) == 5);
    assert(bq27411_identity_word(&di, 3) == -EINVAL && step == 0);
    bq27411_identity(&di);
    bq27411_identity(&di);
    assert(logs == 1 && count == step && !delay);
    assert(result[strcspn(result, "\n")] == '\n');
    result[strcspn(result, "\n")] = 0;
    assert(strcmp(expect, result) == 0);
    return 0;
}
"""

with tempfile.TemporaryDirectory() as tmp:
    binary = str(Path(tmp) / "test")
    cc = shlex.split(os.environ.get("HOST_CC", "cc"))
    subprocess.run([*cc, "-std=c11", "-Wall", "-Wextra", "-Werror", "-x", "c", "-",
                    "-o", binary], input=program, text=True, check=True)

    def check(count, result, *, failed=12, index=-1, value=0):
        data = f"{failed} {index} {value} {count} gauge identity: {result}\n"
        subprocess.run([binary], input=data, text=True, check=True, timeout=3)

    def reject(count, stage, reason, **kwargs):
        check(count, f"unavailable at {stage} ({reason})", **kwargs)

    check(12, "type=0x0421 firmware=0x0110")
    stages = (
        "initial status", "initial status", "type", "type", "initial flags",
        "pre-firmware status", "pre-firmware status", "firmware", "firmware",
        "final status", "final status", "final flags",
    )
    for i, stage in enumerate(stages):
        reject(i + 1, stage, "I/O", failed=i)
    for model in (0x0602, 0xa5ff, 0xffa5, 0x1234):
        check(4, f"type=0x{model:04x} only", index=3, value=model)
    for i in (3, 8):
        for invalid in (0, 1, 2, 0x238e, 0xffff):
            reject(i + 1, stages[i], "invalid reply", index=i, value=invalid)
    reject(9, "firmware", "invalid reply", index=8, value=0x0421)
    for invalid in (0, 0xffff):
        reject(2, "initial status", "invalid reply", index=1, value=invalid)
    for i in (1, 6, 10):
        for bit in (15, 14, 13, 12, 11, 10, 7):
            reject(max(4, i + 1), stages[i], "state", index=i, value=0x238e ^ (1 << bit))
    for i in (4, 11):
        for bit in (3, 4, 5):
            reject(i + 1, stages[i], "state", index=i, value=0x108 ^ (1 << bit))
print("BQ27411 identity, transfer failures, invalid states and duplicate setup passed")
