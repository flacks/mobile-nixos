"""Regression cases for offline charge trace review."""

import json
from pathlib import Path
import runpy
import unittest

report = runpy.run_path(str(Path(__file__).with_name("report-pm8150b-charge.py")))["report"]


def sample(t, percent, current=1000000, state=3, enabled=1, target=80):
    return {
        "boottime_ns": int(t * 1e9), "duration_ns": 10000000,
        "battery": {"capacity": str(percent), "current_now": str(current),
                    "charge_now": "2500000", "charge_full": "3300000",
                    "charge_control_start_threshold": "75" if target == 80 else "0",
                    "charge_control_end_threshold": str(target)},
        "charger": {"online": "1"}, "pmic": {"1042": enabled, "1006": state},
        "status_before": state, "enable_before": enabled,
    }


def trace(*rows):
    return list(map(json.dumps, [{"event": "start", "configuration": {}}, *rows,
                                 {"event": "complete", "samples": len(rows)}]))


def port_row(t, raw, limit=500000, offered=0, source="[C] PD"):
    row = sample(t, 70)
    row["charger"].update(input_current_limit=str(limit), current_now="490000")
    detection = {"plugged": True, "status": 1, "result": raw,
                 "port": {"orientation": "normal", "power_role": "source [sink]",
                          "identity_available": False}}
    row["input_context"] = {
        "detection_before": detection, "detection_after": detection.copy(),
        "source": {"online": "1", "current_max": str(offered), "voltage_now": "5000000",
                   "voltage_min": "5000000", "voltage_max": "5000000", "usb_type": source},
    }
    return row


class ReportTests(unittest.TestCase):
    def test_reject_nonintegral_values(self):
        for bad in (True, 1.0, 1.5):
            r = sample(0, 1)
            broken = trace(r)
            broken[-1] = json.dumps(dict(event="complete", samples=bad))
            with self.assertRaises(ValueError):
                report(broken)
            r["battery"]["capacity"] = bad
            with self.assertRaises(ValueError):
                report(trace(r))

    @staticmethod
    def hold_to_enable():
        rows = [port_row(i / 2, 2, 900000, 3000000, "C [PD]") for i in range(6)]
        for row, soc in zip(rows, (80, 80, 79, 75, 75, 75), strict=True):
            row["battery"]["capacity"] = str(soc)
        for row in rows[1:5]:
            row["pmic"].update({"1042": 0, "1006": 0x47})
            row.update(enable_before=0, status_before=0x47)
            row["battery"]["current_now"] = "-10000"
        # The driver suspends input before changing its own limit.
        for row in rows[3:5]:
            row["charger"]["online"] = "0"
            for key in ("detection_before", "detection_after"):
                row["input_context"][key]["input_suspended"] = True
        rows[-1]["charger"]["input_current_limit"] = "1500000"
        return rows

    def test_capacities_at_disabled_rise(self):
        a, b, c = (sample(t, 52, current=-10000, state=7, enabled=0) for t in (0, 0.5, 1))
        a["battery"]["charge_now"] = "2150000"
        b["battery"]["charge_now"] = c["battery"]["charge_now"] = "2178000"
        a["gauge_snapshot"] = dict(soc=52, nominal_uah=2150000, remaining_uah=1734000, full_uah=3348000)
        b["gauge_snapshot"] = dict(a["gauge_snapshot"], nominal_uah=2178000)
        c["gauge_snapshot"] = None
        part, = report(trace(a, b, c))["segments"]
        self.assertEqual(part["gauge_samples"], 2)
        self.assertEqual(part["gauge_unavailable"], 1)
        self.assertEqual(part["remaining_matches_soc"], 2)
        self.assertEqual(part["nominal_matches_soc"], 0)
        edge = part["largest_disabled_charge_rise"]
        self.assertEqual(edge["remaining_mAh"], 0)
        self.assertEqual(edge["nominal_mAh"], 28)
        self.assertEqual(edge["fresh_soc"], [52, 52])
        b["gauge_snapshot"] = None
        part, = report(trace(a, b))["segments"]
        self.assertNotIn("remaining_mAh", part["largest_disabled_charge_rise"])
        self.assertNotIn("gauge_samples", report(trace(sample(0, 52)))["segments"][0])

    @staticmethod
    def gauge_row(t, soc, current, remaining, nominal, full=3000000):
        row = sample(t, soc, current, target=100)
        row["gauge_snapshot"] = {"soc": soc, "nominal_uah": nominal,
                                 "remaining_uah": remaining, "full_uah": full}
        return row

    def test_gauge_interval_uses_same_counter_and_current_endpoints(self):
        # The first and last observations lack stable SOC. The middle one
        # lacks a snapshot too, but still contributes to the current integral.
        rows = [self.gauge_row(0, 76, -300000, 2279000, 2600000),
                self.gauge_row(.4, 76, -200000, 2280000, 2601000),
                self.gauge_row(1, 76, 1000000, 2280000, 2601000),
                self.gauge_row(1.5, 77, 800000, 2281000, 2630000, 2999000),
                self.gauge_row(2, 77, 700000, 2281000, 2630000)]
        for i in (0, 2, 4):
            rows[i]["gauge_snapshot"] = None
        part, = report(trace(*rows))["segments"]
        span = part["gauge_interval"]
        self.assertEqual((span["start_s"], span["end_s"]), (.4, 1.5))
        self.assertEqual(span["fresh_soc"], [76, 77])
        self.assertEqual(span["fresh_nominal_mAh"], 29)
        self.assertEqual(span["remaining_mAh"], 1)
        self.assertEqual(span["full_mAh"], -1)
        self.assertEqual(span["integrated_mAh"], .191667)
        self.assertNotEqual(part["integrated_mAh"], span["integrated_mAh"])
        self.assertEqual(part["nominal_delta_mAh"], 0)

    def test_gauge_interval_includes_signed_discharge(self):
        rows = [self.gauge_row(0, 75, -750000, 2250000, 2600000),
                self.gauge_row(.6, 75, -450000, 2249000, 2598000)]
        part, = report(trace(*rows))["segments"]
        span = part["gauge_interval"]
        self.assertEqual(span["integrated_mAh"], -.1)
        self.assertEqual(span["integrated_mAh"], part["integrated_mAh"])
        self.assertEqual(span["remaining_mAh"], -1)
        self.assertEqual(span["fresh_nominal_mAh"], -2)

    def test_no_gauge_interval_across_gap_or_policy_change(self):
        a, b, c, d = [self.gauge_row(t, 75, 1000000, 2250000, 2600000)
                      for t in (0, .5, 3, 3.5)]
        b["gauge_snapshot"] = None
        d["battery"].update(charge_control_start_threshold="75",
                            charge_control_end_threshold="80")
        parts = report(trace(a, b, c, d))["segments"]
        self.assertEqual(len(parts), 3)
        for part in parts:
            self.assertNotIn("gauge_interval", part)
        self.assertNotIn("gauge_interval", report(trace(sample(0, 74), sample(.5, 74)))["segments"][0])

    def test_invalid_capacity_data(self):
        a = sample(0, 52)
        for invalid in (0, -2000, True, "3101000"):
            a["gauge_snapshot"] = dict(soc=52, nominal_uah=2178000, remaining_uah=1734000, full_uah=invalid)
            with self.assertRaises(ValueError):
                report(trace(a))

    def test_enable_across_input_suspend(self):
        rows = self.hold_to_enable()
        rows[4]["pmic"].update({"1042": 1, "1006": 3})
        part, = report(trace(*rows))["segments"]
        edge, = part["enable_edges"]
        self.assertEqual(edge, dict(disabled_since_s=0.5, disabled_percent=80,
                                    min_disabled_percent=75, time_s=2.5, percent=75,
                                    attachment="continuous"))
        self.assertEqual(part["transition_rows"], 1)

    def test_current_change_can_reenable_at_start_percent(self):
        rows = self.hold_to_enable()
        for i, row in enumerate(rows):
            row["pmic"]["1061"] = 20 if i == 0 else 10
            row["battery"]["capacity"] = "75"
        edge, = report(trace(*rows))["segments"][0]["enable_edges"]
        self.assertEqual((edge["disabled_percent"], edge["percent"]), (75, 75))
        self.assertEqual(edge["prior_enabled_fcc_ua"], 1000000)
        self.assertEqual(edge["enabled_fcc_ua"], 500000)

    def test_start_during_hold_has_no_prior_enabled_setting(self):
        rows = self.hold_to_enable()[1:]
        for row in rows:
            row["pmic"]["1061"] = 10
        edge, = report(trace(*rows))["segments"][0]["enable_edges"]
        self.assertEqual(edge["attachment"], "continuous")
        self.assertNotIn("prior_enabled_fcc_ua", edge)
        self.assertEqual(edge["enabled_fcc_ua"], 500000)

    def test_older_records_do_not_identify_a_connection(self):
        part, = report(trace(sample(0, 75, 0, 0x47, 0), sample(0.5, 75)))["segments"]
        self.assertEqual(part["enable_edges"][0]["attachment"], "unknown")

    def test_enable_after_brief_disconnect_with_identical_offer(self):
        rows = self.hold_to_enable()
        rows[2]["input_context"]["detection_after"]["plugged"] = False
        rows[2]["input_context"]["detection_changed"] = True
        rows[3]["input_context"]["source"] = None
        edge, = report(trace(*rows))["segments"][0]["enable_edges"]
        self.assertEqual(edge["attachment"], "detached")

    def test_enable_with_incomplete_or_changed_attachment(self):
        for change in ("offer", "missing", "changed", "no detection", "no port",
                       "offline", "online only", "unknown orientation"):
            with self.subTest(change=change):
                rows = self.hold_to_enable()
                context = rows[3]["input_context"]
                if change == "offer":
                    context["source"]["current_max"] = "1500000"
                elif change == "missing":
                    context["source"] = None
                elif change == "changed":
                    context["source_changed"] = True
                elif change == "no detection":
                    del context["detection_before"], context["detection_after"]
                elif change == "no port":
                    for key in ("detection_before", "detection_after"):
                        context[key]["port"] = None
                elif change == "online only":
                    for row in rows:
                        row["input_context"]["source"] = {"online": "1"}
                elif change == "unknown orientation":
                    for row in rows:
                        for key in ("detection_before", "detection_after"):
                            row["input_context"][key]["port"]["orientation"] = "unknown"
                else:
                    context["source"]["online"] = "0"
                edge, = report(trace(*rows))["segments"][0]["enable_edges"]
                self.assertEqual(edge["attachment"], "unknown")

    def test_enable_edges_are_local_to_each_hold(self):
        rows = self.hold_to_enable()
        rows[1]["input_context"]["detection_before"]["plugged"] = False
        rows.extend(self.hold_to_enable()[1:])
        for row in rows[6:]:
            row["boottime_ns"] += 2500000000
        edges = report(trace(*rows))["segments"][0]["enable_edges"]
        self.assertEqual([e["attachment"] for e in edges], ["detached", "continuous"])
        self.assertEqual([e["disabled_since_s"] for e in edges], [1, 3])

    def test_enable_after_gap_or_changed_limits_has_no_history(self):
        for key in ("time", "policy"):
            rows = self.hold_to_enable()
            if key == "time":
                rows[-1]["boottime_ns"] += 2000000000
            else:
                rows[-1]["battery"]["charge_control_start_threshold"] = "70"
            for part in report(trace(*rows))["segments"]:
                self.assertEqual(part["enable_edges"], [])

    def test_battery_step_with_same_usb_budget(self):
        rows = [port_row(i / 2, 2, 1500000, 3000000, "C [PD]") for i in range(5)]
        for row, fcc, net in zip(rows, (20, 20, 10, 10, 10), (970000, 950000, 460000, 480000, 0), strict=True):
            row["pmic"].update({"1061": fcc, "1070": 80})
            row["battery"]["current_now"] = str(net)
        rows[-1]["pmic"]["1042"] = rows[-1]["enable_before"] = 0
        rows[-1]["pmic"]["1006"] = rows[-1]["status_before"] = 0x47
        part, = report(trace(*rows))["segments"]
        windows = part["input_windows"]
        self.assertEqual([w["input_limit_ua"] for w in windows], [1500000] * 3)
        self.assertEqual([w["battery_fcc_ua"] for w in windows], [1000000, 500000, 500000])
        self.assertEqual([w["charging_enabled"] for w in windows], [True, True, False])
        self.assertEqual([w["mean_battery_ua"] for w in windows], [960000, 470000, 0])
        self.assertEqual([w["float_uv"] for w in windows], [4400000] * 3)

    def test_termination_and_disabled_fallback_are_distinct(self):
        rows = [port_row(i / 2, 2, 1500000, 3000000, "C [PD]") for i in range(4)]
        for row, fcc, state in zip(rows, (20, 20, 10, 10), (4, 0x45, 0x47, 0x47), strict=True):
            row["pmic"].update({"1061": fcc, "1006": state, "1070": 80})
            row["status_before"] = state
        rows[2]["status_before"] = 0x45
        rows[2]["pmic"]["1042"] = rows[3]["pmic"]["1042"] = rows[3]["enable_before"] = 0
        part, = report(trace(*rows))["segments"]
        windows = part["input_windows"]
        self.assertEqual([w["charge_state"] for w in windows], [4, 5, 7])
        self.assertEqual([w["battery_fcc_ua"] for w in windows if w["charging_enabled"]],
                         [1000000, 1000000])
        self.assertEqual(part["transition_rows"], 1)
        self.assertEqual(part["termination_enabled_s"], 0.5)

    def test_missing_selectors_and_float_change(self):
        rows = [port_row(i / 2, 2) for i in range(3)]
        rows[1]["pmic"].update({"1061": 10, "1070": 80})
        rows[2]["pmic"].update({"1061": 10, "1070": 79})
        part, = report(trace(*rows))["segments"]
        old, first, second = part["input_windows"]
        self.assertNotIn("battery_fcc_ua", old)
        self.assertNotIn("float_uv", old)
        self.assertEqual((first["float_uv"], second["float_uv"]), (4400000, 4390000))

    def test_reject_malformed_register_bytes(self):
        for reg in ("1061", "1070"):
            for value in (-1, 256, "10", True, None):
                with self.subTest(reg=reg, value=value):
                    row = port_row(0, 2)
                    row["pmic"][reg] = value
                    with self.assertRaises(ValueError):
                        report(trace(row))

    def test_legacy_results_with_the_same_desktop_label(self):
        rows = [port_row(0, 0x82), port_row(0.5, 2), port_row(1, 8, 900000),
                port_row(1.5, 0x10), port_row(2, 0x28)]
        part, = report(trace(*rows))["segments"]
        sources = part["input_windows"]
        self.assertEqual([w["apsd"] for w in sources], ["OCP", "DCP", "Float", "mixed/unknown"])
        self.assertEqual([w["samples"] for w in sources], [2, 1, 1, 1])
        self.assertEqual(sources[0]["input_limit_ua"], 500000)
        self.assertEqual(sources[1]["input_limit_ua"], 900000)
        self.assertIs(sources[0]["identity_available"], False)
        self.assertEqual(sources[0]["budget_from"], "legacy detection")
        self.assertEqual(sources[0]["mean_battery_ua"], 1000000)

    def test_gadget_allowance_is_only_used_for_a_data_port(self):
        rows = [port_row(0, 1), port_row(0.5, 1), port_row(1, 2),
                port_row(1.5, 2, 1500000, 3000000, "C PD [PD_PPS]")]
        for row in rows[1:]:
            for key in ("detection_before", "detection_after"):
                row["input_context"][key]["gadget"] = dict(current_max_ua=500000,
                    current_speed="high-speed", state="configured")
        part, = report(trace(*rows))["segments"]
        self.assertEqual([w["budget_from"] for w in part["input_windows"]],
                         ["unknown", "USB gadget", "legacy detection", "explicit"])
        self.assertEqual(part["input_windows"][1]["gadget"]["current_max_ua"], 500000)

    def test_limit_readback_and_charge_hold(self):
        rows = [port_row(i / 2, 2) for i in range(4)]
        for row in rows:
            for key in ("detection_before", "detection_after"):
                row["input_context"][key].update(input_suspended=False, limit_ua=500000)
        rows[1]["charger"]["input_current_limit"] = "900000"
        rows[3]["enable_before"] = rows[3]["pmic"]["1042"] = 0
        part, = report(trace(*rows))["segments"]
        self.assertEqual(part["transition_rows"], 1)
        self.assertEqual([w["charging_enabled"] for w in part["input_windows"]], [True, True, False])

    def test_explicit_source_and_paused_input(self):
        rows = [port_row(i / 2, 8, 1500000, 3000000, "C [PD]") for i in range(4)]
        rows[1]["charger"]["online"] = "0"
        rows[2]["input_context"]["source"]["current_max"] = "0"
        rows[3]["input_context"]["source"] = None
        part, = report(trace(*rows))["segments"]
        self.assertEqual([s["budget_from"] for s in part["input_windows"]],
                         ["explicit", "explicit", "unknown", "unknown"])
        self.assertFalse(part["input_windows"][1]["input_online"])

    def test_no_budget_from_ambiguous_or_out_of_range_contract(self):
        for field, value in (("voltage_max", "9000000"), ("voltage_min", "4500000"),
                             ("voltage_now", "9000000"), ("online", "0"),
                             ("usb_type", "[C] [PD]"), ("current_max", "3000001"),
                             ("current_max", "-1")):
            with self.subTest(field=field, value=value):
                row = port_row(0, 8)
                row["input_context"]["source"][field] = value
                part, = report(trace(row))["segments"]
                self.assertEqual(part["input_windows"][0]["budget_from"], "unknown")

    def test_source_role_and_unavailable_contract(self):
        row = port_row(0, 2)
        row["input_context"]["detection_before"]["port"]["power_role"] = "[source] sink"
        second = port_row(0.5, 8)
        del second["input_context"]["source"]["voltage_min"]
        part, = report(trace(row, second))["segments"]
        self.assertEqual([w["budget_from"] for w in part["input_windows"]], ["unknown", "unknown"])

    def test_snapshot_change_in_only_the_gadget_allowance(self):
        row = port_row(0, 1)
        for key, current in (("detection_before", 100000), ("detection_after", 500000)):
            row["input_context"][key]["gadget"] = {"current_max_ua": current}
        part, = report(trace(row))["segments"]
        self.assertEqual(part["transition_rows"], 1)
        self.assertNotIn("input_windows", part)

    def test_detection_changes_break_input_windows(self):
        rows = [port_row(i / 2, 2) for i in range(5)]
        rows[1]["input_context"]["detection_after"]["result"] = 8
        rows[3]["input_context"]["detection_changed"] = True
        part, = report(trace(*rows))["segments"]
        self.assertEqual(part["transition_rows"], 2)
        self.assertEqual([s["samples"] for s in part["input_windows"]], [1, 1, 1])

    def test_detached_and_incomplete_results(self):
        rows = [port_row(i / 2, 8) for i in range(2)]
        for key in ("detection_before", "detection_after"):
            rows[0]["input_context"][key]["plugged"] = False
            rows[1]["input_context"][key]["status"] = 0
        part, = report(trace(*rows))["segments"]
        self.assertEqual([s["apsd"] for s in part["input_windows"]], ["detached", "pending"])
        self.assertTrue(all(s["budget_from"] == "unknown" for s in part["input_windows"]))
        self.assertNotIn("input_windows", report(trace(sample(0, 80)))["segments"][0])

    def test_crossing_then_hold(self):
        rows = [sample(0, 75), sample(0.5, 79), sample(1, 80),
                sample(1.5, 80, 0, 0x47, 0), sample(2, 79, -200000, 0x47, 0)]
        part, = report(trace(*rows))["segments"]
        self.assertEqual(part["termination_enabled_s"], None)
        self.assertEqual(part["disable_edges"][0]["time_s"], 1.5)
        self.assertEqual(part["at_or_above_limit_s"], 1)
        self.assertAlmostEqual(part["integrated_mAh"], 1200 / 3600, places=5)
        self.assertEqual(part["nominal_delta_mAh"], 0)

    def test_hardware_before_disable(self):
        row = sample(0, 81, state=0x45, target=100)
        end = sample(0.5, 81, state=0x47, enabled=0, target=100)
        end["charger"]["online"] = "0"
        part, = report(trace(row, end))["segments"]
        self.assertEqual(part["termination_enabled_s"], 0)
        self.assertEqual(part["disable_edges"][0]["time_s"], 0.5)
        self.assertIsNone(part["at_or_above_limit_s"])

    def test_early_termination_then_nominal_rise_during_hold(self):
        # The two indicated percentages can differ when the driver and
        # userspace read opposite sides of a gauge update.
        rows = [sample(0, 73, 964000, 4), sample(0.5, 73, 580000, 0x45),
                sample(1, 73, 580000, 0x47, 0), sample(1.5, 74, -179000, 0x47, 0),
                sample(2, 74, -179000, 0x47, 0)]
        rows[2].update(status_before=0x45, enable_before=1)
        for row in rows:
            row["input_context"] = {"source": {"online": "1"}}
            row["battery"]["charge_now"] = "2604000"
        rows[-1]["battery"]["charge_now"] = "2644000"
        part, = report(trace(*rows))["segments"]
        edge, = part["disable_edges"]
        self.assertEqual(edge["percent"], 74)
        self.assertEqual(edge["termination_before_disable"],
                         dict(time_s=0.5, percent=73, below_target=True))
        self.assertIsNone(part["at_or_above_limit_s"])
        rise = part["largest_disabled_charge_rise"]
        self.assertEqual((rise["start_s"], rise["end_s"], rise["nominal_mAh"]), (1.5, 2, 40))
        self.assertAlmostEqual(rise["integrated_mAh"], -0.024861, places=6)

    def test_termination_evidence_is_local_to_the_disable(self):
        for change in ("detach", "new charge", "source change", "slow read", "gap"):
            with self.subTest(change=change):
                start = sample(0, 79, state=0x45)
                middle = sample(0.5, 79, state=0x45)
                end = sample(1, 80, state=0x47, enabled=0)
                if change == "detach":
                    middle["input_context"] = {"source": {"online": "0"}}
                elif change == "new charge":
                    middle["pmic"]["1006"] = middle["status_before"] = 3
                elif change == "source change":
                    middle["input_context"] = {"source_changed": True}
                elif change == "slow read":
                    middle["duration_ns"] = 600000000
                else:
                    end["boottime_ns"] = 3000000000
                for part in report(trace(start, middle, end))["segments"]:
                    for edge in part["disable_edges"]:
                        self.assertNotIn("termination_before_disable", edge)

    def test_detection_change_or_detach_at_the_cutoff_breaks_the_link(self):
        for change in ("detached", "reclassified", "other orientation", "other offer"):
            with self.subTest(change=change):
                start, change_row, end = (port_row(t, 2) for t in (0, 0.5, 1))
                start["status_before"] = start["pmic"]["1006"] = 0x45
                change_row.update(status_before=0x45, enable_before=1)
                change_row["pmic"].update({"1006": 0x47, "1042": 0})
                end["status_before"] = end["pmic"]["1006"] = 0x47
                end["enable_before"] = end["pmic"]["1042"] = 0
                after = change_row["input_context"]["detection_after"]
                if change == "detached":
                    after["plugged"] = False
                elif change == "reclassified":
                    after["result"] = 8
                elif change == "other orientation":
                    end["input_context"]["detection_after"]["port"]["orientation"] = "reverse"
                else:
                    end["input_context"]["source"]["current_max"] = "1500000"
                part, = report(trace(start, change_row, end))["segments"]
                self.assertNotIn("termination_before_disable", part["disable_edges"][0])

    def test_disabled_rise_requires_consecutive_stable_disabled_samples(self):
        for changed in ("enabled", "transition", "source change", "between reads", "gap"):
            row = sample(0, 75, 0, 0x47, 0)
            end = sample(0.5, 75, 0, 0x47, 0)
            end["battery"]["charge_now"] = "2550000"
            if changed == "enabled":
                row["pmic"]["1042"] = row["enable_before"] = 1
            elif changed == "transition":
                row["enable_before"] = 1
            elif changed == "source change":
                end["input_context"] = {"source_changed": True}
            elif changed == "between reads":
                row["input_context"] = {"source": {"online": "1", "current_max": "500000"}}
                end["input_context"] = {"source": {"online": "1", "current_max": "0"}}
            else:
                end["boottime_ns"] = 2000000000
            for part in report(trace(row, end))["segments"]:
                self.assertNotIn("largest_disabled_charge_rise", part)

    def test_initial_disabled_and_racing_enable_read(self):
        rows = [sample(0, 75, enabled=0), sample(0.5, 75), sample(1, 80, enabled=0),
                sample(1.5, 80, enabled=0)]
        rows[2]["enable_before"] = 1
        part, = report(trace(*rows))["segments"]
        self.assertEqual(part["disable_edges"][0]["time_s"], 1.5)
        self.assertEqual(part["transition_rows"], 1)

    def test_slow_read_or_changing_source(self):
        rows = [sample(0, 77), sample(0.5, 78), sample(1.3, 80)]
        rows[1]["duration_ns"] = 750000000
        rows[2]["input_context"] = {"source_changed": True}
        parts = report(trace(*rows))["segments"]
        self.assertEqual(len(parts), 3)
        self.assertTrue(all(part["integrated_mAh"] is None for part in parts))
        self.assertIsNone(parts[-1]["at_or_above_limit_s"])

    def test_port_move_before_stop(self):
        rows = [sample(i / 2, 80, enabled=i % 2 == 0) for i in range(4)]
        for row in rows[1::2]:
            row["charger"]["online"] = "0"
        rows[1]["input_context"] = {"source": {"online": "0"}}
        rows[3]["input_context"] = {"source": {"online": "1"}}
        part, = report(trace(*rows))["segments"]
        self.assertEqual([(x["time_s"], x["source_online"]) for x in part["disable_edges"]],
                         [(0.5, "0"), (1.5, "1")])

    def test_transition_not_steady(self):
        row = sample(10, 81, state=0x45)
        row["status_before"] = 4
        part, = report(trace(row))["segments"]
        self.assertEqual(part["transition_rows"], 1)
        self.assertIsNone(part["termination_enabled_s"])
        self.assertIsNone(part["integrated_mAh"])

    def test_fast_rise_and_critical_fall(self):
        rows = [sample(i / 2, 84 + i) for i in range(17)]
        part, = report(trace(*rows))["segments"]
        self.assertEqual(part["largest_rise"]["points"], 16)
        self.assertEqual(part["max_single_step_points"], 1)
        part, = report(trace(sample(0, 20), sample(0.5, 1, -1000000)))["segments"]
        self.assertEqual(part["largest_fall"]["points"], -19)
        self.assertEqual(part["integrated_mAh"], 0)

    def test_gap_and_policy_change(self):
        parts = report(trace(sample(0, 20), sample(6, 1), sample(6.5, 81, target=100)))["segments"]
        self.assertEqual(len(parts), 3)
        self.assertTrue(all(p["largest_fall"] is None and p["largest_rise"] is None
                            for p in parts))

    def test_long_taper_capture_bound(self):
        rows = [sample(i / 2, 84, current=470000, target=100) for i in range(12000)]
        part, = report(trace(*rows))["segments"]
        self.assertEqual(part["samples"], 12000)
        self.assertAlmostEqual(part["integrated_mAh"], 470 * 5999.5 / 3600, places=5)
        with self.assertRaisesRegex(ValueError, "longer than one observer capture"):
            report(trace(*rows, sample(6000, 84, current=470000, target=100)))

    def test_incomplete_invalid_or_reordered(self):
        lines = trace(sample(0, 40), sample(0.5, 42))
        for bad in (lines[:-1], lines[1:], lines[:1] + lines[2:], lines + lines,
                    trace(sample(0, 101)), trace(sample(1, 55), sample(1, 56))):
            with self.assertRaises(ValueError):
                report(bad)


if __name__ == "__main__":
    unittest.main()
