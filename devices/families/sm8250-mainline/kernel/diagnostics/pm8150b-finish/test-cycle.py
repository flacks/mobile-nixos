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
            rows[49]["input_context"].update(
                detection_before=rows[48]["input_context"]["detection_after"].copy(),
                detection_changed=True)
            rows[49]["battery"]["capacity"] = "79"
            with self.subTest(warm=warm):
                result = analyze(trace(*rows))
                self.assertEqual(result["stage"], "second hold")
                self.assertEqual(result["restart"]["input_ma"], 900 if warm else 1500)
                self.assertEqual(result["restart"]["percent"], 75)
                self.assertLess(result["first_hold"]["integrated_mAh"], 0)
                self.assertGreater(result["recharge"]["integrated_mAh"], 0)

    def test_pause_must_be_consistent_inside_each_transition(self):
        for i in (15, 53, 132, 191):
            for fault in ("pulse", "input", "limit", "online", "state", "suspend", "sysfs"):
                rows = cycle()
                row = rows[i]
                if fault == "pulse":
                    row.update(enable_before=1, enable_changed=True, status_before=3, state_changed=True)
                elif fault in ("input", "limit"):
                    for key in ("detection_before", "detection_after"):
                        detect = row["input_context"][key]
                        if fault == "input":
                            detect["input_suspended"] = False
                        else:
                            detect["limit_ua"] = 500000
                elif fault == "online":
                    row["charger"]["online"] = "1"
                elif fault == "state":
                    row["status_before"] = row["pmic"]["1006"] = 3
                elif fault == "suspend":
                    row["pmic"]["1340"] = 0
                else:
                    row["charger"]["input_current_limit"] = "500000"
                for mode in (False, True):
                    with self.subTest(i=i, fault=fault, threshold=mode), self.assertRaises(ValueError):
                        analyze(trace(*rows), threshold_only=mode)

    def test_cutoff_and_release_can_land_inside_a_read(self):
        rows = cycle()
        # Last enabled read on the first rise, before the old online state clears.
        rows[12].update(enable_before=1, enable_changed=True, status_before=3, state_changed=True)
        rows[12]["charger"]["online"] = "1"
        # The first restart read can still report the old 900 mA limit in sysfs.
        rows[129]["charger"].update(online="1", input_current_limit="900000")
        for i in (12, 49, 129, 187):
            ctx = rows[i]["input_context"]
            ctx.update(detection_before=rows[i - 1]["input_context"]["detection_after"].copy(),
                       detection_changed=True)
        for i in (22, 139):
            rows[i].update(enable_before=0, enable_changed=True)
            rows[i]["status_before"] = rows[i]["pmic"]["1006"] = 0x47
            ctx = rows[i]["input_context"]
            ctx.update(detection_before=rows[i - 1]["input_context"]["detection_after"].copy(),
                       detection_changed=True)
        for mode in (False, True):
            result = analyze(trace(*rows), threshold_only=mode)
            self.assertEqual(result["stage"], "second hold")
            self.assertEqual(result["restart"]["admission_s"], 64.5)

    def test_limit_write_can_follow_suspension_inside_first_read(self):
        rows = cycle()
        ctx = rows[129]["input_context"]
        ctx["detection_before"]["limit_ua"] = 900000
        ctx["detection_changed"] = True
        for mode in (False, True):
            self.assertEqual(analyze(trace(*rows), threshold_only=mode)["stage"], "second hold")

    def test_new_limit_cannot_precede_charge_cutoff(self):
        rows = cycle()
        rows[49].update(enable_before=1, enable_changed=True)
        for mode in (False, True):
            with self.subTest(threshold=mode), self.assertRaises(ValueError):
                analyze(trace(*rows), threshold_only=mode)

    def test_release_requires_stable_limits(self):
        for i in (22, 69, 139, 207):
            for key in ("detection_before", "detection_after", "both"):
                rows = cycle()
                ctx = rows[i]["input_context"]
                for side in ("detection_before", "detection_after"):
                    if key in (side, "both"):
                        ctx[side]["limit_ua"] = 900000 if i in (22, 139) else 1500000
                ctx["detection_changed"] = key != "both"
                for mode in (False, True):
                    with self.subTest(i=i, key=key, threshold=mode), self.assertRaises(ValueError):
                        analyze(trace(*rows), threshold_only=mode)

    def test_guard_cannot_authorize_an_unexpected_input_limit(self):
        rows = cycle(warm=True)
        rows[149:159] = interval(149, 10, 76, charging=False, online=False, limit=3000000)
        rows[159:169] = interval(159, 10, 76, limit=3000000)
        rows[169:179] = interval(169, 10, 76, charging=False, online=False)
        for mode in (False, True):
            with self.subTest(threshold=mode), self.assertRaises(ValueError):
                analyze(trace(*rows), threshold_only=mode)

    def test_warm_restart_keeps_input_online(self):
        rows = cycle(warm=True)
        rows[129:130] = interval(129, 1, 75, limit=900000, online=False)
        for mode in (False, True):
            with self.subTest(threshold=mode), self.assertRaises(ValueError):
                analyze(trace(*rows), threshold_only=mode)

    def test_same_pair_at_cutoff_needs_only_the_average_wait(self):
        rows = cycle()
        rows[34:44] = interval(34, 10, 78, charging=False, online=False, limit=900000)
        rows[44:49] = interval(44, 5, 79, limit=900000)
        rows[59:69] = interval(59, 10, 80, charging=False, limit=900000)
        for mode in (False, True):
            self.assertEqual(analyze(trace(*rows), threshold_only=mode)["stage"], "second hold")
        rows[57:59] = interval(57, 2, 80, charging=False, limit=900000)
        for mode in (False, True):
            with self.subTest(threshold=mode), self.assertRaises(ValueError):
                analyze(trace(*rows), threshold_only=mode)

    def test_two_waits_before_usb_hold_at_each_stop(self):
        for start in (49, 187):
            for missing in (4, 10, 20):
                rows = cycle()
                first = start + 20 - missing
                rows[first:start + 20] = interval(first, missing, 80, charging=False, limit=900000)
                for mode in (False, True):
                    with self.subTest(start=start, missing=missing, threshold=mode), self.assertRaises(ValueError):
                        analyze(trace(*rows), threshold_only=mode)

    def test_interior_activation_must_not_be_counted_as_continuous(self):
        for i in (40, 160):
            rows = cycle()
            rows[i].update(enable_before=0, enable_changed=True)
            for mode in (False, True):
                with self.subTest(i=i, threshold=mode), self.assertRaises(ValueError):
                    analyze(trace(*rows), threshold_only=mode)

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

    def test_threshold_restart_without_a_loaded_crossing(self):
        for rate in (500, 1000):
            # No observed lower step on the rise. Both cases use 500 mA while off.
            rows = cycle()
            rows[:49] = interval(0, 49, 79, rate=1000)
            rows[48]["battery"]["voltage_now"] = "4339000"
            rows[129:139] = interval(129, 10, 75, rate=rate, charging=False, online=False)
            rows[139:187] = interval(139, 48, 76, rate=rate)
            with self.subTest(rate=rate):
                self.assertEqual(analyze(trace(*rows)), {"stage": "initial charge"})
                result = analyze(trace(*rows), threshold_only=True)
                self.assertEqual(result["scope"], "threshold only")
                self.assertNotIn("finish", result)
                self.assertNotIn("crossing_s", result)
                self.assertEqual(result["stage"], "second hold")
                self.assertEqual(result["restart"]["battery_limit_ma"], rate)
                self.assertEqual(result["restart"]["input_ma"], 1500)
                self.assertGreater(result["recharge"]["integrated_mAh"], 0)

    def test_threshold_direct_restart_and_cooling(self):
        rows = cycle(warm=True)
        result = analyze(trace(*rows), threshold_only=True)
        self.assertEqual(result["stage"], "second hold")
        self.assertEqual(result["restart"]["input_ma"], 900)
        self.assertEqual(result["restart"]["battery_limit_ma"], 500)
        rows[129]["pmic"]["1061"] = 20
        with self.assertRaisesRegex(ValueError, "direct restart"):
            analyze(trace(*rows), threshold_only=True)

    def test_warm_restart_changes_only_battery_limit(self):
        rows = cycle(warm=True)
        rows[:49] = interval(0, 49, 79, rate=1000)
        rows[48]["battery"]["voltage_now"] = "4339000"
        rows[129:139] = interval(129, 10, 75, rate=1000, limit=900000,
                                 charging=False, online=False)
        rows[139:149] = interval(139, 10, 76, rate=1000, limit=900000)
        # After cooling, the input budget increases separately.
        rows[149:159] = interval(149, 10, 76, rate=1000, charging=False, online=False)
        rows[159:207] = interval(159, 48, 79, rate=1000)
        self.assertEqual(analyze(trace(*rows)), {"stage": "initial charge"})
        result = analyze(trace(*rows), threshold_only=True)
        self.assertEqual(result["stage"], "second hold")
        restart = result["restart"]
        self.assertEqual((restart["battery_limit_ma"], restart["input_ma"]), (1000, 900))
        self.assertEqual(restart["time_s"] - restart["admission_s"], 5)

        for fault in ("short", "pulse", "changed selector", "interrupted direct"):
            invalid = rows.copy()
            if fault == "short":
                invalid[137:139] = interval(137, 2, 75, rate=1000, limit=900000)
            elif fault == "pulse":
                invalid[133:134] = interval(133, 1, 75, rate=1000, limit=900000,
                                             charging=False)
            elif fault == "changed selector":
                invalid[133:134] = interval(133, 1, 75, limit=900000,
                                             charging=False, online=False)
            else:
                invalid[129:139] = interval(129, 10, 75, limit=900000,
                                             charging=False, online=False)
                invalid[139:149] = interval(139, 10, 76, limit=900000)
            with self.subTest(fault=fault), self.assertRaises(ValueError):
                analyze(trace(*invalid), threshold_only=True)

    def test_threshold_requires_charge_on_both_rises(self):
        for start, end, stage in [(0, 49, "initial charge"), (139, 187, "restart")]:
            rows = cycle()
            for r in rows[start:end]:
                r["battery"]["current_now"] = "0"
            self.assertEqual(analyze(trace(*rows), threshold_only=True)["stage"], stage)
        rows = cycle()
        rows[:49] = interval(0, 49, 79, rate=1000)
        self.assertEqual(analyze(trace(*rows[:129]), threshold_only=True)["stage"], "first hold")

    def test_threshold_still_checks_attachment_and_admission(self):
        for fault in ("gap", "detached", "early", "pause", "termination", "invalid hold"):
            rows = cycle()
            rows[:49] = interval(0, 49, 79, rate=1000)
            if fault == "gap":
                rows[119]["boottime_ns"] += 100000000
            elif fault == "detached":
                rows[100]["input_context"]["detection_before"]["plugged"] = False
            elif fault == "early":
                for row in rows[119:140]:
                    row["battery"]["capacity"] = "76"
            elif fault == "pause":
                rows[129:137] = interval(129, 8, 75, charging=False, limit=900000)
            elif fault == "termination":
                rows[48]["pmic"]["1006"] = 0x45
            elif fault == "invalid hold":
                rows[110]["pmic"]["1061"] = 20
            with self.subTest(fault=fault), self.assertRaises(ValueError):
                analyze(trace(*rows), threshold_only=True)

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
