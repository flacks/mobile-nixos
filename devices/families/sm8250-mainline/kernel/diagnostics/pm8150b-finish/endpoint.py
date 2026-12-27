"""Inspect the first enabled hardware stop in a complete Maximum Charge trial."""

import json
import runpy
import sys
from itertools import groupby, pairwise
from pathlib import Path

voltage = runpy.run_path(str(Path(__file__).with_name("voltage.py")))
review = voltage["review"]
seconds = review["seconds"]


def terminated(row):
    # A control write can fall between the two status samples.
    return ((row["status_before"] & 7 == 5 and row["enable_before"] & 1)
            or (row["pmic"]["1006"] & 7 == 5 and row["pmic"]["1042"] & 1))


def gain(rows):
    """Integrate from the first settled reading at the earlier stop voltage."""
    since = previous = None
    for index, row in enumerate(rows[:-1]):
        rate = voltage["setting"](row)
        if rate != previous:
            since = row["boottime_ns"]
        previous = rate
        if (rate is None or row["boottime_ns"] - since < 5_000_000_000
                or int(row["battery"]["current_now"]) <= 0
                or voltage["external_voltage"](row) < 4_359_000):
            continue
        tail = rows[index:]
        interval = review["summarize"](tail)
        start, end = (r.get("gauge_snapshot") for r in (row, rows[-1]))
        return dict(duration_s=seconds(rows[-1]["boottime_ns"] - row["boottime_ns"]),
                    integrated_mAh=interval["integrated_mAh"],
                    remaining_mAh=((end["remaining_uah"] - start["remaining_uah"]) / 1000
                                   if start and end else None))
    return None


def analyze(lines):
    parts = review["segments"](lines)
    if len(parts) != 1 or review["policy"](parts[0][0]) != (0, 100):
        raise ValueError("expected one Maximum Charge interval")
    rows = parts[0]
    if any(b["boottime_ns"] - a["boottime_ns"] > 550_000_000 for a, b in pairwise(rows)):
        raise ValueError("unexpected gap in 2 Hz capture")
    stop = next((i for i, row in enumerate(rows) if terminated(row)), None)
    if stop is None:
        return None

    # The trace can start on a host data port. Ignore its readings before PD.
    first = next((i for i, row in enumerate(rows[:stop]) if voltage["setting"](row)), None)
    if first is None or review["attachment"](rows[first:]) != "continuous":
        raise ValueError("expected continuous wall power through the stop and tail")
    if any(r["pmic"]["1070"] != 80 for r in rows[first:]):
        raise ValueError("unexpected float setting")
    if any(r["pmic"]["1061"] not in (10, 20) for r in rows[first:stop + 1]):
        raise ValueError("unexpected battery current selector")
    t = rows[stop]["boottime_ns"]
    disabled = next((row for row in rows[stop:] if not row["pmic"]["1042"] & 1), None)
    # Only count consecutive, enabled observations of taper immediately before
    # termination. The time difference includes the interval up to the stop.
    start = stop
    while start > first:
        row = rows[start - 1]
        if (row["state_changed"] or row["enable_changed"]
                or row["status_before"] != row["pmic"]["1006"] or row["status_before"] & 7 != 4
                or not (row["enable_before"] & row["pmic"]["1042"] & 1)):
            break
        start -= 1

    minute = (r for r in rows[first:stop] if t - r["boottime_ns"] <= 60_000_000_000)
    runs = []
    for (before, after), group in groupby(minute, lambda r: (r["status_before"], r["pmic"]["1006"])):
        entry = next(group)
        runs.append(dict(start_s=seconds(entry["boottime_ns"] - t), before=before, after=after,
                         samples=1 + sum(1 for _ in group)))
    return dict(termination_s=seconds(t),
                disable_delay_s=seconds(disabled["boottime_ns"] - t) if disabled else None,
                last_taper_s=seconds(t - rows[start]["boottime_ns"]),
                last_minute=runs, from_4359_mv=gain(rows[first:stop + 1]))


if __name__ == "__main__":
    try:
        print(json.dumps(analyze(sys.stdin), indent=2))
    except (KeyError, TypeError, ValueError, AttributeError) as err:
        sys.exit(f"Invalid endpoint capture: {err}")
