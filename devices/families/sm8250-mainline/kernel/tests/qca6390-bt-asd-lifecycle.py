#!/usr/bin/env python3
"""Compile the actual patched BT callbacks with failure-injectable regulator stubs.

Pass the fully patched pwrseq-qcom-wcn.c. This verifies callback sequencing
and error handling, not physical power delivery or the full pwrseq core.
"""
import os
from pathlib import Path
import subprocess
import sys
import tempfile


def function(source, name):
    start = source.index("static int " + name + "(")
    brace = source.index("{", start)
    depth = 1
    end = brace + 1
    while depth:
        depth += (source[end] == "{") - (source[end] == "}")
        end += 1
    return source[start:end]


source = Path(sys.argv[1]).read_text()
callbacks = "\n".join(function(source, n) for n in (
    "pwrseq_qcom_wcn_bt_enable", "pwrseq_qcom_wcn_bt_disable"))
preamble = r"""
#include <assert.h>
#include <stddef.h>
#include <stdio.h>
struct regulator { int refs, enable_error, disable_error; };
struct pwrseq_qcom_wcn_ctx {
    struct regulator *bt_vddasd;
    int *bt_gpio;
    unsigned long last_gpio_enable_jf;
};
struct pwrseq_device { struct pwrseq_qcom_wcn_ctx *ctx; };
static unsigned long jiffies = 1000;
static struct pwrseq_qcom_wcn_ctx *current_ctx;
static struct pwrseq_qcom_wcn_ctx *pwrseq_device_get_drvdata(struct pwrseq_device *p)
{ current_ctx = p->ctx; return p->ctx; }
static void pwrseq_qcom_wcn_ensure_gpio_delay(struct pwrseq_qcom_wcn_ctx *c)
{ (void)c; }
static void gpiod_set_value_cansleep(int *gpio, int value)
{
    if (value && current_ctx->bt_vddasd)
        assert(current_ctx->bt_vddasd->refs == 1);
    *gpio = value;
}
static int regulator_enable(struct regulator *r)
{ if (r->enable_error) return r->enable_error; r->refs++; return 0; }
static int regulator_disable(struct regulator *r)
{ assert(*current_ctx->bt_gpio == 0); if (r->disable_error) return r->disable_error; assert(r->refs == 1); r->refs--; return 0; }
"""
tests = r"""
int main(void) {
    int gpio = 0;
    struct regulator rail = {0};
    struct pwrseq_qcom_wcn_ctx ctx = {.bt_gpio = &gpio};
    struct pwrseq_device dev = {.ctx = &ctx};
    /* Boards without the optional supply keep the original GPIO sequence. */
    assert(pwrseq_qcom_wcn_bt_enable(&dev) == 0 && gpio == 1);
    assert(pwrseq_qcom_wcn_bt_disable(&dev) == 0 && gpio == 0);
    ctx.bt_vddasd = &rail;
    /* A failed rail enable must not assert BT_EN or acquire a reference. */
    rail.enable_error = -5;
    assert(pwrseq_qcom_wcn_bt_enable(&dev) == -5);
    assert(gpio == 0 && rail.refs == 0);
    rail.enable_error = 0;
    assert(pwrseq_qcom_wcn_bt_enable(&dev) == 0);
    assert(gpio == 1 && rail.refs == 1);
    /* pwrseq retains its enable count when this callback returns an error. */
    rail.disable_error = -5;
    assert(pwrseq_qcom_wcn_bt_disable(&dev) == -5);
    assert(gpio == 1 && rail.refs == 1);
    rail.disable_error = 0;
    assert(pwrseq_qcom_wcn_bt_disable(&dev) == 0);
    assert(gpio == 0 && rail.refs == 0);
    /* Repeated off/on calls and core rollback re-enable remain balanced. */
    for (int i = 0; i < 10; i++) {
        assert(pwrseq_qcom_wcn_bt_enable(&dev) == 0);
        assert(gpio == 1 && rail.refs == 1);
        assert(pwrseq_qcom_wcn_bt_disable(&dev) == 0);
        assert(gpio == 0 && rail.refs == 0);
    }
    puts("BT ASD callback sequencing and failure recovery passed");
}
"""
with tempfile.TemporaryDirectory(prefix="qca6390-asd-check-") as tmp:
    c = Path(tmp) / "check.c"
    binary = Path(tmp) / "check"
    c.write_text(preamble + callbacks + tests)
    subprocess.run([os.environ.get("CC", "cc"), "-std=c11", "-Wall", "-Wextra", "-Werror", str(c), "-o", str(binary)], check=True)
    subprocess.run([str(binary)], check=True)
