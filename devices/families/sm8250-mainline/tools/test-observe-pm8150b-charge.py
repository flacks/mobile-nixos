"""Exercise the read-only observer against fake regmap and power supply files."""

import contextlib
import errno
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
        # Keep the long taper in one capture. A late termination can only
        # shorten this window, even with the largest permitted tail.
        self.assertEqual(capture([(3, 3)] * 12000, limit=12000), 12000)
        seq = [(3, 3)] * 3600 + [(0x45, 0x47)] + [(0x47, 0x47)] * 3600
        self.assertEqual(capture(seq, limit=12000, tail=3600), 7201)

    def test_identity_and_bounds(self):
        for arg, count in (("--samples", "0"), ("--samples", "12001"),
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
                      "voltage_min": "5000000", "voltage_max": "5000000",
                      "voltage_now": "5000000", "current_max": "3000000"}
            for field, value in fields.items():
                (port / field).write_text(value + "\n")
            read = observe["properties"]
            with patch.dict(sample.__globals__, SUPPLIES=root, IIO=root, port_context=lambda: None,
                            gadget_context=lambda: None, register=lambda *a: 3,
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
                            port_context=lambda: None, gadget_context=lambda: None,
                            source_contract=iter([before, after]).__next__):
                row = sample(None, input_context=True)
                self.assertFalse(row["state_changed"])
                self.assertTrue(row["input_context"]["source_changed"])
                self.assertIsNone(row["input_context"]["source"])

    def test_port_identity_is_optional_and_redacted(self):
        port = observe["port_context"]
        with tempfile.TemporaryDirectory() as name:
            root = Path(name)
            partner = root / "port0-partner"
            (root / "port0").mkdir()
            with patch.dict(port.__globals__, TYPEC=root):
                self.assertIsNone(port())
                for key, value in (("power_role", "source [sink]"), ("orientation", "reverse"),
                                   ("power_operation_mode", "default")):
                    (root / "port0" / key).write_text(value)
                partner.mkdir()
                (partner / "supports_usb_power_delivery").write_text("no")
                self.assertEqual(port()["orientation"], "reverse")
                self.assertIsNone(port()["identity_available"])
                identity = partner / "identity"
                identity.mkdir()
                for key in ("id_header", "product"):
                    (identity / key).write_text("0x00000000")
                self.assertFalse(port()["identity_available"])
                (identity / "id_header").write_text("0x12345678")
                self.assertFalse(port()["identity_available"])
                (identity / "product").write_text("0x98765432")
                self.assertTrue(port()["identity_available"])
                self.assertNotIn("12345678", json.dumps(port()))
                self.assertNotIn("98765432", json.dumps(port()))
                for invalid in ("unknown", "-1", "0x123456789"):
                    (identity / "product").write_text(invalid)
                    self.assertIsNone(port()["identity_available"])

    def test_gadget_requires_matching_provider_and_controller(self):
        gadget = observe["gadget_context"]
        with tempfile.TemporaryDirectory() as name:
            root = Path(name)
            current = root / "a600000.usb-usb-current"
            controller = root / "udc" / "a600000.usb"
            (current / "of_node").mkdir(parents=True)
            (current / "device").mkdir()
            controller.mkdir(parents=True)
            (controller / "device").symlink_to(current / "device")
            (controller / "state").write_text("configured")
            (controller / "current_speed").write_text("high-speed")
            (current / "current_max").write_text("500000")
            (current / "of_node" / "phandle").write_bytes(bytes([0, 0, 0, 3]))
            ref = root / "device/of_node/qcom,usb-current-provider"
            ref.parent.mkdir(parents=True)
            with patch.dict(gadget.__globals__, SUPPLIES=root, CHARGER=root, UDC=root / "udc"):
                self.assertIsNone(gadget())
                ref.write_bytes(bytes([0, 0, 0, 4]))
                self.assertIsNone(gadget())
                ref.write_bytes(bytes([0, 0, 0, 3]))
                self.assertEqual(gadget(), dict(current_max_ua=500000, state="configured",
                                                current_speed="high-speed"))
                (current / "current_max").write_text("900001")
                self.assertIsNone(gadget())
                (current / "current_max").write_text("0")
                self.assertEqual(gadget()["current_max_ua"], 0)
                (controller / "device").unlink()
                self.assertIsNone(gadget())

    def test_detection_is_bracketed(self):
        sample = observe["sample"]
        for first, second in ((2, 2), (2, 8), (8, 8)):
            results = iter((first, second))
            def read(_fd, addr):
                return next(results) if addr == 0x1308 else {0x1310: 16, 0x1307: 1}.get(addr, 0)
            with patch.dict(sample.__globals__, register=read, properties=lambda *a: {},
                            source_contract=lambda: {"online": "1"}, port_context=lambda: None,
                            gadget_context=lambda: None):
                self.assertNotIn("input_context", sample(None))
                ctx = sample(None, input_context=True)["input_context"]
                self.assertEqual(ctx["detection_before"]["result"], first)
                self.assertEqual(ctx["detection_after"]["result"], second)
                self.assertEqual(ctx["detection_changed"], first != second)
                self.assertFalse(ctx["source_changed"])

    def test_snapshot(self):
        capture = observe["gauge_snapshot"]
        with tempfile.TemporaryDirectory() as d, patch.dict(capture.__globals__, GAUGE=Path(d)):
            path = Path(d) / "bq27411_capacities"
            with self.assertRaises(FileNotFoundError):
                capture()
            path.write_text("52 2178000 1734000 3348000\n")
            self.assertEqual(capture(), dict(soc=52, nominal_uah=2178000,
                                             remaining_uah=1734000, full_uah=3348000))
            for invalid in ("", "52 0 0", "101 1 2 3", "52 1 -5 3", "52 1 2 0", "52 1 2 3 4"):
                path.write_text(invalid)
                with self.assertRaises(ValueError):
                    capture()
            with patch.object(Path, "read_text", side_effect=OSError(errno.EAGAIN, "changed")) as read:
                self.assertIsNone(capture())
                read.assert_called_once()
            with patch.object(Path, "read_text", side_effect=OSError(errno.EIO, "failed")):
                with self.assertRaises(OSError):
                    capture()

    def test_one_charger_adc_timeout(self):
        read = observe["properties"]
        timeout = TimeoutError(errno.ETIMEDOUT, "ADC timeout")
        for field in ("voltage_now", "current_now"):
            with self.subTest(field=field), patch.object(
                    Path, "read_text", side_effect=["1", timeout, "1234\n", "Good"]) as reads:
                result = read(observe["CHARGER"], ("online", field, "health"))
                self.assertEqual(reads.call_count, 4)
                self.assertEqual(result, {"online": "1", field: "1234", "health": "Good",
                                          "adc_retries": [field]})
        with patch.object(Path, "read_text", side_effect=[timeout, timeout]) as reads:
            with self.assertRaises(TimeoutError):
                read(observe["CHARGER"], ("voltage_now",))
            self.assertEqual(reads.call_count, 2)

    def test_no_retry_for_other_failures(self):
        read = observe["properties"]
        for supply, field, code in [("GAUGE", "voltage_now", errno.ETIMEDOUT),
                                    ("CHARGER", "health", errno.ETIMEDOUT),
                                    ("CHARGER", "current_now", errno.EIO)]:
            with self.subTest(supply=supply, field=field), patch.object(
                    Path, "read_text", side_effect=OSError(code, "unavailable")) as reads:
                with self.assertRaises(OSError):
                    read(observe[supply], (field,))
                reads.assert_called_once()

    def test_read_only(self):
        main = observe["main"]
        with tempfile.TemporaryDirectory() as name:
            root = Path(name)
            regs = root / "registers"
            values = {0x1063: 42, 0x1307: 1, 0x1308: 2, 0x1310: 16, 0x1370: 10}
            rows = b"".join(f"{i:04x}: {values.get(i, 0):02x}\n".encode() for i in range(0x41aa))
            regs.write_bytes(rows)
            output = io.StringIO()
            (root / "bq27411_capacities").write_text("79 2792000 2449000 3101000\n")
            with patch.dict(main.__globals__, GAUGE=root, REGMAP=root, verify_device=lambda: None,
                            SUPPLIES=root, IIO=root, CHARGER=root, port_context=lambda: None,
                            properties=lambda *a: {}), patch.object(sys, "argv", ["observe", "--input-context", "--gauge-snapshot"]), \
                 contextlib.redirect_stdout(output):
                main()
            first, sample, last = map(json.loads, output.getvalue().splitlines())
            self.assertEqual(first["event"], "start")
            self.assertEqual(first["configuration"]["1063"], 42)
            self.assertEqual(sample["gauge_snapshot"]["remaining_uah"], 2449000)
            self.assertFalse(sample["state_changed"])
            self.assertEqual(sample["input_context"]["detection_before"],
                             dict(plugged=True, status=1, result=2, port=None, gadget=None,
                                  input_suspended=False, limit_ua=500000))
            self.assertFalse(sample["input_context"]["detection_changed"])
            self.assertEqual(last, {"event": "complete", "samples": 1})
            self.assertEqual(regs.read_bytes(), rows)


if __name__ == "__main__":
    unittest.main()
