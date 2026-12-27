#!/usr/bin/env python3
"""Sample the OnePlus 8 charger and both gauges at 2 Hz, with no control writes.

Run as root on a boot with regmap debugfs. Output is JSON lines on stdout.
A sample count bounds the observation. No sleep inhibitor is acquired.
Use --samples 1200 --post-termination 60 to capture up to ten minutes,
ending about 30 seconds after the first observed SMB5 termination.
The completion record counts actual samples. A missed transition cannot
be inferred from a later disabled state. Exclude state_changed and
enable_changed rows from steady-state averages.
"""

import argparse
import errno
import json
import os
from pathlib import Path
import re
import time


SUPPLIES = Path("/sys/class/power_supply")
TYPEC = Path("/sys/class/typec")
UDC = Path("/sys/class/udc")
IIO = Path("/sys/bus/iio/devices")
GAUGE = SUPPLIES / "bq27411-0"
CHARGER = SUPPLIES / "pm8150b-charger"
REGMAP = Path("/sys/kernel/debug/regmap/0-02")
MAX_SAMPLES = 12000  # About 100 minutes at 2 Hz, including any termination tail.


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
    values = {}
    for key in fields:
        path = supply / key
        try:
            values[key] = path.read_text().strip()
        except TimeoutError:
            # A single ADC5 conversion can miss its end-of-conversion flag.
            # Keep both attempts inside the same timed sample and report it.
            if supply != CHARGER or key not in ("voltage_now", "current_now"):
                raise
            values[key] = path.read_text().strip()
            values.setdefault("adc_retries", []).append(key)
    return values


def source_contract():
    try:
        port, = SUPPLIES.glob("tcpm-source-psy-*")
        return properties(port, ("online", "usb_type", "voltage_min", "voltage_max",
                                 "voltage_now", "current_max"))
    except (OSError, ValueError):
        # Unavailable or ambiguous source. Never substitute the charger's limit.
        return None


def port_context():
    """A Type-C class or charger result cannot identify a brick or cable."""
    partner = TYPEC / "port0-partner"
    try:
        info = properties(TYPEC / "port0", ("orientation", "power_role", "power_operation_mode"))
        info.update(properties(partner, ("supports_usb_power_delivery",)))
    except OSError:
        return None
    # Record only whether the partner reports vendor and product IDs. No
    # identity words, serial numbers or other identifying values in traces.
    try:
        ident = properties(partner / "identity", ("id_header", "product"))
        header, product = int(ident["id_header"], 16), int(ident["product"], 16)
        if not (0 <= header <= 0xffffffff and 0 <= product <= 0xffffffff):
            raise ValueError("invalid identity field")
        info["identity_available"] = bool((header & 0xffff) and (product >> 16))
    except (ValueError, OSError):
        info["identity_available"] = None
    return info


def gadget_context():
    """Match the board's optional SDP allowance to its actual USB controller."""
    provider = SUPPLIES / "a600000.usb-usb-current"
    controller = UDC / "a600000.usb"
    try:
        ref = (CHARGER / "device/of_node/qcom,usb-current-provider").read_bytes()
        if (len(ref) != 4 or not any(ref) or ref != (provider / "of_node/phandle").read_bytes()
                or not (controller / "device").samefile(provider / "device")):
            return None
        allowance = int((provider / "current_max").read_text())
        if not 0 <= allowance <= 900000:
            return None
        return dict(current_max_ua=allowance, **properties(controller, ("state", "current_speed")))
    except (OSError, ValueError):
        return None


def detection(fd):
    # SMB5 USBIN plugin, APSD status and result. The charger exports DCP
    # for three distinct bits, and Unknown while its own input is paused.
    return dict(port=port_context(), gadget=gadget_context(),
                plugged=bool(register(fd, 0x1310) & 0x10),
                input_suspended=bool(register(fd, 0x1340) & 1),
                limit_ua=register(fd, 0x1370) * 50000,  # PM8150B ICL step
                status=register(fd, 0x1307), result=register(fd, 0x1308))


def charging_skin():
    try:
        sensor, = IIO.glob("iio:device*/in_temp_charging_skin_therm_input")
        return int(sensor.read_text())
    except (OSError, ValueError):
        return None


def gauge_snapshot():
    """Optional BQ27411 diagnostic. Preserve a missed sample at a SOC change."""
    try:
        raw = (GAUGE / "bq27411_capacities").read_text()
    except OSError as exc:
        if exc.errno == errno.EAGAIN:
            return None
        raise
    soc, nominal, remaining, full = map(int, raw.split())
    if not (0 <= soc <= 100 and 0 <= nominal <= 65535000
            and 0 <= remaining <= 65535000 and 0 < full <= 65535000):
        raise ValueError("invalid BQ27411 capacity snapshot")
    return dict(soc=soc, nominal_uah=nominal, remaining_uah=remaining, full_uah=full)


def sample(fd, *, input_context=False, snapshot=False):
    start = time.clock_gettime_ns(time.CLOCK_BOOTTIME)
    if input_context:
        before = source_contract()
        initial = detection(fd)
    enable_before = register(fd, 0x1042)
    status_before = register(fd, 0x1006)
    battery = properties(GAUGE, ("capacity", "status", "voltage_now", "current_now", "temp",
                                 "capacity_level", "charge_now", "charge_full",
                                 "charge_control_start_threshold",
                                 "charge_control_end_threshold"))
    context = {}
    if snapshot:
        context["gauge_snapshot"] = gauge_snapshot()
    raw = bytes(register(fd, addr) for addr in range(0x41a0, 0x41a4))
    copy = bytes(register(fd, addr) for addr in range(0x41a6, 0x41aa))
    charger = properties(CHARGER, ("online", "status", "voltage_now", "current_now",
                                   "input_current_limit", "health"))
    if input_context:
        skin = charging_skin()
    pmic = {f"{addr:04x}": register(fd, addr)
            for addr in (0x1007, 0x1061, 0x1070, 0x1340, 0x1042, 0x1006)}
    if input_context:
        final = detection(fd)
        after = source_contract()
        context["input_context"] = {
            "charging_skin_mc": skin,
            "detection_before": initial,
            "detection_after": final,
            "detection_changed": initial != final,
            "source": before if before == after else None,
            "source_changed": None if before is None and after is None else before != after,
        }
    return {
        "boottime_ns": start,
        "duration_ns": time.clock_gettime_ns(time.CLOCK_BOOTTIME) - start,
        "battery": battery, "charger": charger, "pmic": pmic,
        "status_before": status_before, "state_changed": status_before != pmic["1006"],
        "enable_before": enable_before, "enable_changed": bool((enable_before ^ pmic["1042"]) & 1),
        "fg_raw": raw.hex(), "fg_shadow": copy.hex(), "fg": fuel_gauge(raw, copy),
        **context,
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--samples", type=int, default=1, help=f"1 to {MAX_SAMPLES} samples at 2 Hz")
    parser.add_argument("--input-context", action="store_true",
                        help="also sample charging skin, USB contract, Type-C role and raw charger detection")
    parser.add_argument("--gauge-snapshot", action="store_true",
                        help="compare fresh BQ27411 capacity readings on a diagnostic kernel")
    parser.add_argument("--post-termination", type=int, metavar="N",
                        help="stop 0 to 3600 samples after SMB5 reports termination, within --samples")
    args = parser.parse_args()
    if args.post_termination is not None and not 0 <= args.post_termination <= 3600:
        parser.error("--post-termination must be between 0 and 3600")
    if not 1 <= args.samples <= MAX_SAMPLES:
        parser.error(f"--samples must be between 1 and {MAX_SAMPLES}")
    verify_device()
    with (REGMAP / "registers").open("rb", buffering=0) as stream:
        fd = stream.fileno()
        config = {f"{addr:04x}": register(fd, addr)
                  for addr in (0x1051, 0x1063, 0x1067, 0x1068, 0x1069, 0x106a, 0x106b, 0x106c, 0x10c0)}
        print(json.dumps({"event": "start", "configuration": config}), flush=True)
        limit = args.samples
        for i in range(limit):
            start = time.monotonic()
            row = sample(fd, input_context=args.input_context, snapshot=args.gauge_snapshot)
            print(json.dumps(row), flush=True)
            # Either edge can catch termination. Preserve transition rows for review.
            if args.post_termination is not None and any(
                    (s & 7) == 5 for s in (row["status_before"], row["pmic"]["1006"])):
                limit = min(limit, i + 1 + args.post_termination)
            if i + 1 == limit:
                break
            time.sleep(max(0, start + 0.5 - time.monotonic()))
        print(json.dumps({"event": "complete", "samples": limit}), flush=True)


if __name__ == "__main__":
    main()
