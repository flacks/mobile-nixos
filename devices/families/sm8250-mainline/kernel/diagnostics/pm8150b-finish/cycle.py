"""Find evidence for a retained 500 mA finish during one 75–80% PD cycle."""

import argparse
import json
import runpy
import sys
from itertools import groupby, pairwise, takewhile
from pathlib import Path

endpoint = runpy.run_path(str(Path(__file__).with_name("endpoint.py")))
voltage = endpoint["voltage"]
review = voltage["review"]
seconds = review["seconds"]


def soc(row):
    return int(row["battery"]["capacity"])


def enabled(row):
    return bool(row["pmic"]["1042"] & 1)


def qualified(rows, predicate):
    """Require five consecutive seconds, excluding transitions."""
    for ok, group in groupby(rows, predicate):
        if ok:
            window = list(group)
            if window[-1]["boottime_ns"] - window[0]["boottime_ns"] >= 5_000_000_000:
                return window
    return None


def settled_finish(row):
    return voltage["setting"](row) == 500 and 0 < int(row["battery"]["current_now"]) <= 500_000


def settled_charge(row):
    limit = voltage["setting"](row)
    return limit is not None and 0 < int(row["battery"]["current_now"]) <= limit * 1000


def supplying(row):
    c, p, ctx = row["charger"], row["pmic"], row["input_context"]
    return (not enabled(row) and not row["enable_before"] & 1
            and row["status_before"] == p["1006"] and p["1006"] & 7 == 7
            and not p["1340"] & 1 and c["online"] == "1"
            and c["input_current_limit"] == "900000" and int(c["current_now"]) > 0
            and ctx["detection_before"] == ctx["detection_after"]
            and ctx["detection_before"]["limit_ua"] == 900000
            and not ctx["detection_before"]["input_suspended"])


def interval(rows):
    data = review["summarize"](rows)
    return dict(start_s=data["start_s"], end_s=data["end_s"],
                integrated_mAh=data["integrated_mAh"], gauge=data.get("gauge_interval"))


def check_capture(rows):
    if review["attachment"](rows) != "continuous":
        raise ValueError("wall supply changed or unverified")
    for row in rows:
        p = row["pmic"]
        if endpoint["terminated"](row):
            raise ValueError("enabled hardware termination")
        if p["1007"] & 2 or row["charger"]["health"] != "Good":
            raise ValueError("charger fault")
        if p["1070"] != 80 or p["1061"] not in (10, 20) or not 0 <= soc(row) <= 80:
            raise ValueError("unexpected limits or capacity")
        if int(row["charger"]["input_current_limit"]) not in (900000, 1500000):
            raise ValueError("unexpected input limit")


def crossing(rows):
    # Require a loaded reading, not a selector left programmed while off.
    return next((i for i, r in enumerate(rows) if voltage["setting"](r) == 1000
                 and int(r["battery"]["current_now"]) > 0
                 and voltage["external_voltage"](r) >= 4_340_000), None)


def stop_index(rows, start):
    for i in range(start, len(rows)):
        # The charge command and cached capacity may change in adjacent rows.
        if (not enabled(rows[i]) and enabled(rows[i - 1])
                and any(soc(r) == 80 for r in rows[i - 1:i + 2])):
            return i
    return None


def setting_pair(row):
    return row["pmic"]["1061"], int(row["charger"]["input_current_limit"])


def check_release(row, pair, *, direct=False):
    # The gates may open during the read, but both limit reads must agree.
    ctx = row["input_context"]
    before, after = ctx["detection_before"], ctx["detection_after"]
    if (setting_pair(row) != pair or before["limit_ua"] != pair[1]
            or after["limit_ua"] != pair[1] or after["input_suspended"] is not False):
        raise ValueError("inconsistent selector or input on direct restart" if direct
                         else "inconsistent input release")
    if direct and (before["input_suspended"] or row["pmic"]["1340"] & 1
                   or row["charger"]["online"] != "1"):
        raise ValueError("input interrupted during direct restart")


def check_pause(rows, start, end, pair, *, hold=False):
    """Check the entire interval, including any early pulses before a clean suffix."""
    previous = rows[start - 1]
    old_pair = setting_pair(previous)
    # Each selector change costs one poll. USB hold separately discards
    # the active current average, even if the selectors are unchanged.
    waits = int(old_pair != pair) + int(hold)
    if rows[end]["boottime_ns"] - rows[start]["boottime_ns"] < waits * 5_000_000_000 - 550_000_000:
        raise ValueError("missing guarded selector change")
    check_release(rows[end], pair)

    for index in range(start, end):
        row = rows[index]
        p, ctx, c = row["pmic"], row["input_context"], row["charger"]
        before, after = ctx["detection_before"], ctx["detection_after"]
        if (enabled(row) or not p["1340"] & 1 or after["input_suspended"] is not True
                or (p["1061"], after["limit_ua"]) != pair):
            raise ValueError("cutoff or selectors changed during guard")
        # The leading read may straddle the cutoff and selector writes.
        # Its final read must already show the new suspended pair.
        if index == start and (before["input_suspended"] is False
                               or before["limit_ua"] != pair[1] or row["enable_before"] & 1):
            if ((row["enable_before"] & 1 and not enabled(previous))
                    or before["limit_ua"] != old_pair[1]
                    or int(c["input_current_limit"]) not in (old_pair[1], pair[1])):
                raise ValueError("unexpected input setting at cutoff")
            continue
        if (row["enable_before"] & 1 or row["status_before"] != p["1006"]
                or p["1006"] & 7 != 7 or before != after or ctx["detection_changed"]
                or c["online"] != "0" or setting_pair(row) != pair):
            raise ValueError("inconsistent suspended interval")


def check_hold_entry(rows, stop):
    """Check the required waits once the capture shows USB input release."""
    for i in range(stop, len(rows)):
        ctx = rows[i]["input_context"]
        if not rows[i]["pmic"]["1340"] & 1 or not ctx["detection_after"]["input_suspended"]:
            check_pause(rows, stop, i, (10, 900000), hold=True)
            return


def check_active_steps(rows):
    """Reject unguarded changes and unexplained restarts within a rise."""
    last = 0
    for i, row in enumerate(rows[1:], 1):
        if not enabled(row):
            continue
        if setting_pair(row) != setting_pair(rows[last]):
            check_pause(rows, last + 1, i, setting_pair(row))
        elif i != last + 1 or not row["enable_before"] & 1:
            raise ValueError("unexpected pause within a charge interval")
        last = i


def inspect_restart(rows, start, end, admission):
    row = rows[end]
    pair = setting_pair(row)
    # A warm restart can change just the battery limit at 900 mA input.
    # Only the unchanged hold settings allow an immediate restart.
    if admission == end:
        check_release(row, (10, 900000), direct=True)
    elif pair == (10, 900000):
        raise ValueError("interrupted direct restart")
    else:
        check_pause(rows, admission, end, pair)
    # Capacity may rebound during the guarded pause. Check the decision edge.
    nearby = rows[max(start, admission - 1):admission + 2]
    if min(map(soc, nearby)) > 75:
        raise ValueError("charging resumed above the lower threshold")
    return dict(
        time_s=seconds(row["boottime_ns"]), percent=soc(row),
        admission_s=seconds(rows[admission]["boottime_ns"]),
        min_percent_near_admission=min(map(soc, nearby)), input_ma=pair[1] // 1000,
    )


def analyze(lines, *, threshold_only=False):
    parts = review["segments"](lines)
    if len(parts) != 1 or review["policy"](parts[0][0]) != (75, 80):
        raise ValueError("expected one 75–80% interval")
    rows = parts[0]
    if any(b["boottime_ns"] - a["boottime_ns"] > 550_000_000 for a, b in pairwise(rows)):
        raise ValueError("unexpected gap in 2 Hz capture")
    first = next((i for i, r in enumerate(rows) if voltage["setting"](r) == 1000), None)
    if first is None:
        return None
    rows = rows[first:]
    check_capture(rows)

    result = dict(stage="initial charge")
    # Do not skip a first stop without a finish step and promote a later cycle.
    stop = stop_index(rows, 1)
    rise = rows[:stop]
    if threshold_only:
        result["scope"] = "threshold only"
        if not qualified(rise, settled_charge) or interval(rise)["integrated_mAh"] <= 0:
            return result
    else:
        at = crossing(rise)
        if at is None:
            return result
        result["crossing_s"] = seconds(rows[at]["boottime_ns"])
        finish = qualified(rise[at:], settled_finish)
        if not finish:
            return result
        result.update(stage="lower step", finish=interval(finish))
        if any(r["pmic"]["1061"] != 10 for r in rows if r["boottime_ns"] >= finish[0]["boottime_ns"]):
            raise ValueError("lower setting lost")
    check_active_steps(rise)
    if stop is None:
        return result

    result.update(stage="first stop", first_stop_s=seconds(rows[stop]["boottime_ns"]))
    resume = next((i for i in range(stop, len(rows)) if enabled(rows[i])), None)
    hold = rows[stop:resume]
    if any(r["enable_before"] & 1 for r in hold[1:]):
        raise ValueError("unexpected charging pulse during hold")
    check_hold_entry(rows, stop)
    online = qualified(hold, supplying)
    if not online:
        if resume is not None:
            raise ValueError("no settled first USB hold before restart")
        return result
    result.update(stage="first hold", first_hold=interval(online))
    if threshold_only and any(r["pmic"]["1061"] != 10 for r in hold if supplying(r)):
        raise ValueError("unexpected selector during first hold")
    if resume is None:
        return result
    # Admission starts at the first sample after the settled hold, even
    # if the sysfs limit in that sample still describes the preceding hold.
    admission = stop + hold.index(online[-1]) + 1
    restart = inspect_restart(rows, stop, resume, admission)
    if threshold_only:
        restart["battery_limit_ma"] = rows[resume]["pmic"]["1061"] * 50
    # Separate battery assistance on USB from the input pause on either side.
    if (result["first_hold"]["integrated_mAh"] or 0) >= 0:
        raise ValueError("no measured discharge before restart")
    result.update(stage="restart", restart=restart)
    if admission < resume:
        result["admission_pause"] = interval(rows[admission:resume + 1])
    second = stop_index(rows, resume + 1)
    recharge = rows[resume:second]
    check_active_steps(recharge)
    if not qualified(recharge, settled_charge if threshold_only else settled_finish):
        return result
    gain = interval(recharge)
    if gain["integrated_mAh"] <= 0:
        return result
    result.update(stage="recharge", recharge=gain)
    if second is None:
        return result

    result.update(stage="second stop", second_stop_s=seconds(rows[second]["boottime_ns"]))
    tail = rows[second:]
    if any(enabled(r) or r["enable_before"] & 1 for r in tail[1:]):
        raise ValueError("unexpected restart after second stop")
    if threshold_only and any(r["pmic"]["1061"] != 10 for r in tail):
        raise ValueError("unexpected selector during second hold")
    check_hold_entry(rows, second)
    # Inspect the final continuous USB hold, not an earlier good window.
    settled = list(takewhile(supplying, reversed(tail)))[::-1]
    if (settled and settled[-1]["boottime_ns"] - settled[0]["boottime_ns"] >= 5_000_000_000
            and interval(settled)["integrated_mAh"] <= 0):
        result.update(stage="second hold", second_hold=interval(settled))
    return result


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--threshold-only", action="store_true",
                        help="evaluate the 80/75/80 cycle independently of the late finish")
    args = parser.parse_args()
    try:
        print(json.dumps(analyze(sys.stdin, threshold_only=args.threshold_only), indent=2))
    except (KeyError, TypeError, ValueError, AttributeError) as err:
        sys.exit(f"Invalid cycle capture: {err}")
