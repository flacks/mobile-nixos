#!/usr/bin/env python3
"""Sample the OnePlus 8 charger and both gauges at 2 Hz, with no control writes.

Run as root on a boot with regmap debugfs. Output is JSON lines on stdout.
A sample count bounds the observation. No sleep inhibitor is acquired.
"""

import argparse
import json
import os
from pathlib import Path
import re
import time


SUPPLIES = Path("/sys/class/power_supply")
IIO = Path("/sys/bus/iio/devices")
GAUGE = SUPPLIES / "bq27411-0"
CHARGER = SUPPLIES / "pm8150b-charger"
REGMAP = Path("/sys/kernel/debug/regmap/0-02")


def verify_device():
    if b"oneplus,instantnoodle" not in Path("/proc/device-tree/compatible").read_bytes().split(b"\0"):
        raise ValueError("expected OnePlus 8")
    for supply, driver in ((GAUGE, "bq27xxx-battery"), (CHARGER, "qcom-smbx-charger")):
        if (supply / "device/driver").resolve(strict=True).name != driver:
            raise ValueError(f"unexpected driver for {supply.name}")
    device = (CHARGER / "device").resolve(strict=True)
    if device.parent.name != REGMAP.name or not device.name.endswith(":charger@1000"):
        raise ValueError("unexpected PMIC or charger base")
    ranges = REGMAP / "range"
    if not ranges.exists():
        ranges = REGMAP / "ranges"
    if (REGMAP / "name").read_text().strip() != "pmic-spmi" or ranges.read_text().strip() != "0-ffff":
        raise ValueError("unexpected register layout")


def register(fd, address):
    # Read one row only. Refuse shifted offsets or inaccessible bytes.
    row = os.pread(fd, 9, 9 * address)
    if not re.fullmatch(f"{address:04x}: [0-9a-fA-F]{{2}}\n".encode(), row):
        raise ValueError(f"invalid register row at {address:04x}")
    return int(row[6:8], 16)


def fuel_gauge(raw, copy):
    # PM8150B BATT_INFO VBATT / IBATT. Compare the shadow before decoding.
    if raw != copy:
        return None
    voltage = int.from_bytes(raw[:2], "little")
    current = int.from_bytes(raw[2:], "little", signed=True)
    return {"voltage_uv": voltage * 122070 // 1000,
            "current_ua": int(current * 488281 / 1000)}


def properties(supply, fields):
    return {key: (supply / key).read_text().strip() for key in fields}


def source_contract():
    try:
        port, = SUPPLIES.glob("tcpm-source-psy-*")
        return properties(port, ("online", "usb_type", "voltage_now", "current_max"))
    except (OSError, ValueError):
        # Unavailable or ambiguous source. Never substitute the charger's limit.
        return None


def charging_skin():
    try:
        sensor, = IIO.glob("iio:device*/in_temp_charging_skin_therm_input")
        return int(sensor.read_text())
    except (OSError, ValueError):
        return None


def sample(fd, *, input_context=False):
    start = time.clock_gettime_ns(time.CLOCK_BOOTTIME)
    if input_context:
        before = source_contract()
    status_before = register(fd, 0x1006)
    battery = properties(GAUGE, ("capacity", "status", "voltage_now", "current_now", "temp",
                                 "charge_now", "charge_control_start_threshold",
                                 "charge_control_end_threshold"))
    raw = bytes(register(fd, addr) for addr in range(0x41a0, 0x41a4))
    copy = bytes(register(fd, addr) for addr in range(0x41a6, 0x41aa))
    charger = properties(CHARGER, ("online", "status", "voltage_now", "current_now",
                                   "input_current_limit", "health"))
    if input_context:
        skin = charging_skin()
    pmic = {f"{addr:04x}": register(fd, addr)
            for addr in (0x1007, 0x1061, 0x1070, 0x1340, 0x1042, 0x1006)}
    context = {}
    if input_context:
        after = source_contract()
        context["input_context"] = {
            "charging_skin_mc": skin,
            "source": before if before == after else None,
            "source_changed": None if before is None and after is None else before != after,
        }
    return {
        "boottime_ns": start,
        "duration_ns": time.clock_gettime_ns(time.CLOCK_BOOTTIME) - start,
        "battery": battery, "charger": charger, "pmic": pmic,
        "status_before": status_before, "state_changed": status_before != pmic["1006"],
        "fg_raw": raw.hex(), "fg_shadow": copy.hex(), "fg": fuel_gauge(raw, copy),
        **context,
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--samples", type=int, default=1, help="1 to 3600 samples at 2 Hz")
    parser.add_argument("--input-context", action="store_true",
                        help="also sample the charging skin sensor and USB source contract")
    args = parser.parse_args()
    if not 1 <= args.samples <= 3600:
        parser.error("--samples must be between 1 and 3600")
    verify_device()
    with (REGMAP / "registers").open("rb", buffering=0) as stream:
        fd = stream.fileno()
        config = {f"{addr:04x}": register(fd, addr)
                  for addr in (0x1051, 0x1067, 0x1068, 0x1069, 0x106a, 0x106b, 0x106c, 0x10c0)}
        print(json.dumps({"event": "start", "configuration": config}), flush=True)
        for i in range(args.samples):
            start = time.monotonic()
            print(json.dumps(sample(fd, input_context=args.input_context)), flush=True)
            if i + 1 < args.samples:
                time.sleep(max(0, start + 0.5 - time.monotonic()))
        print(json.dumps({"event": "complete", "samples": args.samples}), flush=True)


if __name__ == "__main__":
    main()
