"""Find the largest difference between remaining-charge change and integrated current."""

import json
import runpy
import sys
from pathlib import Path

review = runpy.run_path(str(Path(__file__).resolve().parents[3] / "tools" / "report-pm8150b-charge.py"))


def largest(rows):
    # The shared report validates all available snapshots, including
    # singletons. Missing snapshots still contribute to signed current.
    if review["summarize"](rows).get("gauge_samples", 0) < 2:
        return None
    low = high = best = None
    accumulated = 0
    for i, row in enumerate(rows):
        if i:
            prev = rows[i - 1]
            dt = row["boottime_ns"] - prev["boottime_ns"]
            accumulated += dt * (int(row["battery"]["current_now"]) +
                                 int(prev["battery"]["current_now"]))
        snap = row.get("gauge_snapshot")
        if snap is None:
            continue
        # Twice the integrated current in µA ns. An interval's difference
        # is just the change in this residual between its two endpoints.
        residual = snap["remaining_uah"] * 7_200_000_000_000 - accumulated
        for prior in (low, high):
            if prior is None:
                continue
            difference = residual - prior[0]
            if best is None or abs(difference) > abs(best[0]):
                best = difference, prior[1], i
        if low is None or residual < low[0]:
            low = residual, i
        if high is None or residual > high[0]:
            high = residual, i

    difference, first, last = best
    interval = review["summarize"](rows[first:last + 1])["gauge_interval"]
    return dict(**interval, difference_mAh=round(difference / 7.2e15, 6))


def analyze(lines):
    return [largest(rows) for rows in review["segments"](lines)]


if __name__ == "__main__":
    try:
        print(json.dumps(analyze(sys.stdin), indent=2))
    except (KeyError, TypeError, ValueError, AttributeError) as err:
        sys.exit(f"Invalid gauge capture: {err}")
