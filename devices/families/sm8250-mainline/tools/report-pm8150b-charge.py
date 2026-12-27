#!/usr/bin/env python3
"""Review one complete 2 Hz observe-pm8150b-charge.py recording on stdin.

Summarize the largest changes in reported state of charge, signed gauge
current integral, and first stable observations of each charger condition.
No device access. Times are seconds since boot, including suspend.
"""

import json
import sys


MAX_SAMPLES = 12000  # Match the standalone observer.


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


def selector(pmic, register):
    value = pmic[register]
    if type(value) is not int or not 0 <= value <= 255:
        raise ValueError(f"invalid PM8150B register {register}")
    return value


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

    pmic = row["pmic"]
    state = dict(apsd=apsd, apsd_bits=raw, budget_from=budget_from(source, port, apsd, gadget),
                 source=source, gadget=gadget, power_operation_mode=port.get("power_operation_mode"),
                 supports_usb_power_delivery=port.get("supports_usb_power_delivery"),
                 orientation=port.get("orientation"), identity_available=port.get("identity_available"),
                 input_online=row["charger"]["online"] == "1",
                 input_suspended=detect.get("input_suspended"),
                 charging_enabled=bool(pmic["1042"] & 1), charge_state=pmic["1006"] & 7,
                 input_limit_ua=int(row["charger"]["input_current_limit"]))
    # PM8150B fast-charge current and float voltage remain programmed during hold.
    if "1061" in pmic:
        state["battery_fcc_ua"] = selector(pmic, "1061") * 50_000
    if "1070" in pmic:
        state["float_uv"] = 3_600_000 + selector(pmic, "1070") * 10_000
    return state


def supply_context(row):
    # The driver can change its limit and suspend input at cutoff while
    # the attached supply remains the same. Compare just the upstream data.
    context = row.get("input_context", {})
    source = context.get("source")
    if context.get("source_changed") or (source and source.get("online") != "1"):
        return None
    before, after = (context.get(key) for key in ("detection_before", "detection_after"))
    if before is None and after is None:
        return (source,)  # Older captures lack raw detection.
    if not before or not after or not before["plugged"] or not after["plugged"]:
        return None
    keys = ("port", "gadget", "status", "result")
    if any(before.get(key) != after.get(key) for key in keys):
        return None
    return source, tuple(before.get(key) for key in keys)


def attachment(rows):
    """Check the upstream supply even on reads straddling a local cutoff."""
    previous = None
    result = "continuous"
    for row in rows:
        context = row.get("input_context", {})
        source = context.get("source") or {}
        if not all(source.get(key) for key in ("usb_type", "current_max", "voltage_now",
                                              "voltage_min", "voltage_max")):
            result = "unknown"
        for key in ("detection_before", "detection_after"):
            detect = context.get(key) or {}
            if detect.get("plugged") is False:
                return "detached"
            port = detect.get("port") or {}
            if (detect.get("plugged") is not True or port.get("orientation") not in ("normal", "reverse")
                    or "[sink]" not in port.get("power_role", "").split()):
                result = "unknown"
        supply = supply_context(row)
        if not supply or not supply[0] or (previous and supply != previous):
            result = "unknown"
        previous = supply
    return result


def enable_edge(rows, prior, disabled, index, minimum):
    """Include the prior enabled row to catch a cable change at cutoff."""
    first, row = rows[disabled], rows[index]
    edge = dict(disabled_since_s=seconds(first["boottime_ns"]),
                disabled_percent=int(first["battery"]["capacity"]),
                min_disabled_percent=minimum,
                time_s=seconds(row["boottime_ns"]), percent=int(row["battery"]["capacity"]),
                attachment=attachment(rows[prior or 0:index + 1]))
    if prior is not None and "1061" in rows[prior]["pmic"]:
        edge["prior_enabled_fcc_ua"] = selector(rows[prior]["pmic"], "1061") * 50_000
    if "1061" in row["pmic"]:
        edge["enabled_fcc_ua"] = selector(row["pmic"], "1061") * 50_000
    return edge


def preceding_termination(rows, start, end, target):
    """Link only adjacent steady observations, allowing one straddled disable."""
    if end - start > 2 or rows[start]["pmic"]["1006"] & 7 != 5:
        return None
    if end - start == 2:
        middle = rows[start + 1]
        if not (middle["enable_before"] & 1 and middle["status_before"] & 7 == 5
                and not middle["pmic"]["1042"] & 1 and middle["pmic"]["1006"] & 7 == 7):
            return None
    supply = supply_context(rows[start])
    if supply is None or any(supply_context(r) != supply for r in rows[start + 1:end + 1]):
        return None
    soc = int(rows[start]["battery"]["capacity"])
    return dict(time_s=seconds(rows[start]["boottime_ns"]), percent=soc, below_target=soc < target)


def compare_capacities(result, row):
    """Count agreement with the fresh percentage using either capacity numerator."""
    if "gauge_snapshot" not in row:
        return
    if "gauge_samples" not in result:
        result.update(gauge_samples=0, gauge_unavailable=0,
                      nominal_matches_soc=0, remaining_matches_soc=0)
    snap = row["gauge_snapshot"]
    if snap is None:
        result["gauge_unavailable"] += 1
        return
    keys = ("soc", "nominal_uah", "remaining_uah", "full_uah")
    if (not isinstance(snap, dict) or any(type(snap.get(k)) is not int for k in keys)
            or not 0 <= snap["soc"] <= 100 or not snap["full_uah"]
            or any(not 0 <= snap[k] <= 65535000 for k in keys[1:])):
        raise ValueError("invalid BQ27411 capacity snapshot")
    result["gauge_samples"] += 1
    full = snap["full_uah"]
    for field in ("nominal", "remaining"):
        estimate = (100 * snap[field + "_uah"] + full - 1) // full
        result[field + "_matches_soc"] += int(estimate == snap["soc"])


def gauge_deltas(a, b):
    return {
        "fresh_soc": [a["soc"], b["soc"]],
        "fresh_nominal_mAh": (b["nominal_uah"] - a["nominal_uah"]) / 1000,
        "remaining_mAh": (b["remaining_uah"] - a["remaining_uah"]) / 1000,
        "full_mAh": (b["full_uah"] - a["full_uah"]) / 1000,
    }


def record_disabled_rise(result, start, end):
    """Compare adjacent disabled samples without treating charge_now as SOC."""
    b0, b1 = start["battery"], end["battery"]
    rise = (int(b1["charge_now"]) - int(b0["charge_now"])) / 1000
    previous = result.get("largest_disabled_charge_rise")
    if rise <= 0 or (previous and rise <= previous["nominal_mAh"]):
        return
    if supply_context(start) != supply_context(end):
        return
    t0, t1 = start["boottime_ns"], end["boottime_ns"]
    current_sum = int(b0["current_now"]) + int(b1["current_now"])
    result["largest_disabled_charge_rise"] = dict(
        start_s=seconds(t0), end_s=seconds(t1), nominal_mAh=rise,
        integrated_mAh=round((t1 - t0) * current_sum / 7.2e15, 6))
    a, b = start.get("gauge_snapshot"), end.get("gauge_snapshot")
    if a is not None and b is not None:
        result["largest_disabled_charge_rise"].update(gauge_deltas(a, b))


def summarize(rows):
    start, end = rows[0], rows[-1]
    low, high = policy(start)
    result = dict(samples=len(rows), start_s=seconds(start["boottime_ns"]),
                  end_s=seconds(end["boottime_ns"]), limits=[low, high],
                  termination_enabled_s=None, disable_edges=[], enable_edges=[],
                  at_or_above_limit_s=None, transition_rows=0,
                  max_single_step_points=0, largest_rise=None, largest_fall=None)
    previous = None
    last_enabled = None
    disabled_since = minimum_disabled = None
    previous_disabled = None
    accumulated = 0
    first_snapshot = last_snapshot = None
    extrema = {}
    previous_input = None
    for index, row in enumerate(rows):
        compare_capacities(result, row)
        t = row["boottime_ns"]
        b, p = row["battery"], row["pmic"]
        if type(b["capacity"]) not in (str, int):
            raise ValueError("invalid state of charge")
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
        if row.get("gauge_snapshot") is not None:
            # SOC can change during a snapshot. Retain the current samples
            # between valid endpoints and exclude any leading or trailing gap.
            last_snapshot = (t, row["gauge_snapshot"], accumulated)
            if first_snapshot is None:
                first_snapshot = last_snapshot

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
        source = context.get("source")
        if (row["duration_ns"] > 500_000_000 or row["status_before"] != p["1006"]
                or (row["enable_before"] ^ p["1042"]) & 1
                or context.get("source_changed") or context.get("detection_changed")
                or detect != context.get("detection_after")
                or (detect and "limit_ua" in detect
                    and detect["limit_ua"] != int(row["charger"]["input_current_limit"]))):
            previous_input = None
            previous_disabled = None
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
        if last_enabled is not None and not enabled and disabled_since is None:
            edge = {
                "time_s": seconds(t), "percent": soc, "charger_online": row["charger"]["online"],
                "source_online": (source or {}).get("online"),
            }
            event = preceding_termination(rows, last_enabled, index, high)
            if event:
                edge["termination_before_disable"] = event
            result["disable_edges"].append(edge)
        if enabled:
            if disabled_since is not None:
                result["enable_edges"].append(enable_edge(
                    rows, last_enabled, disabled_since, index, minimum_disabled))
            disabled_since = None
            last_enabled = index
        elif disabled_since is None:
            disabled_since = index
            minimum_disabled = soc
        else:
            minimum_disabled = min(minimum_disabled, soc)
        if previous_disabled is not None and not enabled:
            record_disabled_rise(result, previous_disabled, row)
        previous_disabled = None if enabled else row
        if enabled and p["1006"] & 7 == 5 and result["termination_enabled_s"] is None:
            result["termination_enabled_s"] = seconds(t)
        if high < 100 and soc >= high and result["at_or_above_limit_s"] is None:
            result["at_or_above_limit_s"] = seconds(t)

    # Trapezoidal sum at the observed timestamps. charge_now is a separate
    # model output, so never treat the difference as a calibration offset.
    result["integrated_mAh"] = round(accumulated / 7.2e15, 6) if len(rows) > 1 else None
    if result.get("gauge_samples", 0) >= 2:
        t0, a, before = first_snapshot
        t1, b, after = last_snapshot
        result["gauge_interval"] = {
            "start_s": seconds(t0), "end_s": seconds(t1),
            "integrated_mAh": round((after - before) / 7.2e15, 6),
            **gauge_deltas(a, b),
        }
    result["nominal_delta_mAh"] = (int(end["battery"]["charge_now"])
                                   - int(start["battery"]["charge_now"])) / 1000
    return result


def segments(lines):
    """Check observer framing and separate adjacent samples by timing and policy."""
    history = []
    for line in lines:
        history.append(json.loads(line))
        if len(history) > MAX_SAMPLES + 2:  # Start and completion records
            raise ValueError("longer than one observer capture")
    if (len(history) < 3 or history[0].get("event") != "start"
            or type(history[-1].get("samples")) is not int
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
    return groups


def report(lines):
    groups = segments(lines)
    return {"samples": sum(map(len, groups)), "segments": [summarize(rows) for rows in groups]}


if __name__ == "__main__":
    try:
        print(json.dumps(report(sys.stdin), indent=2))
    except (AttributeError, KeyError, TypeError, ValueError) as err:
        sys.exit(f"Invalid charge capture: {err}")
