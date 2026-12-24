"""Exercise the read-only observer against fake regmap and power supply files."""

import contextlib
import io
import json
from pathlib import Path
import runpy
import sys
import tempfile
import unittest
from unittest.mock import patch


observe = runpy.run_path(str(Path(__file__).with_name("observe-pm8150b-charge.py")))


class ObserverTest(unittest.TestCase):
    def test_shadow_and_sign(self):
        decode = observe["fuel_gauge"]
        raw = bytes.fromhex("0080feff")
        self.assertIsNone(decode(raw, bytes.fromhex("0080fcff")))
        self.assertEqual(decode(raw, raw), {"voltage_uv": 3999989, "current_ua": -976})
        self.assertEqual(decode(bytes.fromhex("00800200"), bytes.fromhex("00800200"))["current_ua"], 976)

    def test_register_address(self):
        with tempfile.TemporaryFile() as stream:
            stream.seek(9 * 0x1006)
            stream.write(b"1006: 45\n1008: 00\n")
            stream.flush()
            self.assertEqual(observe["register"](stream.fileno(), 0x1006), 0x45)
            for addr in (0x1007, 0x1008):
                with self.assertRaises(ValueError):
                    observe["register"](stream.fileno(), addr)

    def test_transition(self):
        sample = observe["sample"]
        for before in (0x03, 0x45):
            status = iter((before, 0x45))

            def read(fd, addr):
                return next(status) if addr == 0x1006 else 0

            with patch.dict(sample.__globals__, register=read, properties=lambda *a: {}):
                row = sample(None)
            self.assertEqual(row["state_changed"], before != 0x45)
            self.assertEqual(row["pmic"]["1006"], 0x45)

    def test_charge_telemetry(self):
        sample = observe["sample"]
        with patch.dict(sample.__globals__, register=lambda *a: 0,
                        properties=lambda dev, fields: dict.fromkeys(fields)):
            keys = sample(None)["battery"].keys()
        self.assertTrue({"capacity_level", "charge_full", "capacity", "charge_now"} <= keys)

    def test_enable_transition(self):
        sample = observe["sample"]
        enable = iter([1, 0])
        with patch.dict(sample.__globals__, register=lambda f, a: next(enable) if a == 0x1042 else 0x45,
                        properties=lambda *a: {}):
            row = sample(None)
        self.assertFalse(row["state_changed"])
        self.assertTrue(row["enable_changed"])
        self.assertEqual(row["enable_before"], 1)
        self.assertEqual(row["pmic"]["1042"], 0)

    def test_window(self):
        # Include an ordinary disabled interval before the first termination.
        def capture(pairs, limit=8, tail=None):
            def read(_fd, a):
                return 0
            rows = iter({"status_before": a, "pmic": {"1006": b}} for a, b in pairs)
            output = io.StringIO()
            args = ["observe", "--samples", str(limit)]
            if tail is not None:
                args += ["--post-termination", str(tail)]
            with tempfile.TemporaryDirectory() as d:
                regmap = Path(d)
                (regmap / "registers").touch()
                with patch.dict(observe["main"].__globals__, REGMAP=regmap, verify_device=lambda: None,
                                register=read, sample=lambda *a, **kw: next(rows)), \
                        patch("time.sleep"), patch.object(sys, "argv", args), contextlib.redirect_stdout(output):
                    observe["main"]()
            first, *samples, complete = map(json.loads, output.getvalue().splitlines())
            self.assertEqual(first["event"], "start")
            self.assertEqual(complete, {"event": "complete", "samples": len(samples)})
            return len(samples)

        for trigger in [(3, 0x45), (5, 0x47), (0x45, 0x45)]:
            seq = [(0x47, 0x47), (3, 3), trigger, (5, 5)] + [(0x47, 0x47)] * 4
            self.assertEqual(capture(seq, tail=2), 5)
            self.assertEqual(capture(seq, tail=0), 3)
            self.assertEqual(capture(seq, tail=8), 8)
            self.assertEqual(capture(seq), 8)
        self.assertEqual(capture([(3, 3)] * 8, tail=2), 8)

    def test_identity_and_bounds(self):
        for arg, count in (("--samples", "0"), ("--samples", "3601"),
                           ("--post-termination", "-1"), ("--post-termination", "3601")):
            with patch.object(sys, "argv", ["observe", arg, count]), \
                 contextlib.redirect_stderr(io.StringIO()), self.assertRaises(SystemExit):
                observe["main"]()
        with patch.object(Path, "read_bytes", return_value=b"oneplus,other\x00qcom,sm8250\x00"):
            with self.assertRaisesRegex(ValueError, "OnePlus 8"):
                observe["verify_device"]()

    def test_optional_input_context(self):
        sample = observe["sample"]
        with tempfile.TemporaryDirectory() as name:
            root = Path(name)
            sensor = root / "iio:device7"
            sensor.mkdir()
            therm = sensor / "in_temp_charging_skin_therm_input"
            therm.write_text("38906\n")
            (sensor / "in_temp_skin_therm_input").write_text("28000\n")
            port = root / "tcpm-source-psy-test"
            port.mkdir()
            fields = {"online": "1", "usb_type": "C [PD] PD_PPS",
                      "voltage_now": "5000000", "current_max": "3000000"}
            for field, value in fields.items():
                (port / field).write_text(value + "\n")
            read = observe["properties"]
            with patch.dict(sample.__globals__, SUPPLIES=root, IIO=root,
                            register=lambda *a: 3,
                            properties=lambda p, keys: read(p, keys) if p == port else {}):
                self.assertNotIn("input_context", sample(None))
                context = sample(None, input_context=True)["input_context"]
                self.assertEqual(context["charging_skin_mc"], 38906)
                self.assertEqual(context["source"], fields)
                self.assertFalse(context["source_changed"])
                (port / "current_max").unlink()
                context = sample(None, input_context=True)["input_context"]
                self.assertIsNone(context["source"])
                self.assertIsNone(context["source_changed"])
                self.assertEqual(context["charging_skin_mc"], 38906)
                (port / "current_max").write_text("3000000\n")
                therm.write_text("invalid\n")
                context = sample(None, input_context=True)["input_context"]
                self.assertIsNone(context["charging_skin_mc"])
                self.assertEqual(context["source"], fields)
                therm.unlink()
                (root / "tcpm-source-psy-other").mkdir()
                context = sample(None, input_context=True)["input_context"]
                self.assertIsNone(context["source"])
                self.assertIsNone(context["charging_skin_mc"])

    def test_source_transition(self):
        sample = observe["sample"]
        before = {"current_max": "3000000"}
        for after in ({"current_max": "1500000"}, None):
            with patch.dict(sample.__globals__, register=lambda *a: 3,
                            properties=lambda *a: {}, charging_skin=lambda: None,
                            source_contract=iter([before, after]).__next__):
                row = sample(None, input_context=True)
                self.assertFalse(row["state_changed"])
                self.assertTrue(row["input_context"]["source_changed"])
                self.assertIsNone(row["input_context"]["source"])

    def test_read_only(self):
        main = observe["main"]
        with tempfile.TemporaryDirectory() as name:
            root = Path(name)
            regs = root / "registers"
            rows = b"".join(f"{i:04x}: 00\n".encode() for i in range(0x41aa))
            regs.write_bytes(rows)
            output = io.StringIO()
            with patch.dict(main.__globals__, REGMAP=root, verify_device=lambda: None,
                            properties=lambda *a: {}), patch.object(sys, "argv", ["observe"]), \
                 contextlib.redirect_stdout(output):
                main()
            first, sample, last = map(json.loads, output.getvalue().splitlines())
            self.assertEqual(first["event"], "start")
            self.assertFalse(sample["state_changed"])
            self.assertEqual(last, {"event": "complete", "samples": 1})
            self.assertEqual(regs.read_bytes(), rows)


if __name__ == "__main__":
    unittest.main()
