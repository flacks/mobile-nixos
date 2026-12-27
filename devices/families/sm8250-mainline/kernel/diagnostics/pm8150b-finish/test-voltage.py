"""Synthetic captures for the offline PD finish comparison."""

import runpy
import unittest
from pathlib import Path

trial = runpy.run_path(str(Path(__file__).with_name("voltage.py")))
compare = trial["compare"]
shared = runpy.run_path(str(trial["TOOLS"] / "test-report-pm8150b-charge.py"))
trace = shared["trace"]


def phase(start=0, rate=1000, size=11):
    for index in range(size):
        row = shared["port_row"]((start + index) / 2, 2, 1500000, 3000000, "C PD [PD_PPS]")
        row["battery"].update(current_now=str((rate - 30) * 1000), voltage_now="4290000")
        row["pmic"].update({"1061": rate // 50, "1070": 80, "1340": 0})
        row["charger"]["health"] = "Good"
        context = row["input_context"]
        for key in ("detection_before", "detection_after"):
            context[key].update(limit_ua=1500000, input_suspended=False)
        context.update(source_changed=False, detection_changed=False)
        raw = (35500 if rate == 1000 else 35300).to_bytes(2, "little") + bytes(2)
        row.update(
            state_changed=False,
            enable_changed=False,
            fg_raw=raw.hex(),
            fg_shadow=raw.hex(),
            fg=trial["decode"](raw, raw),
        )
        yield row


class VoltageComparison(unittest.TestCase):
    def test_steps(self):
        rows = [*phase(), *phase(11, 500)]
        result = compare(trace(*rows))
        self.assertEqual(result["attachment"], "continuous")
        for rate in (1000, 500):
            self.assertEqual(result["battery_limit_ma"][rate]["samples"], 1)
        difference = rows[10]["fg"]["voltage_uv"] - rows[-1]["fg"]["voltage_uv"]
        self.assertEqual(result["matched"]["median_reduction_mv"], difference / 1000)

    def test_equal_weight_per_level(self):
        points = {
            1000: [(970000, 4290000, 45000)] * 21 + [(970000, 4300000, 40000)],
            500: [(470000, 4290000, 21000), (470000, 4300000, 22000)],
        }
        self.assertEqual(trial["matched"](points)["median_reduction_mv"], 21)

    def test_no_extrapolation(self):
        rows = [*phase(), *phase(11, 500)]
        rows[-1]["battery"]["voltage_now"] = "4289000"
        self.assertIsNone(compare(trace(*rows))["matched"])

    def test_transitions_and_other_sources_do_not_count(self):
        for field, key, value in [
            ("pmic", "1042", 0),
            ("pmic", "1006", 5),
            ("pmic", "1070", 81),
            ("pmic", "1340", 1),
            ("charger", "input_current_limit", "900000"),
            ("charger", "health", "Unknown"),
            ("battery", "current_now", "500000"),
            ("input_context", "source_changed", True),
            ("input_context", "detection_changed", True),
            ("source", "voltage_max", "9000000"),
            ("source", "usb_type", "[C] PD"),
            ("source", "online", "0"),
            ("source", "current_max", "1500000"),
        ]:
            with self.subTest(field=field, key=key):
                rows = list(phase())
                row = rows[-1]
                group = row["input_context"] if field == "source" else row
                group[field][key] = value
                if key == "1006":
                    row["status_before"] = value
                with self.assertRaisesRegex(ValueError, "no settled"):
                    compare(trace(*rows))

    def test_restarts_settling(self):
        rows = list(phase(size=19))
        rows[9]["state_changed"] = True
        with self.assertRaisesRegex(ValueError, "no settled"):
            compare(trace(*rows))

    def test_no_comparison_across_detach_or_unknown(self):
        for detached in (True, False):
            rows = [*phase(), *phase(11, 500, 15)]
            for key in ("detection_before", "detection_after"):
                if detached:
                    rows[11]["input_context"][key]["plugged"] = False
                else:
                    rows[11]["input_context"].pop(key)
            with self.assertRaisesRegex(ValueError, "cannot match"):
                compare(trace(*rows))

    def test_old_recording_preserves_uncertainty(self):
        rows = list(phase())
        for row in rows:
            row["input_context"].pop("detection_before")
            row["input_context"].pop("detection_after")
        result = compare(trace(*rows))
        self.assertEqual(result["attachment"], "unknown")
        self.assertIsNone(result["matched"])

    def test_inconsistent_rows_during_transition(self):
        for key, value in [("1061", 21), ("1070", 79)]:
            with self.subTest(key=key):
                rows = [*phase(), *phase(11, 500, 15)]
                rows[11]["pmic"][key] = value
                with self.assertRaises(ValueError):
                    compare(trace(*rows))
        rows = [*phase(), *phase(11, 500, 15)]
        rows[11]["input_context"]["source_changed"] = True
        with self.assertRaisesRegex(ValueError, "source changed"):
            compare(trace(*rows))

    def test_reject_reverse_step(self):
        with self.assertRaisesRegex(ValueError, "downward"):
            compare(trace(*phase(0, 500), *phase(11)))

    def test_skip_reported_shadow_miss_without_removing_sample(self):
        rows = [*phase(size=13), *phase(13, 500)]
        rows[11].update(fg_shadow="008b0000", fg=None)
        result = compare(trace(*rows))
        self.assertEqual(result["samples"], 24)
        self.assertEqual(result["unavailable_in_band"], {1000: 1})
        self.assertEqual(result["battery_limit_ma"][1000]["samples"], 2)
        self.assertEqual(result["matched"]["levels"], 1)
        rows[11]["input_context"]["detection_after"]["plugged"] = False
        with self.assertRaisesRegex(ValueError, "supply change"):
            compare(trace(*rows))

    def test_missing_shadow_is_not_a_valid_pair(self):
        rows = list(phase())
        rows[-1].update(fg_shadow="008b0000", fg=None)
        with self.assertRaisesRegex(ValueError, "no settled"):
            compare(trace(*rows))
        rows[-1]["fg_shadow"] = "00"
        with self.assertRaisesRegex(ValueError, "inconsistent"):
            compare(trace(*rows))

    def test_reject_corrupt_gauge(self):
        for key, val in [("fg_raw", "00"), ("fg_shadow", "00000000"), ("fg", None)]:
            with self.subTest(key=key):
                rows = list(phase())
                rows[-1][key] = val
                with self.assertRaisesRegex(ValueError, "gauge"):
                    compare(trace(*rows))

    def test_broken_time_policy_and_capture(self):
        rows = list(phase())
        with self.assertRaisesRegex(ValueError, "complete"):
            compare(trace(*rows)[:-1])
        rows[-1]["boottime_ns"] += 100_000_000
        with self.assertRaisesRegex(ValueError, "gap"):
            compare(trace(*rows))
        rows[-1]["battery"]["charge_control_end_threshold"] = "100"
        with self.assertRaisesRegex(ValueError, "segment"):
            compare(trace(*rows))


if __name__ == "__main__":
    unittest.main()
