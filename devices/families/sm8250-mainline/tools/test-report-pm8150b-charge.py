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


class ReportTests(unittest.TestCase):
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

    def test_incomplete_invalid_or_reordered(self):
        lines = trace(sample(0, 40), sample(0.5, 42))
        for bad in (lines[:-1], lines[1:], lines[:1] + lines[2:], lines + lines,
                    trace(sample(0, 101)), trace(sample(1, 55), sample(1, 56))):
            with self.assertRaises(ValueError):
                report(bad)


if __name__ == "__main__":
    unittest.main()
