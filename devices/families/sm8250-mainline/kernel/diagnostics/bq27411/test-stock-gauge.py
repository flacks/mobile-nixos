#!/usr/bin/env python3
"""Exercise the Android filter and gauge classification on the host."""

import os
from pathlib import Path
import runpy
import subprocess
import unittest


HERE = Path(__file__).resolve().parent
classify = runpy.run_path(str(HERE / "stock-gauge.py"))["classify"]
FILTER = (HERE / "stock-gauge.sh").read_text()
LABEL = "Device version:\t\tbq27411\nDevice manufacture:\t\tTI\n"
MESSAGE = "DEVICE_TYPE is 0x421, FIRMWARE_VERSION is 0x110 batt_zy0603 = 0"


def capture(proc="", boot="", kernel="", device="OnePlus8TMO"):
    stub = """
getprop() {
    case "$1" in
        ro.product.device) echo "$DEVICE";;
        ro.build.version.release) echo 13;;
        sys.boot_completed) echo 1;;
    esac
}
cat() {
    case "$1" in
        /proc/devinfo/gauge) printf '%s' "$PROC";;
        /proc/boot_dmesg) printf '%s' "$BOOT";;
        *) exit 1;;
    esac
}
logcat() { printf '%s' "$KERNEL"; }
"""
    return subprocess.run(["sh", "-s"], input=stub + FILTER, capture_output=True,
                          env=dict(PATH=os.environ["PATH"], PROC=proc, BOOT=boot,
                                   KERNEL=kernel, DEVICE=device), text=True, check=True).stdout


class StockGaugeTest(unittest.TestCase):
    def test_filter(self):
        text = capture("irrelevant\n" + LABEL, "[1.0] " + MESSAGE + "\nunknown",
                       "other\n" + MESSAGE + "\n")
        self.assertEqual(text, "version bq27411\nmaker TI\nboot probe 421 110 0\n"
                               "kernel probe 421 110 0\ncomplete\n")
        self.assertEqual(classify(text), dict(evidence="probe", label="bq27411",
                         sources=["boot", "kernel"], family="bq27411",
                         device_type="0x0421", firmware="0x0110"))

    def test_variants(self):
        spaced = MESSAGE.replace(" batt_", "  batt_")
        self.assertEqual(classify(capture(boot=spaced))["device_type"], "0x0421")
        self.assertEqual(capture(boot="unrelated" + MESSAGE), "complete\n")
        with self.assertRaises(ValueError):
            classify(capture(boot=MESSAGE, kernel=spaced.replace("110", "111")))

    def test_unavailable(self):
        self.assertEqual(classify(capture())["evidence"], "unavailable")
        self.assertEqual(capture("Device version: hidden", MESSAGE + " misc",
                                 MESSAGE.replace("110", "11100")), "complete\n")
        with self.assertRaises(subprocess.CalledProcessError):
            capture(device="other")

    def test_label_only(self):
        for model, maker in (("bq27411", "TI"), ("zy0602", "ZY"), ("zy0603", "ZY")):
            result = classify(capture(LABEL.replace("bq27411", model).replace("TI", maker)))
            self.assertEqual(result["family"], model)
            self.assertEqual(result["evidence"], "label-only")
            self.assertIsNone(result["firmware"])
            self.assertIsNone(result["device_type"])
        for label in ("version bq27541\nmaker TI", "version unknown\nmaker UNKNOWN"):
            self.assertIsNone(classify(label + "\ncomplete\n")["family"])

    def test_other_types(self):
        for code, model in (("0602", "zy0602"), ("A5FF", "zy0603"), ("ffa5", "bq28z610"),
                            ("1234", None)):
            report = classify(f"boot probe {code} 110 {int(code == 'A5FF')}\ncomplete\n")
            self.assertEqual(report["family"], model)

    def test_reject(self):
        for text in ("", "stray\ncomplete", "version bq27411\ncomplete", "maker TI\ncomplete",
                     "version bq27411\nmaker ZY\ncomplete", "kernel probe 421 110 0",
                     "boot probe 00 110 0\ncomplete", "boot probe 602 00 0\ncomplete",
                     "boot probe 421 110 1\ncomplete", "boot probe a5ff 110 0\ncomplete",
                     "boot probe 421 110 0\nkernel probe 421 111 0\ncomplete",
                     "version zy0602\nmaker ZY\nboot probe 421 110 0\ncomplete",
                     "version zy0602\nversion zy0602\nmaker ZY\ncomplete"):
            with self.subTest(text=text), self.assertRaises(ValueError):
                classify(text)


if __name__ == "__main__":
    unittest.main()
