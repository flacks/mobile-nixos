#!/usr/bin/env bash
set -euo pipefail

kernel_dir=${1:-$(CDPATH='' cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)}
patch="$kernel_dir/patches/0015-soc-qcom-add-instantnoodle-sdx55-lifecycle.patch"
config="$kernel_dir/config.aarch64"
default_nix="$kernel_dir/default.nix"

python3 - "$patch" "$config" "$default_nix" <<'PY'
from pathlib import Path
import re
import sys

patch_path, config_path, default_path = map(Path, sys.argv[1:])
patch = patch_path.read_text()
config = config_path.read_text()
default = default_path.read_text()


def fail(message: str) -> None:
    raise SystemExit(f"FAIL: {message}")


def added(path: str) -> str:
    marker = f"diff --git a/{path} b/{path}\n"
    if marker not in patch:
        fail(f"patch does not modify {path}")
    section = patch.split(marker, 1)[1]
    if "\ndiff --git " in section:
        section = section.split("\ndiff --git ", 1)[0]
    return "\n".join(
        line[1:]
        for line in section.splitlines()
        if line.startswith("+") and not line.startswith("+++")
    ) + "\n"


def strip_c_comments(text: str) -> str:
    text = re.sub(
        r"/\*.*?\*/",
        lambda match: "\n" * match.group(0).count("\n"),
        text,
        flags=re.DOTALL,
    )
    return re.sub(r"//[^\n]*", "", text)


def require_gpio_mapping(text: str, label: str) -> None:
    properties = (
        "mdm2ap-errfatal-gpios",
        "mdm2ap-status-gpios",
        "ap2mdm-errfatal-gpios",
        "ap2mdm-status-gpios",
    )
    expected = {
        "mdm2ap-errfatal-gpios": (1, "GPIO_ACTIVE_HIGH"),
        "mdm2ap-status-gpios": (3, "GPIO_ACTIVE_HIGH"),
        "ap2mdm-errfatal-gpios": (57, "GPIO_ACTIVE_HIGH"),
        "ap2mdm-status-gpios": (56, "GPIO_ACTIVE_HIGH"),
    }
    pattern = re.compile(
        rf"^[ \t]*({'|'.join(properties)})\s*=\s*"
        r"<&tlmm\s+([0-9]+)\s+(GPIO_ACTIVE_HIGH|GPIO_ACTIVE_LOW)\s*>\s*;[ \t]*$",
        re.MULTILINE,
    )
    matches = pattern.findall(strip_c_comments(text))
    if len(matches) != len(expected):
        fail(f"{label} must contain exactly one effective assignment for each lifecycle GPIO")
    actual = {}
    for prop, pin, polarity in matches:
        if prop in actual:
            fail(f"{label} contains duplicate lifecycle GPIO assignment: {prop}")
        actual[prop] = (int(pin), polarity)
    if actual != expected:
        fail(f"{label} lifecycle mapping differs from stock: {actual!r}")


if "./patches/0015-soc-qcom-add-instantnoodle-sdx55-lifecycle.patch" not in default:
    fail("lifecycle patch is not enabled")

c = added("drivers/soc/qcom/instantnoodle-sdx55-lifecycle.c")
dts = added("arch/arm64/boot/dts/qcom/sm8250-oneplus-instantnoodle.dts")

for forbidden in (
    "IRQF_TRIGGER_",
    "request_threaded_irq",
    "gpiod_to_irq",
    "<linux/interrupt.h>",
):
    if forbidden in c:
        fail(f"unbounded GPIO interrupt path remains: {forbidden}")

for forbidden in (
    "bias-disable", "bias-pull", "drive-strength", "pinctrl-", "interrupt"
):
    if forbidden in dts:
        fail(f"DTS imposes unproven electrical configuration: {forbidden}")

require_gpio_mapping(dts, "DTS")

if "CONFIG_QCOM_INSTANTNOODLE_SDX55_LIFECYCLE=y" not in config:
    fail("dedicated lifecycle Kconfig symbol is not built in")

kconfig = added("drivers/soc/qcom/Kconfig")
makefile = added("drivers/soc/qcom/Makefile")
binding = added(
    "Documentation/devicetree/bindings/soc/qcom/oneplus,instantnoodle-sdx55-lifecycle.yaml"
)

for required in (
    "#define SDX55_POLL_INTERVAL_MS 100",
    "#define SDX55_POLL_SAMPLES 1200",
    "struct delayed_work poll_work;",
    "unsigned int samples_left;",
    "sdx55->samples_left = SDX55_POLL_SAMPLES;",
    "if (--sdx55->samples_left)",
    "msecs_to_jiffies(SDX55_POLL_INTERVAL_MS)",
    "cancel_delayed_work_sync(&sdx55->poll_work);",
    "devm_add_action_or_reset",
):
    if required not in c:
        fail(f"bounded polling contract lacks: {required}")
if c.count("schedule_delayed_work(&sdx55->poll_work") != 2:
    fail("polling must have exactly one initial schedule and one bounded reschedule")

positions = {}
for name, token in {
    "get_status_in": 'devm_gpiod_get(dev, "mdm2ap-status", GPIOD_IN)',
    "get_errfatal_in": 'devm_gpiod_get(dev, "mdm2ap-errfatal", GPIOD_IN)',
    "get_status_out": 'devm_gpiod_get(dev, "ap2mdm-status", GPIOD_ASIS)',
    "errfatal_low": 'devm_gpiod_get(dev, "ap2mdm-errfatal", GPIOD_OUT_LOW)',
    "cleanup": "devm_add_action_or_reset",
    "status_high": "gpiod_direction_output(sdx55->ap2mdm_status, 1)",
    "samples_init": "sdx55->samples_left = SDX55_POLL_SAMPLES",
    "schedule": "schedule_delayed_work(&sdx55->poll_work, 0)",
}.items():
    positions[name] = c.find(token)
    if positions[name] < 0:
        fail(f"driver lacks ordered lifecycle step: {name}")

if not (
    positions["errfatal_low"]
    < min(positions[name] for name in (
        "get_status_in", "get_errfatal_in", "get_status_out"
    ))
    <= max(positions[name] for name in (
        "get_status_in", "get_errfatal_in", "get_status_out"
    ))
    < positions["cleanup"]
    < positions["status_high"]
    < positions["samples_init"]
    < positions["schedule"]
):
    fail("GPIO acquisition, cleanup, low-before-high assertion, sample initialization, and polling order is unsafe")

if "obj-$(CONFIG_QCOM_INSTANTNOODLE_SDX55_LIFECYCLE)" not in makefile:
    fail("Makefile still uses broad ARCH_QCOM selection")
for required in (
    "config QCOM_INSTANTNOODLE_SDX55_LIFECYCLE",
    "depends on ARCH_QCOM && OF && GPIOLIB",
):
    if required not in kconfig:
        fail(f"dedicated Kconfig contract lacks: {required}")

for required in (
    'const: oneplus,instantnoodle-sdx55-lifecycle',
    "mdm2ap-errfatal-gpios:",
    "mdm2ap-status-gpios:",
    "ap2mdm-status-gpios:",
    "ap2mdm-errfatal-gpios:",
    "additionalProperties: false",
):
    if required not in binding:
        fail(f"binding lacks: {required}")
require_gpio_mapping(binding, "binding example")

for forbidden in (
    "reset_control",
    "device_reset",
    "kernel_restart",
    'devm_gpiod_get(dev, "reset"',
    "ramdump",
    "efs",
    "firmware",
    "sahara",
):
    operational = "\n".join(
        line for line in c.lower().splitlines() if not line.lstrip().startswith("/*")
    )
    if forbidden in operational:
        fail(f"driver adds prohibited modem operation: {forbidden}")

print("PASS: SDX55 lifecycle GPIO candidate uses finite polling and explicit integration")
PY
