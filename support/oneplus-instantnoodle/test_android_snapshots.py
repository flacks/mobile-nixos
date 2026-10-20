"""Offline logical/snapshot acquisition, with real AOSP partition images."""

import contextlib
import hashlib
import io
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile
import unittest
from unittest.mock import patch

import oneplus8_oem as oem


def identity(path):
    with path.open("rb") as stream:
        digest = hashlib.file_digest(stream, "sha256").hexdigest()
    return {"bytes": path.stat().st_size, "sha256": digest}


@unittest.skipUnless(
    all(shutil.which(n) for n in ("lpmake", "lpdump", "lpunpack")),
    "android-tools required",
)
class AndroidSnapshots(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.output = self.root / "output"
        self.image = self.root / "super.img"
        self.sources = {}
        self.expected = {}
        for name in ("vendor", "odm"):
            original = self.root / (name + "-origin.img")
            original.write_bytes(b"b" * 8192)
            cow = self.root / (name + "-cow.img")
            data = bytearray(16384)
            struct.pack_into("<4I", data, 0, 0x70416E53, 1, 1, 8)
            struct.pack_into("<QQ", data, 4096, 0, 2)
            data[8192:12288] = name[0].encode() * 4096
            cow.write_bytes(data)
            target = self.root / (name + "-expected.img")
            target.write_bytes(name[0].encode() * 4096 + b"b" * 4096)
            self.sources[name + "_b"] = original
            self.sources[name + "_b-cow"] = cow
            self.expected[name + "_image"] = identity(target)
        self.manifest_path = self.root / "stock-android-logical.json"
        self.manifest_path.write_text(
            json.dumps({"schema": 1, "sources": self.expected})
        )
        self.make_super()

    def make_super(self):
        self.image.unlink(missing_ok=True)
        args = [
            "lpmake",
            "--metadata-size",
            "65536",
            "--metadata-slots",
            "2",
            "--super-name",
            "super",
            "--device",
            "super:8388608",
            "--group",
            "stock_b:4194304",
        ]
        for name, source in self.sources.items():
            args += [
                "--partition",
                f"{name}:readonly:{source.stat().st_size}:stock_b",
                "--image",
                f"{name}={source}",
            ]
        args += ["--output", str(self.image)]
        subprocess.run(args, check=True, capture_output=True)

    def acquire(self):
        # The public CLI has no arbitrary manifest argument. Supply fixture pins
        # through its module-relative production-manifest lookup.
        argv = [
            "oneplus8-owner-tools",
            "acquire-android-images",
            "--super-image",
            str(self.image),
            "--slot",
            "b",
            "--output",
            str(self.output),
        ]
        stdout = io.StringIO()
        with patch.object(oem, "__file__", str(self.root / "oneplus8_oem.py")), patch(
            "sys.argv", argv
        ), contextlib.redirect_stdout(stdout):
            try:
                code = oem.main()
            except SystemExit as exc:
                code = exc.code
        return code, stdout.getvalue()

    def test_real_super_snapshot_materializes_both_allowlisted_images(self):
        before = identity(self.image)
        code, text = self.acquire()
        self.assertEqual(code, 0, text)
        for name in ("vendor", "odm"):
            self.assertEqual(
                identity(self.output / (name + ".img")), self.expected[name + "_image"]
            )
        self.assertEqual(identity(self.image), before)
        self.assertEqual(
            set(p.name for p in self.output.iterdir()),
            {"vendor.img", "odm.img", "manifest.json"},
        )
        receipt = json.loads(text)
        self.assertFalse(receipt["device_writes"])
        self.assertEqual(receipt["snapshots"]["vendor"]["exceptions"], 1)
        self.assertEqual(receipt["snapshots"]["odm"]["exceptions"], 1)

    def assert_failed(self):
        code, text = self.acquire()
        self.assertNotEqual(code, 0)
        self.assertFalse(self.output.exists())
        self.assertFalse(json.loads(text)["complete"])
        self.assertNotIn(str(self.root), text)

    def test_empty_valid_cow_uses_base_data(self):
        for name in ("vendor", "odm"):
            cow = self.sources[name + "_b-cow"]
            data = bytearray(cow.read_bytes())
            data[4096:8192] = bytes(4096)
            cow.write_bytes(data)
            self.expected[name + "_image"] = identity(self.sources[name + "_b"])
        self.manifest_path.write_text(
            json.dumps({"schema": 1, "sources": self.expected})
        )
        self.make_super()
        code, text = self.acquire()
        self.assertEqual(code, 0, text)
        self.assertEqual(json.loads(text)["snapshots"]["vendor"]["exceptions"], 0)

    def test_unknown_resolved_data_is_rejected_and_partial_output_removed(self):
        self.expected["odm_image"]["sha256"] = "0" * 64
        self.manifest_path.write_text(
            json.dumps({"schema": 1, "sources": self.expected})
        )
        self.assert_failed()

    def test_invalid_cow_headers_and_exceptions_fail_closed(self):
        cow = self.sources["vendor_b-cow"]
        good = cow.read_bytes()
        mutations = [
            (0, "<I", (0,)),
            (4, "<I", (0,)),
            (8, "<I", (2,)),
            (12, "<I", (16,)),
            (4096, "<QQ", (0, 1)),
            (4096, "<QQ", (0, 4)),
            (4096, "<QQ", (2, 2)),
            (4112, "<QQ", (0, 3)),
            (4112, "<QQ", (1, 2)),
            (4112, "<QQ", (1, 0)),
        ]
        for offset, fmt, values in mutations:
            with self.subTest(offset=offset, values=values):
                data = bytearray(good)
                struct.pack_into(fmt, data, offset, *values)
                cow.write_bytes(data)
                self.make_super()
                self.assert_failed()

    def test_existing_output_is_preserved(self):
        self.output.mkdir()
        (self.output / "owner-data").write_text("preserve")
        code, _ = self.acquire()
        self.assertNotEqual(code, 0)
        self.assertEqual((self.output / "owner-data").read_text(), "preserve")

    def test_source_symlink_and_fifo_are_refused_without_blocking(self):
        original = self.image
        for kind in ("symlink", "fifo"):
            with self.subTest(kind=kind):
                path = self.root / kind
                if kind == "symlink":
                    path.symlink_to(original)
                else:
                    os.mkfifo(path)
                self.image = path
                self.assert_failed()

    def test_missing_cow_and_truncated_metadata_fail_closed(self):
        cow = self.sources.pop("vendor_b-cow")
        self.make_super()
        self.assert_failed()
        self.sources["vendor_b-cow"] = cow
        self.make_super()
        self.image.write_bytes(self.image.read_bytes()[:4096])
        self.assert_failed()

    def test_only_named_partitions_are_extracted_with_private_permissions(self):
        other = self.root / "private.img"
        other.write_bytes(b"adjacent private data" * 4096)
        self.sources["private_linux_root"] = other
        self.make_super()
        with patch.object(oem.subprocess, "run", wraps=subprocess.run) as run:
            code, text = self.acquire()
        self.assertEqual(code, 0, text)
        unpack = [
            c.args[0]
            for c in run.call_args_list
            if Path(c.args[0][0]).name == "lpunpack"
        ]
        self.assertEqual(len(unpack), 1)
        self.assertEqual(
            {a for a in unpack[0] if a.startswith("--partition=")},
            {
                "--partition=" + n
                for n in ("vendor_b", "vendor_b-cow", "odm_b", "odm_b-cow")
            },
        )
        self.assertEqual(self.output.stat().st_mode & 0o777, 0o700)
        for path in self.output.iterdir():
            self.assertEqual(
                path.stat().st_mode & 0o777, 0o600 if path.suffix == ".json" else 0o400
            )

    def test_source_mutation_is_detected_after_extraction(self):
        real_run = subprocess.run

        def mutate(args, **kwargs):
            result = real_run(args, **kwargs)
            if Path(args[0]).name == "lpunpack":
                with self.image.open("r+b") as stream:
                    stream.seek(-1, 2)
                    stream.write(b"changed")
            return result

        with patch.object(oem.subprocess, "run", side_effect=mutate):
            self.assert_failed()

    def test_metadata_area_boundary_materializes_all_exceptions(self):
        origin = self.sources["vendor_b"]
        origin.write_bytes(b"b" * (257 * 4096))
        cow = self.sources["vendor_b-cow"]
        data = bytearray(261 * 4096)
        struct.pack_into("<4I", data, 0, 0x70416E53, 1, 1, 8)
        for old in range(257):
            area, entry = divmod(old, 256)
            new = 2 + old + area
            struct.pack_into(
                "<QQ", data, (1 + area * 257) * 4096 + entry * 16, old, new
            )
            data[new * 4096 : (new + 1) * 4096] = bytes([old % 251]) * 4096
        cow.write_bytes(data)
        target = self.root / "vendor-expected.img"
        target.write_bytes(b"".join(bytes([old % 251]) * 4096 for old in range(257)))
        self.expected["vendor_image"] = identity(target)
        self.manifest_path.write_text(
            json.dumps({"schema": 1, "sources": self.expected})
        )
        self.make_super()
        code, text = self.acquire()
        self.assertEqual(code, 0, text)
        self.assertEqual(json.loads(text)["snapshots"]["vendor"]["exceptions"], 257)
        self.assertEqual(identity(self.output / "vendor.img"), identity(target))


if __name__ == "__main__":
    unittest.main()
