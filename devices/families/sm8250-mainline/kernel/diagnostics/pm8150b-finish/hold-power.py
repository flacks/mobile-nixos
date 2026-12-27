"""Measure USB input and signed net battery power during a 75–80% PD hold."""

import argparse
import json
import runpy
import sys
from itertools import pairwise
from pathlib import Path

cycle = runpy.run_path(str(Path(__file__).with_name("cycle.py")))
review = cycle["review"]


def measure(lines, first, last):
    parts = review["segments"](lines)
    if len(parts) != 1 or review["policy"](parts[0][0]) != (75, 80):
        raise ValueError("expected one complete 75–80% recording")
    if not 1 <= first < last <= len(parts[0]):
        raise ValueError("select at least two samples by their 1-based indices")
    rows = parts[0][first - 1:last]
    cycle["check_capture"](rows)
    source = rows[0]["input_context"]["source"]
    modes = [s for s in source["usb_type"].split() if s.startswith("[")]
    if (source["current_max"] != "3000000"
            or any(source[key] != "5000000" for key in ("voltage_now", "voltage_min", "voltage_max"))
            or modes not in (["[PD]"], ["[PD_PPS]"])):
        raise ValueError("expected fixed 5 V, 3 A PD source")

    for row in rows:
        if (row["duration_ns"] > 250_000_000 or row["state_changed"] or row["enable_changed"]
                or row["input_context"]["detection_changed"] or not cycle["supplying"](row)
                or row["pmic"]["1061"] != 10):
            raise ValueError("expected an uninterrupted 900 mA USB hold")
        if int(row["charger"]["voltage_now"]) <= 0 or int(row["battery"]["voltage_now"]) <= 0:
            raise ValueError("missing measured voltage")

    span = rows[-1]["boottime_ns"] - rows[0]["boottime_ns"]
    if any(b["boottime_ns"] - a["boottime_ns"] > 550_000_000 for a, b in pairwise(rows)):
        raise ValueError("unexpected gap in 2 Hz capture")

    def mean_mw(channel):
        # Integrate paired products. Each reading uses the measured voltage
        # at that input, including its drop from the nominal supply voltage.
        def product(row):
            sample = row[channel]
            return int(sample["voltage_now"]) * int(sample["current_now"])

        total = sum((product(a) + product(b)) * (b["boottime_ns"] - a["boottime_ns"])
                    for a, b in pairwise(rows))
        return round(total / (2 * span * 1e9), 3)

    return dict(samples=len(rows), duration_s=review["seconds"](span),
                mean_usb_mw=mean_mw("charger"), mean_battery_mw=mean_mw("battery"),
                near_limit_samples=sum(int(r["charger"]["current_now"]) >= 880000 for r in rows),
                integrated_mAh=review["summarize"](rows)["integrated_mAh"])


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("first", type=int, help="first sample, numbered from 1")
    parser.add_argument("last", type=int, help="last sample, inclusive")
    args = parser.parse_args()
    try:
        print(json.dumps(measure(sys.stdin, args.first, args.last), indent=2))
    except (KeyError, TypeError, ValueError, AttributeError) as err:
        sys.exit(f"Invalid hold window: {err}")
