"""Offline checks of changes in measured remaining charge versus signed current."""

import runpy
import unittest
from pathlib import Path

here = Path(__file__).resolve().parent
fixtures = runpy.run_path(str(here.parents[2] / "tools" / "test-report-pm8150b-charge.py"))
row = fixtures["ReportTests"].gauge_row
trace = fixtures["trace"]
analyze = runpy.run_path(str(here / "correction.py"))["analyze"]


class CorrectionTests(unittest.TestCase):
    def test_many_small_steps_and_a_return(self):
        rows = [row(i / 2, 84 + i // 4, 492000, 3219000 + 1000 * i, 3219000, 3810000)
                for i in range(11)]
        rows.extend(row(5 + i / 2, 86 - i // 4, 0, 3229000 - i * 1000, 3219000, 3810000)
                    for i in range(1, 11))
        result, = analyze(trace(*rows))
        self.assertEqual(result["fresh_soc"], [86, 84])
        self.assertEqual(result["remaining_mAh"], -10)
        self.assertEqual(result["start_s"], 5)
        self.assertEqual(result["end_s"], 10)
        self.assertEqual(result["full_mAh"], 0)
        self.assertAlmostEqual(result["integrated_mAh"], 492 * .25 / 3600, places=6)
        self.assertAlmostEqual(result["difference_mAh"], -10 - 492 * .25 / 3600, places=6)

    def test_gradual_percentage_rise_followed_by_plateau(self):
        # Synthetic 2 Hz readings with a fixed full charge estimate. A long
        # plateau after the rise should not dilute the measured discrepancy.
        rows = []
        for i in range(720):
            step = min(i, 579)
            remaining = (3219 + 587 * step // 579) * 1000
            rows.append(row(i / 2, 84 + 16 * step // 579, 492000,
                            remaining, remaining, 3810000))
        result, = analyze(trace(*rows))
        self.assertEqual(result["fresh_soc"], [84, 100])
        self.assertEqual((result["start_s"], result["end_s"]), (0, 289.5))
        self.assertEqual(result["remaining_mAh"], 587)
        self.assertEqual(result["integrated_mAh"], 39.565)
        self.assertEqual(result["difference_mAh"], 547.435)

    def test_sign_and_missing_snapshot(self):
        rows = [row(t, 80, c, 2400000, 2600000) for t, c in
                ((0, 0), (.2, -450000), (.7, -450000), (1.5, -450000), (2, 0))]
        for i in (0, 2, 4):
            rows[i]["gauge_snapshot"] = None
        rows[3]["gauge_snapshot"].update(remaining_uah=2402000, full_uah=3100000)
        result, = analyze(trace(*rows))
        self.assertEqual((result["start_s"], result["end_s"]), (.2, 1.5))
        self.assertEqual(result["integrated_mAh"], -.1625)
        self.assertEqual(result["difference_mAh"], 2.1625)
        self.assertEqual(result["full_mAh"], 100)

    def test_skip_gaps_and_singletons(self):
        rows = [row(i, 75, 0, 2000000 + int(i * 1000), 2000000) for i in (0, .5, 3, 4)]
        rows[-1]["battery"]["charge_control_end_threshold"] = "80"
        self.assertEqual([r and r["remaining_mAh"] for r in analyze(trace(*rows))],
                         [.5, None, None])
        self.assertEqual(analyze(trace(fixtures["sample"](0, 79))), [None])

    def test_reject_truncated_and_invalid_counters(self):
        a = row(0, 80, 0, 2400000, 2600000)
        with self.assertRaises(ValueError):
            analyze(trace(a)[:-1])
        a["gauge_snapshot"]["remaining_uah"] = -1
        with self.assertRaises(ValueError):
            analyze(trace(a))


if __name__ == "__main__":
    unittest.main()
