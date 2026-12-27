"""Test fixed rounding rules against complete BQ27411 recordings offline."""

from fractions import Fraction
import json
from math import ceil, floor
from pathlib import Path
import runpy
import sys

review = runpy.run_path(str(Path(__file__).resolve().parents[3] / "tools" / "report-pm8150b-charge.py"))


def half_up(x):
    return floor(x + Fraction(1, 2))


def bounds(rows, slack):
    """Intersect the feasible offsets for min(100, floor(100 * R/F + offset))."""
    if not rows:
        return None
    lower, upper = Fraction(0), Fraction(1)
    lower_s = upper_s = None
    misses = dict(floor=0, nearest=0, ceil=0)
    for row in rows:
        s = row["gauge_snapshot"]
        r, f, soc = s["remaining_uah"], s["full_uah"], s["soc"]
        low = Fraction(100 * max(0, r - slack), f + slack)
        high = Fraction(100 * (r + slack), f - slack)
        t = review["seconds"](row["boottime_ns"])
        if soc - high > lower:
            lower, lower_s = soc - high, t
        # A raw ratio above 100 still displays 100. No upper bound there.
        if soc != 100 and soc + 1 - low < upper:
            upper, upper_s = soc + 1 - low, t
        for name, rounding in (("floor", floor), ("nearest", half_up), ("ceil", ceil)):
            misses[name] += not (min(100, rounding(low)) <= soc <= min(100, rounding(high)))
    return dict(compatible=lower < upper, lower=str(lower), upper=str(upper),
                lower_s=lower_s, upper_s=upper_s, mismatches=misses)


def stable(rows):
    """Use the middle of five matching snapshots at the observer's 2 Hz cadence."""
    run = 0
    for i, row in enumerate(rows):
        snap = row.get("gauge_snapshot")
        if snap is None or snap["soc"] != int(row["battery"]["capacity"]):
            run = 0
            continue
        if run:
            prev = rows[i - 1]
            gap = row["boottime_ns"] - prev["boottime_ns"]
            if (snap != prev["gauge_snapshot"] or gap < prev["duration_ns"]
                    or not 400_000_000 <= gap <= 600_000_000):
                run = 0
        run += 1
        if run >= 5:
            yield rows[i - 2]


def analyze(lines):
    result = []
    for rows in review["segments"](lines):
        review["summarize"](rows)  # Validate all snapshots, including short runs.
        valid = [r for r in rows if r.get("gauge_snapshot") is not None]
        if any(r["gauge_snapshot"]["full_uah"] <= 1000 for r in valid):
            raise ValueError("full capacity too small for a 1 mAh tolerance")
        centers = list(stable(rows))
        stale = sum(r["gauge_snapshot"]["soc"] != int(r["battery"]["capacity"]) for r in valid)
        result.append(dict(start_s=review["seconds"](rows[0]["boottime_ns"]),
                           end_s=review["seconds"](rows[-1]["boottime_ns"]),
                           rows=len(rows), unavailable=len(rows) - len(valid),
                           samples=len(valid), cached_disagreements=stale, stable_samples=len(centers),
                           all_exact=bounds(valid, 0), all_with_1mAh=bounds(valid, 1000),
                           stable_exact=bounds(centers, 0), stable_with_1mAh=bounds(centers, 1000)))
    return result


if __name__ == "__main__":
    try:
        print(json.dumps(analyze(sys.stdin), indent=2))
    except (KeyError, TypeError, ValueError, AttributeError) as err:
        sys.exit(f"Invalid gauge capture: {err}")
