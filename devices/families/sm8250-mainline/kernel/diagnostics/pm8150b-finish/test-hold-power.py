"""Offline tests of signed power during USB hold."""

import runpy
import unittest
from pathlib import Path

here = Path(__file__).resolve().parent
fixture = runpy.run_path(str(here / "test-cycle.py"))
trace = fixture["trace"]
measure = runpy.run_path(str(here / "hold-power.py"))["measure"]


def window():
    rows = list(fixture["interval"](0, 3, 79, charging=False, limit=900000))
    for row in rows:
        row["charger"].update(voltage_now="4800000", current_now="900000")
        row["battery"].update(voltage_now="4000000", current_now="-100000")
    return rows


class HoldPowerTests(unittest.TestCase):
    def test_select_inclusive_window_and_integrate_power(self):
        rows = window()
        rows[-1]["boottime_ns"] = 900000000
        rows[1]["charger"].update(voltage_now="5000000", current_now="500000")
        rows[-1]["battery"]["current_now"] = "0"
        rows.append(next(fixture["interval"](3, 1, 75)))
        data = measure(trace(*rows), 1, 3)
        self.assertEqual(data["samples"], 3)
        self.assertEqual(data["duration_s"], 0.9)
        self.assertEqual(data["near_limit_samples"], 2)
        self.assertAlmostEqual(data["mean_usb_mw"], 3410)
        self.assertAlmostEqual(data["mean_battery_mw"], -280 / .9, places=3)
        self.assertAlmostEqual(data["integrated_mAh"], -70 / 3600, places=6)

    def test_do_not_suppress_positive_current(self):
        rows = window()
        for row in rows:
            row["battery"]["current_now"] = "50000"
        self.assertEqual(measure(trace(*rows), 2, 3)["mean_battery_mw"], 200)

    def test_bad_bounds_and_incomplete_capture(self):
        lines = trace(*window())
        for start, end in ((0, 2), (2, 2), (3, 1), (1, 4)):
            with self.subTest(start=start, end=end), self.assertRaises(ValueError):
                measure(lines, start, end)
        with self.assertRaises(ValueError):
            measure(lines[:-1], 1, 3)

    def test_reject_ambiguous_power(self):
        for key, value in (
            ("enable_before", 1), ("status_before", 3), ("state_changed", True),
            ("duration_ns", 300000000), ("boottime_ns", 300000000),
            ("battery.voltage_now", "0"), ("charger.voltage_now", "0"),
            ("input_context.detection_changed", True), ("input_context.source.usb_type", "[C] PD"),
            ("input_context.source.current_max", "1500000"), ("input_context.source.voltage_min", "0"),
            ("charger.health", "Unknown"), ("charger.online", "0"),
            ("charger.input_current_limit", "500000"), ("pmic.1340", 1),
            ("pmic.1007", 2), ("pmic.1061", 20), ("pmic.1070", 79),
            ("battery.charge_control_end_threshold", "100"), ("battery.capacity", "81"),
            ("input_context.source_changed", True), ("input_context.source.voltage_now", "9000000"),
            ("input_context.detection_before.limit_ua", 1500000),
            ("input_context.detection_after.plugged", False),
        ):
            rows = window()
            node = rows[1]
            *parents, field = key.split(".")
            for parent in parents:
                node = node[parent]
            node[field] = value
            with self.subTest(key=key), self.assertRaises(ValueError):
                measure(trace(*rows), 1, 3)


if __name__ == "__main__":
    unittest.main()
