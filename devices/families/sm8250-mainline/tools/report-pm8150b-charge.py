#!/usr/bin/env python3
"""Review one complete 2 Hz observe-pm8150b-charge.py recording on stdin.

Summarize the largest changes in reported state of charge, signed gauge
current integral, and first stable observations of each charger condition.
No device access. Times are seconds since boot, including suspend.
"""

import json
import sys


def seconds(ns):
    return round(ns / 1e9, 6)


def policy(row):
    b = row["battery"]
    return (int(b["charge_control_start_threshold"]), int(b["charge_control_end_threshold"]))


def budget_from(source, port, apsd, gadget):
    # Mirror the fixed 5 V contract checks in smb_source_get_limit. A PD
    # contract with no current cannot fall back to a legacy charger result.
    if (not source or source.get("online") != "1" or apsd == "detached"
            or "[sink]" not in port.get("power_role", "").split()
            or any(source.get(v) != "5000000" for v in ("voltage_min", "voltage_max", "voltage_now"))):
        return "unknown"
    active = [k for k in source["usb_type"].split() if k.startswith("[")]
    current = int(source["current_max"])
    if active == ["[C]"] and current == 0:
        if apsd == "SDP":
            return "USB gadget" if gadget is not None else "unknown"
        if apsd in {"OCP", "CDP", "DCP"}:
            return "legacy detection"
    kinds = {"[C]", "[PD]", "[PD_PPS]", "[PD_SPR_AVS]", "[PD_PPS_SPR_AVS]"}
    if len(active) == 1 and active[0] in kinds and 0 < current <= 3000000:
        return "explicit"
    return "unknown"


def input_state(row):
    """Separate charger detection from the supply budget and actual draw."""
    context = row["input_context"]
    source = context["source"]
    detect = context["detection_before"]
    port = detect.get("port") or {}
    gadget = detect.get("gadget")
    raw = detect["result"] & 0x7f  # Bit 7 is the ICL override latch.
    apsd = {1: "SDP", 2: "OCP", 4: "CDP", 8: "DCP", 16: "Float"}.get(raw, "mixed/unknown")
    if not detect["plugged"]:
        apsd = "detached"
    elif not detect["status"] & 1:
        apsd = "pending"

    return dict(apsd=apsd, apsd_bits=raw, budget_from=budget_from(source, port, apsd, gadget),
                source=source, gadget=gadget, power_operation_mode=port.get("power_operation_mode"),
                supports_usb_power_delivery=port.get("supports_usb_power_delivery"),
                orientation=port.get("orientation"), identity_available=port.get("identity_available"),
                input_online=row["charger"]["online"] == "1",
                input_suspended=detect.get("input_suspended"),
                charging_enabled=bool(row["pmic"]["1042"] & 1),
                input_limit_ua=int(row["charger"]["input_current_limit"]))


def summarize(rows):
    start, end = rows[0], rows[-1]
    low, high = policy(start)
    result = dict(samples=len(rows), start_s=seconds(start["boottime_ns"]),
                  end_s=seconds(end["boottime_ns"]), limits=[low, high],
                  termination_enabled_s=None, disable_edges=[],
                  at_or_above_limit_s=None, transition_rows=0,
                  max_single_step_points=0, largest_rise=None, largest_fall=None)
    previous = None
    was_enabled = False
    accumulated = 0
    extrema = {}
    previous_input = None
    for row in rows:
        t = row["boottime_ns"]
        b, p = row["battery"], row["pmic"]
        soc = int(b["capacity"])
        if not 0 <= soc <= 100:
            raise ValueError("invalid state of charge")
        if previous is not None:
            dt = t - previous["boottime_ns"]
            last = previous["battery"]
            accumulated += dt * (int(b["current_now"]) + int(last["current_now"]))
            step = abs(soc - int(last["capacity"]))
            result["max_single_step_points"] = max(step, result["max_single_step_points"])
        previous = row

        # Compare each sample with the earlier minimum and maximum. This
        # also catches rapid corrections composed entirely of one-point steps.
        for direction, sign in (("largest_rise", 1), ("largest_fall", -1)):
            old, then = extrema.setdefault(direction, (soc, t))
            change = soc - old
            if change * sign <= 0:
                extrema[direction] = soc, t
            elif not result[direction] or abs(change) > abs(result[direction]["points"]):
                result[direction] = dict(points=change, start_percent=old, end_percent=soc,
                                         start_s=seconds(then), duration_s=seconds(t - then))

        context = row.get("input_context", {})
        detect = context.get("detection_before")
        if (row["duration_ns"] > 500_000_000 or row["status_before"] != p["1006"]
                or (row["enable_before"] ^ p["1042"]) & 1
                or context.get("source_changed") or context.get("detection_changed")
                or detect != context.get("detection_after")
                or (detect and "limit_ua" in detect
                    and detect["limit_ua"] != int(row["charger"]["input_current_limit"]))):
            previous_input = None
            result["transition_rows"] += 1
            continue
        if detect is not None:
            state = input_state(row)
            if state != previous_input:
                window = dict(state, start_s=seconds(t), samples=0)
                result.setdefault("input_windows", []).append(window)
                total_input = total_battery = 0
            previous_input = state
            window["end_s"] = seconds(t)
            window["samples"] += 1
            total_input += int(row["charger"]["current_now"])
            total_battery += int(b["current_now"])
            window["mean_input_ua"] = round(total_input / window["samples"])
            window["mean_battery_ua"] = round(total_battery / window["samples"])
        else:
            previous_input = None
        enabled = p["1042"] & 1
        # The PMIC input can temporarily go offline with the cable still
        # connected. Track the enable bit separately across this interval.
        if was_enabled and not enabled:
            source = row.get("input_context", {}).get("source") or {}
            result["disable_edges"].append({
                "time_s": seconds(t), "percent": soc, "charger_online": row["charger"]["online"],
                "source_online": source.get("online"),
            })
        was_enabled = enabled
        if enabled and p["1006"] & 7 == 5 and result["termination_enabled_s"] is None:
            result["termination_enabled_s"] = seconds(t)
        if high < 100 and soc >= high and result["at_or_above_limit_s"] is None:
            result["at_or_above_limit_s"] = seconds(t)

    # Trapezoidal sum at the observed timestamps. charge_now is a separate
    # model output, so never treat the difference as a calibration offset.
    result["integrated_mAh"] = round(accumulated / 7.2e15, 6) if len(rows) > 1 else None
    result["nominal_delta_mAh"] = (int(end["battery"]["charge_now"])
                                   - int(start["battery"]["charge_now"])) / 1000
    return result


def report(lines):
    history = []
    for line in lines:
        history.append(json.loads(line))
        if len(history) > 3602:
            raise ValueError("longer than one observer capture")
    if (len(history) < 3 or history[0].get("event") != "start"
            or history[-1] != {"event": "complete", "samples": len(history) - 2}):
        raise ValueError("expected one complete capture with matching count")
    groups = []
    previous = None
    for row in history[1:-1]:
        if ("event" in row or type(row["boottime_ns"]) is not int or row["boottime_ns"] < 0
                or type(row["duration_ns"]) is not int or row["duration_ns"] < 0):
            raise ValueError("unexpected record")
        low, high = policy(row)
        if not 0 <= low <= high <= 100:
            raise ValueError("invalid charge thresholds")
        dt = row["boottime_ns"] - previous["boottime_ns"] if previous is not None else 0
        if previous is not None and dt <= 0:
            raise ValueError("boot time did not increase")
        # Do not integrate across sleep, a slow read, or a policy change.
        if (previous is None or dt > 1_000_000_000 or row["duration_ns"] > 500_000_000
                or previous["duration_ns"] > 500_000_000 or policy(row) != policy(previous)):
            groups.append([])
        groups[-1].append(row)
        previous = row
    return {"samples": len(history) - 2, "segments": [summarize(rows) for rows in groups]}


if __name__ == "__main__":
    try:
        print(json.dumps(report(sys.stdin), indent=2))
    except (AttributeError, KeyError, TypeError, ValueError) as err:
        sys.exit(f"Invalid charge capture: {err}")
