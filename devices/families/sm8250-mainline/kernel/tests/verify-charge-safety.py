#!/usr/bin/env python3
"""Compile the actual charger logic against injected I/O and lifecycle cases."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shlex
import subprocess
import tempfile


FUNCTIONS = """
smb_taper_invalidate_prime smb_taper_reset_source
smb_sleep_alarm smb_sleep_defer_locked smb_sleep_defer smb_sleep_defer_notification smb_cleanup_sleep
smb_charge_control_decide smb_charge_control_next_inhibited
smb_get_charging_enabled smb_set_charging_enabled smb_safety_update_bits
smb_safety_watchdog_check smb_safety_watchdog_feed smb_safety_afp_set
smb_safety_cutoff smb_safety_stop smb_hold_current_limit smb_hold_balance_pause smb_hold_cutoff smb_hold_pause_input
smb5_current_limit_options smb5_verify_current_limit_locked
smb5_set_current_limit_locked smb5_set_current_limit smb_set_current_limit
smb_source_round_limit smb_source_is_pd smb_usb_current_limit smb_source_default_limit
smb_source_get_limit smb_source_apply_limit smb_sleep_apply_source_event smb_safety_watchdog_init
smb_safety_check smb_charge_control_capacity smb_charge_control_apply_policy smb_hold_balance_sample
smb_taper_read_voltage smb_taper_observe smb_taper_cap smb_higher_rate_select smb_higher_rate_prepare
smb_taper_final_admit smb_taper_deadline
smb_usb_hold_check smb_active_fcc_repair smb_active_fcc_prepare smb_charge_control_apply_locked smb_charge_control_apply
smb_force_suspend smb_resume smb_sleep_source_wakes smb_sleep_independent_source
smb_sleep_prepare smb_sleep_complete smb_suspend smb_freeze smb_shutdown
smb_restore_charge_state smb_handle_usb_plugin smb_external_power_changed
smb_set_property smb_handle_wdog_bark smb_charge_control_poll_delay
smb_charge_control_work smb_charge_control_notifier
smb_batt_info_has_prop smb_power_supply_init smb_apply_boot_input_request
""".split()
DRIVER = "drivers/power/supply/qcom_smbx.c"
HERE = Path(__file__).resolve().parent


def sha(data):
    return hashlib.sha256(data).hexdigest()


def patched_source(kernel_source, root):
    """Apply every driver delta in package order, without fuzz."""
    driver = root / DRIVER
    driver.parent.mkdir(parents=True)
    driver.write_bytes((kernel_source / DRIVER).read_bytes())
    package = HERE.parent
    names = re.findall(r"\./(patches/[^\s]+\.patch)", (package / "default.nix").read_text())
    if not names or len(names) != len(set(names)):
        raise ValueError("Missing or duplicate kernel patch entries")
    manifest = []
    for name in names:
        data = (package / name).read_bytes()
        blocks = re.split(r"(?m)(?=^diff --git )", data.decode())
        delta = "".join(
            block for block in blocks
            if block.startswith(f"diff --git a/{DRIVER} b/{DRIVER}\n")
        )
        if not delta:
            continue
        subprocess.run(
            ["patch", "--batch", "--forward", "--fuzz=0", "-p1"],
            input=delta, text=True, cwd=root, check=True, capture_output=True,
        )
        manifest.append({"path": name, "sha256": sha(data)})
    if not manifest:
        raise ValueError("No charger patches were applied")
    return driver.read_text(), manifest


def harness(source):
    types = re.search(
        r"enum smb_hold_action \{.*?\nstruct smb_hold_balance \{.*?\n\};",
        source, re.S,
    )
    if not types:
        raise ValueError("Missing charge balance types")
    prelude = (HERE / "qcom-smbx-charge-control-mocks.h").read_text()
    if prelude.count("/* @hold_balance_types@ */") != 1:
        raise ValueError("Missing fixture type insertion point")
    prelude = prelude.replace("/* @hold_balance_types@ */", types.group())
    status = re.search(r"(?ms)^enum smb5_charger_status \{.*?^\};", source)
    if not status:
        raise ValueError("Missing actual SMB5 status enum")
    prelude += "\n" + status.group() + "\n"
    actual = []
    for name in FUNCTIONS:
        matches = re.findall(
            r"(?ms)^static [^{;]*\b" + name + r"\([^;]*?\n\{.*?^\}", source,
        )
        if len(matches) != 1:
            raise ValueError(f"Expected one actual function: {name}")
        actual.append(matches[0])
    defines = "\n".join(
        line for line in source.splitlines()
        if line.startswith("#define ") and not line.endswith("\\")
    )
    cases = (HERE / "qcom-smbx-charge-control-cases.c").read_text()
    extra_cases = (HERE / "qcom-smbx-sleep-cases.c").read_text()
    assert cases.count("int main(void)") == 1
    higher_cases = (HERE / "qcom-smbx-higher-current-cases.c").read_text()
    taper_cases = (HERE / "qcom-smbx-taper-cases.c").read_text()
    cases = cases.replace("int main(void)", extra_cases + "\n" + higher_cases + "\n" + taper_cases + "\nint main(void)")
    cases = cases.replace("  higher_rate_cases();", "  higher_rate_cases();\n  taper_initial_cases();\n  taper_priming_cases();\n  taper_latch_cases();\n  taper_termination_cases();\n  taper_final_cases();\n  taper_interruption_cases();\n  taper_config_cases();")
    cases = cases.replace("  taper_config_cases();", "  taper_config_cases();\n  taper_acquisition_window_cases();\n  taper_review_cases();")
    cases = cases.replace("  boottime_deadline_cases();", "  boottime_deadline_cases();\n  sleep_monitor_cases();")
    # Run the actual configuration portion of probe against inherited charging.
    # Later registration/IIO setup is outside this fixture; the boundary must
    # include every property rejection before the first IIO lookup.
    probe = source[source.index("static int smb_probe("):]
    start = probe.index("\tchip->gen = match_data->gen;")
    end = probe.index("\tchip->usb_in_v_chan = devm_iio_channel_get(")
    probe_config = ("\nstatic int actual_probe_config(struct smb_chip *chip, "
                    "const struct smb_match_data *match_data)\n{\nint rc;\n" +
                    probe[start:end] + "return 0;\n}\n")
    probe_cases = (HERE / "qcom-smbx-probe-cases.c").read_text()
    return (prelude + defines + "\n" + "\n".join(actual) + probe_config +
            probe_cases + cases)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    source = parser.add_mutually_exclusive_group(required=True)
    source.add_argument("--kernel-source", type=Path, help="Pristine pinned kernel source")
    source.add_argument("--source", type=Path, help="Already patched qcom_smbx.c")
    parser.add_argument("--scratch-dir", type=Path, default=os.environ.get("TMPDIR", "/dev/shm"))
    parser.add_argument("--report", type=Path, help="Optional JSON result path")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="qcom-smbx-safety-", dir=args.scratch_dir) as work:
        root = Path(work)
        if args.kernel_source:
            code, patches = patched_source(args.kernel_source.resolve(), root)
        else:
            code, patches = args.source.read_text(), []
        generated = harness(code)
        (root / "test.c").write_text(generated)
        command = shlex.split(os.environ.get("CC", "cc")) + [
            "-std=gnu11", "-Wall", "-Wextra", "-Werror", "-Wno-sign-compare",
            "-O2", "-fsanitize=undefined", str(root / "test.c"), "-o", str(root / "test"),
        ]
        subprocess.run(command, check=True)
        result = subprocess.run([str(root / "test")], text=True, capture_output=True)
    print(result.stdout, end="")
    print(result.stderr, end="")
    if args.report:
        args.report.write_text(json.dumps({
            "passed": result.returncode == 0,
            "exit_code": result.returncode,
            "source_sha256": sha(code.encode()),
            "harness_sha256": sha(generated.encode()),
            "patches": patches,
            "output": result.stdout,
            "stderr": result.stderr,
            "scope": "Host C with injected I/O; no physical qualification or kernel concurrency proof.",
        }, indent=2) + "\n")
    return result.returncode


if __name__ == "__main__":
    raise SystemExit(main())
