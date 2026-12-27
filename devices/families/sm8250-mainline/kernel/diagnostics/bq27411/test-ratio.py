"""Replay the BQ27411 charge ratio without inferring capacity or health."""

import runpy
import unittest
from pathlib import Path

here = Path(__file__).resolve().parent
fixtures = runpy.run_path(str(here.parents[2] / "tools" / "test-report-pm8150b-charge.py"))
row = fixtures["ReportTests"].gauge_row
trace = fixtures["trace"]
analyze = runpy.run_path(str(here / "ratio.py"))["analyze"]


def repeated(start, soc, remaining, count=5, full=3810):
    return [row((start + i) / 2, soc, 492000, remaining * 1000, (remaining + 100) * 1000, full * 1000)
            for i in range(count)]


class RatioTests(unittest.TestCase):
    def test_no_common_rounding_even_with_one_mAh_of_slack(self):
        rows = repeated(0, 82, 3111) + repeated(5, 82, 3155)
        result, = analyze(trace(*rows))
        self.assertEqual(result["stable_samples"], 2)
        bounds = result["stable_with_1mAh"]
        self.assertFalse(bounds["compatible"])
        self.assertEqual((bounds["lower_s"], bounds["upper_s"]), (1, 3.5))
        self.assertEqual(bounds["mismatches"], dict(floor=1, nearest=1, ceil=1))

    def test_equal_bounds_conflict_and_strict_ceiling(self):
        rows = repeated(0, 80, 805, full=1000) + repeated(5, 81, 805, full=1000)
        result, = analyze(trace(*rows))
        self.assertFalse(result["all_exact"]["compatible"])
        self.assertEqual(result["all_exact"]["lower"], "1/2")
        self.assertEqual(result["all_exact"]["upper"], "1/2")
        self.assertTrue(result["stable_with_1mAh"]["compatible"])
        result, = analyze(trace(*repeated(0, 81, 800, full=1000)))
        self.assertEqual(result["all_exact"]["mismatches"]["ceil"], 5)
        self.assertFalse(result["all_exact"]["compatible"])

    def test_half_up_uses_remaining(self):
        result, = analyze(trace(*repeated(0, 81, 805, full=1000)))
        self.assertEqual(result["stable_exact"]["mismatches"], dict(floor=1, nearest=0, ceil=0))

    def test_only_nonoverlapping_two_hz_samples(self):
        for gap, duration, expected in [(399, 10, 0), (400, 10, 1), (600, 10, 1),
                                        (601, 10, 0), (400, 500, 0)]:
            rows = repeated(0, 80, 3048)
            rows[2]["duration_ns"] = duration * 1_000_000
            for r in rows[3:]:
                r["boottime_ns"] += (gap - 500) * 1_000_000
            result, = analyze(trace(*rows))
            self.assertEqual(result["stable_samples"], expected)

    def test_zero_and_capped_100(self):
        rows = repeated(0, 0, 0) + repeated(5, 100, 3825)
        result, = analyze(trace(*rows))
        for group in ("all_exact", "stable_with_1mAh"):
            self.assertTrue(result[group]["compatible"])
            self.assertEqual(result[group]["mismatches"], dict(floor=0, nearest=0, ceil=0))

    def test_skip_missing_and_stale_and_split_gaps(self):
        rows = repeated(0, 80, 3048, 10)
        rows[2]["gauge_snapshot"] = None
        rows[5]["battery"]["capacity"] = "79"
        rows.extend(repeated(14, 80, 3048, 4))
        result = analyze(trace(*rows))
        self.assertEqual([r["samples"] for r in result], [9, 4])
        self.assertEqual(result[0]["cached_disagreements"], 1)
        self.assertEqual(result[0]["unavailable"], 1)
        for r in result:
            self.assertIsNone(r["stable_with_1mAh"])
        self.assertIsNone(analyze(trace(fixtures["sample"](0, 80)))[0]["all_exact"])

    def test_absent_and_null_have_no_bounds(self):
        rows = repeated(0, 80, 3048)
        for r in rows:
            r["gauge_snapshot"] = None
        for records in (rows, [fixtures["sample"](0, 80)]):
            result, = analyze(trace(*records))
            self.assertEqual(result["unavailable"], len(records))
            self.assertEqual(result["samples"], 0)
            self.assertIsNone(result["all_exact"])
            self.assertIsNone(result["stable_exact"])

    def test_invalid_or_incomplete(self):
        rows = repeated(0, 80, 3048)
        with self.assertRaises(ValueError):
            analyze(trace(*rows)[:-1])
        for value in (0, 1000, True, -1):
            rows[0]["gauge_snapshot"]["full_uah"] = value
            with self.assertRaises(ValueError):
                analyze(trace(*rows))


if __name__ == "__main__":
    unittest.main()
