"""Compare PM8150B and BQ27411 voltages in one ordinary PD finish trial.

Read an observe-pm8150b-charge.py --input-context capture from stdin.
Keep each run separate. This tool only reads captured samples.
"""

import json
import runpy
import sys
from collections import defaultdict
from itertools import pairwise
from pathlib import Path
from statistics import median

TOOLS = Path(__file__).resolve().parents[3] / "tools"
review = runpy.run_path(str(TOOLS / "report-pm8150b-charge.py"))
decode = runpy.run_path(str(TOOLS / "observe-pm8150b-charge.py"))["fuel_gauge"]


def setting(row):
    """Return the stable programmed battery limit in mA, before filtering current."""
    p, c = row["pmic"], row["charger"]
    context = row["input_context"]
    source = context["source"] or {}
    detect = context.get("detection_before")
    if (
        row["duration_ns"] > 250_000_000
        or row["status_before"] != p["1006"]
        or (row["enable_before"] ^ p["1042"]) & 1
        or row["enable_changed"]
        or row["state_changed"]
        or context["source_changed"]
        or context.get("detection_changed")
        or detect != context.get("detection_after")
    ):
        return None
    if detect is not None and (
        not detect["plugged"] or detect["input_suspended"] or detect["limit_ua"] != 1_500_000
    ):
        return None
    if (
        source.get("online") != "1"
        or source["current_max"] != "3000000"
        or source["voltage_now"] != "5000000"
        or [v for v in source["usb_type"].split() if v.startswith("[")] not in (["[PD]"], ["[PD_PPS]"])
        or any(source.get(key, "5000000") != "5000000" for key in ("voltage_min", "voltage_max"))
        or c["online"] != "1"
        or c["health"] != "Good"
        or c["input_current_limit"] != "1500000"
        or p["1340"] & 1
    ):
        return None
    if not (p["1042"] & 1) or (p["1006"] & 7) not in (3, 4) or p["1070"] != 80 or p["1061"] not in (10, 20):
        return None
    return p["1061"] * 50


def external_voltage(row):
    value = int(row["battery"]["voltage_now"])
    if not 0 < value <= 5_000_000 or value % 1000:
        raise ValueError("invalid BQ27411 voltage")
    return value


def summarize(points):
    return {
        "samples": len(points),
        "median_net_ma": median(point[0] for point in points) / 1000,
        "median_gap_mv": median(point[2] for point in points) / 1000,
        "peak_pmic_mv": max(point[1] + point[2] for point in points) / 1000,
    }


def matched(groups):
    # Count each common reported millivolt once, even if a gauge value repeats.
    bins = {}
    for rate in (1000, 500):
        bins[rate] = defaultdict(list)
        for _, external, gap in groups.get(rate, []):
            bins[rate][external].append(gap)
    common = bins[1000].keys() & bins[500].keys()
    if not common:
        return None
    differences = [median(bins[1000][v]) - median(bins[500][v]) for v in common]
    return {
        "levels": len(common),
        "min_bq_mv": min(common) / 1000,
        "max_bq_mv": max(common) / 1000,
        "median_reduction_mv": median(differences) / 1000,
    }


def compare(lines, width_ma=30):
    segments = review["segments"](lines)
    if len(segments) != 1:
        raise ValueError("expected a single timing and policy segment")
    (rows,) = segments
    since = rows[0]["boottime_ns"]
    groups = defaultdict(list)
    unavailable = defaultdict(int)
    first = previous = None
    for index, row in enumerate(rows):
        rate = setting(row)
        now = row["boottime_ns"]
        if index and now - rows[index - 1]["boottime_ns"] > 550_000_000:
            raise ValueError("unexpected gap in 2 Hz capture")
        if rate != previous:
            since = now
        previous = rate
        if rate is None or now - since < 5_000_000_000:
            continue
        net = int(row["battery"]["current_now"])
        if abs(net - (rate - 30) * 1000) > width_ma * 1000:
            continue
        raw, shadow = bytes.fromhex(row["fg_raw"]), bytes.fromhex(row["fg_shadow"])
        if len(raw) != 4 or len(shadow) != 4 or decode(raw, shadow) != row["fg"]:
            raise ValueError("inconsistent PMIC gauge reading")
        external = external_voltage(row)
        # The observer records a null result when the hardware copies differ.
        # Omit only the pair. Keep this row in the timing and supply checks.
        if raw != shadow:
            unavailable[rate] += 1
            continue
        if first is None:
            first = index
        last = index
        groups[rate].append((net, external, row["fg"]["voltage_uv"] - external))
    if first is None:
        raise ValueError("no settled PD samples in the current bands")
    window = rows[first : last + 1]
    source = window[0]["input_context"]["source"]
    for row, following in pairwise(window):
        if following["pmic"]["1061"] > row["pmic"]["1061"]:
            raise ValueError("expected one downward battery current step")
        context = following["input_context"]
        if context["source_changed"] or context["source"] != source:
            raise ValueError("source changed within the comparison")
        if following["pmic"]["1070"] != 80 or following["pmic"]["1061"] not in (10, 20):
            raise ValueError("unexpected charger setting within the comparison")
    attachment = review["attachment"](window)
    # Older recorders may lack raw port data. Keep single-rate observations
    # but do not pair across an unverified interval.
    if attachment == "detached" or (len(groups) > 1 and attachment != "continuous"):
        raise ValueError("cannot match across a supply change or missing port data")
    return {
        "samples": len(rows),
        "limits": review["policy"](rows[0]),
        "attachment": attachment,
        "half_width_ma": width_ma,
        **({"unavailable_in_band": dict(unavailable)} if unavailable else {}),
        "battery_limit_ma": {rate: summarize(points) for rate, points in groups.items()},
        "matched": matched(groups),
    }


if __name__ == "__main__":
    try:
        print(json.dumps(compare(sys.stdin), indent=2))
    except (KeyError, TypeError, ValueError, AttributeError) as err:
        sys.exit(f"Invalid finish capture: {err}")
