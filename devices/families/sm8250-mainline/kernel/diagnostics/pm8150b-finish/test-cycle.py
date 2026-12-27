"""Tests for a complete two-stop PD finish recording."""

import runpy
import unittest
from pathlib import Path

fixtures = runpy.run_path(str(Path(__file__).with_name("test-voltage.py")))
trace = fixtures["trace"]
phase = fixtures["phase"]
analyze = runpy.run_path(str(Path(__file__).with_name("cycle.py")))["analyze"]


def interval(start, count, percent, *, rate=500, limit=1500000, charging=True, online=True):
    for row in phase(start, rate, count):
        status = 3 if charging else 0x47
        row.update(status_before=status, enable_before=int(charging))
        row["pmic"].update({"1042": int(charging), "1006": status,
                            "1007": 8, "1340": int(not online)})
        row["battery"]["capacity"] = str(percent)
        if not charging:
            row["battery"]["current_now"] = "-300000"
        row["charger"].update(online=str(int(online)), input_current_limit=str(limit))
        for key in ("detection_before", "detection_after"):
            row["input_context"][key].update(limit_ua=limit, input_suspended=not online)
        yield row


def cycle(warm=False):
    rows = []

    def add(*args, **kwargs):
        rows.extend(interval(len(rows), *args, **kwargs))

    add(12, 77, rate=1000)
    rows[-1]["battery"]["voltage_now"] = "4340000"
    add(10, 77, charging=False, online=False)
    add(15, 78)
    add(12, 79)
    for number in range(2):
        add(20, 80, charging=False, online=False, limit=900000)
        add(20, 79, charging=False, limit=900000)
        if number:
            break
        for percent in (78, 77, 76, 75):
            add(10, percent, charging=False, limit=900000)
        if warm:
            add(20, 75, limit=900000)
        add(10, 76 if warm else 75, charging=False, online=False)
        for percent in (76 if warm else 75, 77, 78, 79):
            add(12, percent)
    return rows


class CycleTests(unittest.TestCase):
    def test_cool_and_warm_restart(self):
        for warm in (False, True):
            rows = cycle(warm)
            # The shutdown can fall between the gauge and final enable reads.
            rows[49].update(enable_before=1, status_before=3, enable_changed=True, state_changed=True)
            rows[49]["battery"]["capacity"] = "79"
            with self.subTest(warm=warm):
                result = analyze(trace(*rows))
                self.assertEqual(result["stage"], "second hold")
                self.assertEqual(result["restart"]["input_ma"], 900 if warm else 1500)
                self.assertEqual(result["restart"]["percent"], 75)
                self.assertLess(result["first_hold"]["integrated_mAh"], 0)
                self.assertGreater(result["recharge"]["integrated_mAh"], 0)

    def test_partial_traces(self):
        for count, stage in [(12, "initial charge"), (49, "lower step"),
                             (54, "first stop"), (129, "first hold"),
                             (145, "restart"), (201, "second stop")]:
            with self.subTest(count=count):
                self.assertEqual(analyze(trace(*cycle()[:count]))["stage"], stage)

    def test_disabled_selector_does_not_prove_lower_step(self):
        rows = cycle()
        for row in rows[22:49]:
            row["pmic"]["1061"] = 20
        self.assertEqual(analyze(trace(*rows[:129]))["stage"], "initial charge")
        rows = cycle()
        rows[11]["battery"]["voltage_now"] = "4339000"
        self.assertEqual(analyze(trace(*rows))["stage"], "initial charge")

    def test_no_recharge_evidence(self):
        rows = cycle()
        for row in rows[139:187]:
            row["battery"]["current_now"] = "-12000"
        self.assertEqual(analyze(trace(*rows))["stage"], "restart")
        rows = cycle()
        for row in rows[-20:]:
            row["battery"]["current_now"] = "150000"
        self.assertEqual(analyze(trace(*rows))["stage"], "second stop")

    def test_charge_lost_only_during_transition(self):
        rows = cycle()
        for r in rows[49:129]:
            r["battery"]["current_now"] = "0"
        with self.assertRaisesRegex(ValueError, "discharge"):
            analyze(trace(*rows))

    def test_selector_and_restart_edges(self):
        rows = cycle()
        for r in rows[131:140]:
            r["battery"]["capacity"] = "76"
        self.assertEqual(analyze(trace(*rows))["stage"], "second hold")
        for fault in ("warm rebound", "unexplained pause", "no cooling guard", "no finish guard"):
            rows = cycle(True)
            if fault == "warm rebound":
                for r in rows[119:149]:
                    r["battery"]["capacity"] = "76"
                rows[120]["battery"]["capacity"] = "75"
            elif fault == "unexplained pause":
                rows[168:178] = interval(168, 10, 77, charging=False)
            elif fault == "no cooling guard":
                rows[149:159] = interval(149, 10, 76)
            elif fault == "no finish guard":
                rows[12:22] = interval(12, 10, 77)
            with self.subTest(fault=fault), self.assertRaises(ValueError):
                analyze(trace(*rows))

    def test_faults_discontinuities_and_early_restart(self):
        for error in ("early", "before", "after", "replug", "role", "missing", "policy",
                      "fcc", "float", "thermal", "gap", "rebound", "short transition"):
            rows = cycle()
            if error == "early":
                for row in rows[119:140]:
                    row["battery"]["capacity"] = "76"
            elif error == "before":
                rows[49].update(status_before=0x45, enable_before=1)
            elif error == "after":
                rows[186]["pmic"]["1006"] = 0x45
            elif error == "replug":
                rows[100]["input_context"]["detection_before"]["plugged"] = False
            elif error == "role":
                rows[105]["input_context"]["source_changed"] = True
            elif error == "missing":
                rows[105]["input_context"]["source"] = None
            elif error == "policy":
                rows[67]["battery"]["charge_control_start_threshold"] = "74"
            elif error == "fcc":
                rows[143]["pmic"]["1061"] = 20
            elif error == "float":
                rows[45]["pmic"]["1070"] = 81
            elif error == "thermal":
                rows[101]["pmic"]["1007"] |= 2
            elif error == "gap":
                rows[119]["boottime_ns"] += 100000000
            elif error == "rebound":
                rows[-1]["pmic"]["1042"] = 1
            elif error == "short transition":
                rows[129:137] = interval(129, 8, 75, charging=False, limit=900000)
            with self.subTest(error=error), self.assertRaises(ValueError):
                analyze(trace(*rows))


if __name__ == "__main__":
    unittest.main()
