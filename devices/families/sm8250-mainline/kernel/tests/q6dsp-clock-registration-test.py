#!/usr/bin/env python3

import argparse
import os
import resource
import subprocess
import tempfile
from pathlib import Path


MOCKS = r'''
#include <assert.h>
#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define GFP_KERNEL 0
#define EXPORT_SYMBOL_GPL(x)
#define LPASS_CLK_ATTRIBUTE_COUPLE_DIVISOR 3
#define container_of(p, t, m) ((t *)((char *)(p) - offsetof(t, m)))
#define ERR_PTR(n) ((void *)(intptr_t)(n))
#define dev_err(...) ((void)0)
struct device { void *driver_data; const void *match_data; };
struct platform_device { struct device dev; };
struct clk_hw;
struct clk_rate_request { unsigned long rate; };
struct clk_ops {
	int (*prepare)(struct clk_hw *);
	void (*unprepare)(struct clk_hw *);
	int (*set_rate)(struct clk_hw *, unsigned long, unsigned long);
	int (*determine_rate)(struct clk_hw *, struct clk_rate_request *);
	unsigned long (*recalc_rate)(struct clk_hw *, unsigned long);
};
struct clk_init_data { const char *name; const struct clk_ops *ops; };
struct clk_hw { const struct clk_init_data *init; };
struct of_phandle_args { unsigned int args[2]; };
static int prepare_orphans;
static int preparations;
static int providers;
static void *devm_kzalloc(struct device *dev, size_t size, int flags)
{
	return calloc(1, size);
}
static void *dev_get_drvdata(struct device *dev) { return dev->driver_data; }
static void dev_set_drvdata(struct device *dev, void *data)
{
	dev->driver_data = data;
}
static const void *of_device_get_match_data(struct device *dev)
{
	return dev->match_data;
}
static const char *clk_hw_get_name(struct clk_hw *hw) { return hw->init->name; }
/* Clock registration may prepare a previously orphaned consumer immediately. */
static int devm_clk_hw_register(struct device *dev, struct clk_hw *hw)
{
	return prepare_orphans ? hw->init->ops->prepare(hw) : 0;
}
static int devm_of_clk_add_hw_provider(
	struct device *dev,
	struct clk_hw *(*get)(struct of_phandle_args *, void *),
	void *data)
{
	struct of_phandle_args args = { .args = { 0, 0 } };

	assert((intptr_t)get(&args, data) > 0);
	providers++;
	return 0;
}
'''

FIXTURE = r'''
static int set_clock(struct device *dev, int id, int attr, int parent,
		     unsigned int rate)
{
	assert(dev->driver_data);
	assert(id == 10);
	assert(rate == 48000);
	preparations++;
	return 0;
}
static int vote_clock(struct device *dev, uint32_t id, const char *name,
		      uint32_t *handle)
{
	assert(dev->driver_data);
	assert(id == 11);
	assert(strcmp(name, "vote") == 0);
	*handle = 42;
	preparations++;
	return 0;
}
static int unvote_clock(struct device *dev, uint32_t id, uint32_t handle)
{
	return 0;
}
int main(int argc, char **argv)
{
	const struct q6dsp_clk_init clocks[] = {
		{ .clk_id = 0, .q6dsp_clk_id = 10, .name = "rate", .rate = 48000 },
		{ .clk_id = 1, .q6dsp_clk_id = 11, .name = "vote", .rate = 0 },
	};
	const struct q6dsp_clk_desc desc = {
		.clks = clocks,
		.num_clks = 2,
		.lpass_set_clk = set_clock,
		.lpass_vote_clk = vote_clock,
		.lpass_unvote_clk = unvote_clock,
	};
	struct platform_device pdev = { .dev = { .match_data = &desc } };

	prepare_orphans = argc > 1 && strcmp(argv[1], "orphan") == 0;
	assert(q6dsp_clock_dev_probe(&pdev) == 0);
	assert(providers == 1);
	assert(preparations == (prepare_orphans ? 2 : 0));
	return 0;
}
'''


def no_core_dump():
	resource.setrlimit(resource.RLIMIT_CORE, (0, 0))


def main():
	parser = argparse.ArgumentParser()
	parser.add_argument("--source", required=True, type=Path)
	parser.add_argument("--work-dir", type=Path)
	args = parser.parse_args()

	driver = args.source / "sound/soc/qcom/qdsp6/q6dsp-lpass-clocks.c"
	header = args.source / "sound/soc/qcom/qdsp6/q6dsp-lpass-clocks.h"
	driver_text = "\n".join(
		line for line in driver.read_text().splitlines()
		if not line.startswith("#include")
	)

	with tempfile.TemporaryDirectory(dir=args.work_dir) as tmp:
		work = Path(tmp)
		test_c = work / "q6dsp-clock-registration.c"
		test_bin = work / "q6dsp-clock-registration"
		test_c.write_text(MOCKS + "\n" + header.read_text() + "\n" + driver_text + "\n" + FIXTURE)
		subprocess.run(
			[
				os.environ.get("CC", "cc"),
				"-std=c11", "-Wall", "-Wextra", "-Werror",
				"-Wno-unused-parameter", "-Wno-sign-compare",
				str(test_c), "-o", str(test_bin),
			],
			check=True,
		)

		for case in ("deferred", "orphan"):
			result = subprocess.run(
				[str(test_bin), case],
				capture_output=True,
				text=True,
				preexec_fn=no_core_dump,
			)
			if result.returncode:
				raise AssertionError(
					f"{case} clock registration failed with {result.returncode}: "
					f"{result.stderr.strip()}"
				)

	print("PASS: Q6DSP clocks publish their owner before synchronous prepare")


if __name__ == "__main__":
	main()
