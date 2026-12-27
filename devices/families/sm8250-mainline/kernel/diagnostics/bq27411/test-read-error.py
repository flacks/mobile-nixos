#!/usr/bin/env python3
"""Exercise the optional diagnostic on a patched kernel tree using host C."""

import os
from pathlib import Path
import re
import shlex
import subprocess
import sys
import tempfile


source = (Path(sys.argv[1]) / "drivers/power/supply/bq27xxx_battery.c").read_text()
# Use the kernel's field offsets and sharing rules. All bus operations are stubs.
declarations = []
for start in ("struct bq27xxx_dm_reg ", "enum bq27xxx_dm_reg_id ",
              "static struct bq27xxx_dm_reg bq27411_dm_regs[] = ",
              "static const char * const bq27xxx_dm_reg_name[] = "):
    declaration, = re.findall(r"(?ms)^" + re.escape(start) + r"\{.*?^\};", source)
    declarations.append(declaration)
functions = []
for name in ("bq27xxx_battery_checksum_dm_block", "bq27xxx_battery_read_dm_block",
             "bq27xxx_dm_reg_ptr", "bq27xxx_battery_update_dm_block",
             "bq27xxx_battery_write_dm_block"):
    fn, = re.findall(r"(?ms)^static [^{;]*\b" + name + r"\([^;]*?\n\{.*?^\}", source)
    functions.append(fn)

program = r"""
#include <assert.h>
#include <errno.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

typedef uint8_t u8;
typedef uint16_t u16, __be16;
""" + "\n".join(declarations) + r"""
enum { BQ27XXX_O_RAM = 1, BQ27XXX_O_CFGUP = 2, BQ27XXX_DM_CTRL = 4 };
enum { BQ27XXX_DM_CLASS, BQ27XXX_DM_BLOCK, BQ27XXX_DM_DATA, BQ27XXX_DM_CKSUM };
enum { BQ27XXX_DM_SZ = 32 };
struct bq27xxx_device_info { int dev, opts; struct bq27xxx_dm_reg *dm_regs; };
struct bq27xxx_dm_buf { u8 class, block, data[BQ27XXX_DM_SZ]; bool has_data, dirty; };

static int next, failure, error;
static char message[160];

static int step(int id)
{
    assert(next++ == id);
    return id == failure ? error : 0;
}

#define dev_err(dev, ...) do { assert(!message[0]); \
    snprintf(message, sizeof(message), __VA_ARGS__); } while (0)
#define dev_warn(dev, ...) assert(0)
#define dev_info(dev, fmt, name, ...) ((void)(name))
#define be16_to_cpup(p) __builtin_bswap16(*(p))
#define cpu_to_be16(v) __builtin_bswap16(v)
#define bq27xxx_battery_set_cfgupdate(di) unexpected_write()
#define bq27xxx_battery_soft_reset(di) unexpected_write()
#define bq27xxx_write_block(...) unexpected_write()
#define BQ27XXX_MSLEEP(n) assert((n) == 1 && next == 2)

static int unexpected_write(void)
{
    assert(0);
    return -EIO;
}

static int bq27xxx_write(struct bq27xxx_device_info *di, u8 reg, u8 val, bool single)
{
    assert(di && single && val == (reg == BQ27XXX_DM_CLASS ? 82 : 0));
    return step(reg);
}

static int bq27xxx_read_block(struct bq27xxx_device_info *di, u8 reg, u8 *dst, int n)
{
    assert(di && n == BQ27XXX_DM_SZ);
    memset(dst, 0, n);
    return step(reg);
}

static int bq27xxx_read(struct bq27xxx_device_info *di, u8 reg, bool single)
{
    assert(di && single);
    int rc = step(reg);
    return rc < 0 ? rc : (failure == 4 ? 0 : 255);
}
""" + "\n".join(functions) + r"""

int main(void)
{
    struct bq27xxx_device_info di = {
        .opts = BQ27XXX_O_RAM | BQ27XXX_O_CFGUP, .dm_regs = bq27411_dm_regs
    };
    const char *stages[] = {"class select", "block select", "data read",
                            "checksum read", "checksum mismatch"};
    int errors[] = {-EINVAL, -EIO};
    for (failure = 0; failure <= 5; failure++) {
        for (int e = 0; e < 2; e++) {
            next = 0;
            message[0] = 0;
            error = errors[e];
            struct bq27xxx_dm_buf buf = {.class = 82, .has_data = true};
            int rc = bq27xxx_battery_read_dm_block(&di, &buf);
            assert(next == (failure < 4 ? failure + 1 : 4));
            assert(!buf.dirty);
            /* All three fields in the shared block differ from the mock data.
             * Only a valid read may stage a change. Never commit valid data. */
            const unsigned int values[] = {
                [BQ27XXX_DM_DESIGN_CAPACITY] = 4000,
                [BQ27XXX_DM_DESIGN_ENERGY] = 15000,
                [BQ27XXX_DM_TERMINATE_VOLTAGE] = 3200,
            };
            for (size_t id = 0; id < sizeof(values) / sizeof(values[0]); id++) {
                struct bq27xxx_dm_buf copy = buf;
                assert(bq27xxx_dm_reg_ptr(&copy, &di.dm_regs[id]));
                bq27xxx_battery_update_dm_block(&di, &copy, id, values[id]);
                assert(copy.dirty == (failure == 5));
                if (failure != 5) {
                    assert(!memcmp(copy.data, buf.data, sizeof(buf.data)));
                    assert(!bq27xxx_battery_write_dm_block(&di, &copy));
                }
            }
            if (failure == 5) {
                assert(!rc && buf.has_data && !message[0]);
                continue;
            }
            assert(!buf.has_data && rc == (failure == 4 ? -EINVAL : error));
            char expected[160];
            snprintf(expected, sizeof(expected),
                     "chip memory read failed at %s: %d\n", stages[failure], rc);
            assert(!strcmp(message, expected));
        }
    }
    return 0;
}
"""
with tempfile.TemporaryDirectory() as tmp:
    binary = Path(tmp) / "test"
    compiler = shlex.split(os.environ.get("HOST_CC", "cc"))
    subprocess.run(compiler + ["-Wall", "-Wextra", "-Werror", "-x", "c", "-", "-o", binary],
                   check=True, input=program, text=True)
    subprocess.run([binary], check=True)
print("Gauge read diagnostics passed read, discard and update checks")
