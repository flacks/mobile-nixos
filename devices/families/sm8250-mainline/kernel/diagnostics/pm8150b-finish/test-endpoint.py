"""Offline regression tests for PM8150B finish observations."""

import runpy
import unittest
from pathlib import Path

fixtures = runpy.run_path(str(Path(__file__).with_name("test-voltage.py")))
trace = fixtures["trace"]
analyze = runpy.run_path(str(Path(__file__).with_name("endpoint.py")))["analyze"]


def cycle():
    rows = list(fixtures["phase"](rate=500, size=21))
    for index, row in enumerate(rows):
        row["battery"].update(charge_control_start_threshold="0", charge_control_end_threshold="100",
                              voltage_now="4359000" if index >= 10 else "4341000")
        row["gauge_snapshot"] = dict(soc=70, full_uah=3000000, nominal_uah=2500000,
                                     remaining_uah=2080000 + 100 * index)
    for index, state in [(12, 4), (14, 4), (15, 4), (16, 0x45), (17, 0x45),
                         (18, 0x47), (19, 0x47), (20, 0x47)]:
        row = rows[index]
        row["pmic"].update({"1006": state, "1042": int(index < 18)})
        row.update(status_before=state, enable_before=int(index < 18))
    return rows


class EndpointTests(unittest.TestCase):
    def test_first_stop_and_last_taper(self):
        rows = cycle()
        rows[16]["battery"]["current_now"] = "0"
        result = analyze(trace(*rows))
        self.assertEqual(result["termination_s"], 8)
        self.assertEqual(result["disable_delay_s"], 1)
        self.assertEqual(result["last_taper_s"], 1)
        self.assertEqual(result["last_minute"][-1], dict(start_s=-1, before=4, after=4, samples=2))
        gain = result["from_4359_mv"]
        self.assertEqual(gain["duration_s"], 3)
        self.assertEqual(gain["remaining_mAh"], .6)
        self.assertAlmostEqual(gain["integrated_mAh"], 470 * 2.75 / 3600, places=6)

    def test_reported_full_before_termination_with_enable_still_set(self):
        rows = cycle()
        for i, row in enumerate(rows):
            row["battery"].update(status="Full", capacity="100", voltage_now="4375000",
                                  current_now="492000" if i < 18 else "0")
            row["gauge_snapshot"].update(soc=100)
            if i >= 16:
                row.update(status_before=0x45, enable_before=1)
                row["pmic"].update({"1006": 0x45, "1042": 1})
        self.assertIsNone(analyze(trace(*rows[:16])))
        result = analyze(trace(*rows))
        self.assertEqual(result["termination_s"], 8)
        self.assertIsNone(result["disable_delay_s"])
        self.assertEqual(result["last_taper_s"], 1)

    def test_threshold_stop_or_recording_end(self):
        rows = cycle()[:16]
        self.assertIsNone(analyze(trace(*rows)))
        rows[-1].update(enable_before=0)
        rows[-1]["pmic"]["1042"] = 0
        self.assertIsNone(analyze(trace(*rows)))

    def test_transition_is_not_steady_taper(self):
        rows = cycle()
        rows[15].update(status_before=3, state_changed=True)
        self.assertEqual(analyze(trace(*rows))["last_taper_s"], 0)
        rows[16].update(status_before=4, state_changed=True)
        self.assertEqual(analyze(trace(*rows))["termination_s"], 8)
        rows[16].update(status_before=0x45, enable_changed=True)
        rows[16]["pmic"].update({"1006": 0x47, "1042": 0})
        rows = rows[:17]
        self.assertEqual(analyze(trace(*rows))["disable_delay_s"], 0)

    def test_transition_with_same_state_code_breaks_taper(self):
        rows = cycle()
        rows[15].update(status_before=0x84, state_changed=True)
        self.assertEqual(analyze(trace(*rows))["last_taper_s"], 0)

    def test_bad_voltage_is_not_a_crossing(self):
        for value in ("5001000", "4359001", "0"):
            rows = cycle()
            rows[10]["battery"]["voltage_now"] = value
            with self.subTest(value=value), self.assertRaisesRegex(ValueError, "voltage"):
                analyze(trace(*rows))

    def test_no_extrapolation(self):
        rows = cycle()
        for row in rows[10:16]:
            row["battery"]["voltage_now"] = "4358000"
        self.assertIsNone(analyze(trace(*rows))["from_4359_mv"])
        rows = cycle()
        rows[10]["gauge_snapshot"] = None
        gain = analyze(trace(*rows))["from_4359_mv"]
        self.assertIsNone(gain["remaining_mAh"])
        self.assertEqual(gain["duration_s"], 3)
        self.assertIsNone(analyze(trace(*rows[:17]))["disable_delay_s"])

    def test_supply_or_timing_breaks_rejected(self):
        for field in ("detach", "gap", "policy", "setting", "selector"):
            rows = cycle()
            if field == "detach":
                rows[13]["input_context"]["detection_after"]["plugged"] = False
            if field == "gap":
                rows[13]["boottime_ns"] += 100000000
            if field == "policy":
                rows[13]["battery"]["charge_control_end_threshold"] = "80"
            if field == "setting":
                rows[13]["pmic"]["1070"] += 1
            if field == "selector":
                rows[13]["pmic"]["1061"] = 42
            with self.subTest(field=field), self.assertRaises(ValueError):
                analyze(trace(*rows))


if __name__ == "__main__":
    unittest.main()
