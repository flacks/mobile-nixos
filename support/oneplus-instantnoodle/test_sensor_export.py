"""Verify private sensor acquisition through real ext4 and EROFS images."""

import hashlib
import json
import os
from pathlib import Path
import shutil
import stat
import subprocess
import tarfile
import tempfile
import unittest
from unittest.mock import patch

import oneplus8_oem as oem


def identity(path):
    return {
        "bytes": path.stat().st_size,
        "sha256": hashlib.sha256(path.read_bytes()).hexdigest(),
    }


@unittest.skipUnless(
    all(shutil.which(n) for n in ("mkfs.ext4", "debugfs", "mkfs.erofs", "dump.erofs")),
    "filesystem tools required",
)
class SensorExport(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.tree = self.root / "persist-tree"
        self.registry = {
            "accel_cal": b"per-device acceleration",
            "gyro_cal": b"per-device gyro",
            "light_config": b"light layout",
            "proximity_cal": b"per-device proximity",
        }
        self.private = {
            "sensors/registry/sns_reg_version": b"0123456789",
            "engineermode/cali_coe": bytes((1, 2, 3, 4)),
        }
        for name, data in {
            **{"sensors/registry/registry/" + k: v for k, v in self.registry.items()},
            **self.private,
            "data/private-adjacent": b"never export this credential",
        }.items():
            target = self.tree / name
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_bytes(data)
        self.persist = self.root / "persist.img"
        self.make_persist()
        vendor_tree = self.root / "vendor-tree"
        (vendor_tree / "etc/sensors").mkdir(parents=True)
        self.config = b"generic sensor configuration"
        (vendor_tree / "etc/sensors/sns_reg_config").write_bytes(self.config)
        (vendor_tree / "private-adjacent").write_bytes(b"must remain unread")
        self.vendor = self.root / "vendor.img"
        subprocess.run(
            ["mkfs.erofs", "-T0", str(self.vendor), str(vendor_tree)],
            check=True,
            capture_output=True,
        )
        self.manifest = {
            "schema": 1,
            "vendor_images": [identity(self.vendor)],
            "sensor_config": {
                "bytes": len(self.config),
                "sha256": hashlib.sha256(self.config).hexdigest(),
            },
        }
        self.manifest_path = self.root / "stock-sensors.json"
        self.output = self.root / "output"

    def make_persist(self):
        with self.persist.open("wb") as stream:
            stream.truncate(32 * 1024 * 1024)
        subprocess.run(
            ["mkfs.ext4", "-q", "-F", "-d", str(self.tree), str(self.persist)],
            check=True,
            capture_output=True,
        )

    def export(self):
        self.manifest_path.write_text(json.dumps(self.manifest))
        self.assertTrue(
            callable(getattr(oem, "export_sensor_state", None)),
            "portable sensor export is missing",
        )
        return oem.export_sensor_state(
            self.persist, self.vendor, self.output, self.manifest_path
        )

    def contents(self, name):
        with tarfile.open(self.output / name, "r:gz") as archive:
            members = archive.getmembers()
            self.assertTrue(
                all(
                    m.isfile() and m.uid == m.gid == m.mtime == 0 and m.mode == 0o600
                    for m in members
                )
            )
            return {m.name: archive.extractfile(m).read() for m in members}

    def test_real_images_export_only_existing_provisioner_inputs(self):
        before = {"persist": identity(self.persist), "vendor": identity(self.vendor)}
        summary = self.export()
        self.assertTrue(summary["complete"])
        self.assertTrue(summary["private_state_exported"])
        self.assertFalse(summary["device_writes"])
        self.assertEqual(
            self.contents("sensor-registry.tar.gz"),
            {"registry/" + k: v for k, v in self.registry.items()},
        )
        self.assertEqual(
            self.contents("sensor-config.tar.gz"),
            {
                "vendor-sensors/sns_reg_config": self.config,
                "sns_reg_version": self.private["sensors/registry/sns_reg_version"],
                "cali_coe": self.private["engineermode/cali_coe"],
            },
        )
        self.assertEqual(
            before, {"persist": identity(self.persist), "vendor": identity(self.vendor)}
        )
        self.assertEqual(
            set(p.name for p in self.output.iterdir()),
            {"sensor-registry.tar.gz", "sensor-config.tar.gz", "manifest.json"},
        )
        receipt = json.loads((self.output / "manifest.json").read_text())
        self.assertEqual(receipt["sources"]["persist_image"], before["persist"])
        self.assertNotIn("sources", summary)
        self.assertEqual(self.output.stat().st_mode & 0o777, 0o700)
        self.assertTrue(
            all(p.stat().st_mode & 0o777 == 0o600 for p in self.output.iterdir())
        )

    def assert_refused(self):
        with self.assertRaises((ValueError, OSError, oem.ProbeError)):
            self.export()
        self.assertFalse(os.path.lexists(self.output))

    def test_existing_destination_and_symlink_are_preserved(self):
        self.output.mkdir()
        sentinel = self.output / "owner-file"
        sentinel.write_bytes(b"keep")
        with self.assertRaises(FileExistsError):
            self.export()
        self.assertEqual(sentinel.read_bytes(), b"keep")
        sentinel.unlink()
        self.output.rmdir()
        self.output.symlink_to(self.root / "missing")
        with self.assertRaises(FileExistsError):
            self.export()
        self.assertTrue(self.output.is_symlink())

    def test_wrong_vendor_or_configuration_identity_is_rejected(self):
        for section in (
            self.manifest["vendor_images"][0],
            self.manifest["sensor_config"],
        ):
            with self.subTest(section=section):
                original = section["sha256"]
                section["sha256"] = "0" * 64
                self.assert_refused()
                section["sha256"] = original

    def test_unsafe_config_manifest_path_is_rejected(self):
        self.manifest["sensor_config"]["path"] = "/private-adjacent"
        self.assert_refused()

    def test_unrecognized_persist_geometry_and_nonregular_sources(self):
        original = self.persist
        for kind in ("short", "symlink", "fifo", "directory"):
            with self.subTest(kind=kind):
                self.persist = self.root / kind
                if kind == "short":
                    self.persist.write_bytes(b"x")
                elif kind == "symlink":
                    self.persist.symlink_to(original)
                elif kind == "fifo":
                    os.mkfifo(self.persist)
                else:
                    self.persist.mkdir()
                self.assert_refused()
        self.persist = original

    def test_dirty_or_replay_required_filesystem_is_rejected(self):
        import struct

        for offset, data in (
            (1024 + 56, bytes(2)),
            (1024 + 58, bytes(2)),
            (1024 + 96, struct.pack("<I", 4)),
        ):
            with self.subTest(offset=offset):
                self.make_persist()
                with self.persist.open("r+b") as stream:
                    stream.seek(offset)
                    stream.write(data)
                self.assert_refused()

    def test_registry_symlink_directory_hardlink_and_unsafe_name_are_rejected(self):
        folder = self.tree / "sensors/registry/registry"
        for kind in ("symlink", "directory", "hardlink", "unsafe-name"):
            with self.subTest(kind=kind):
                path = folder / ("bad name" if kind == "unsafe-name" else "bad")
                if kind == "symlink":
                    path.symlink_to("../../../data/private-adjacent")
                elif kind == "directory":
                    path.mkdir()
                elif kind == "hardlink":
                    os.link(self.tree / "data/private-adjacent", path)
                else:
                    path.write_bytes(b"bad")
                self.make_persist()
                self.assert_refused()
                path.rmdir() if path.is_dir() else path.unlink()

    def test_symlinked_parent_is_rejected_without_following_it(self):
        parent = self.tree / "sensors/registry"
        parent.rename(self.tree / "moved")
        parent.symlink_to("/moved")
        self.make_persist()
        self.assert_refused()

    def test_missing_configuration_and_empty_registry_are_rejected(self):
        config = self.tree / "engineermode/cali_coe"
        config.unlink()
        self.make_persist()
        self.assert_refused()
        config.write_bytes(bytes((1, 2, 3, 4)))
        for path in (self.tree / "sensors/registry/registry").iterdir():
            path.unlink()
        self.make_persist()
        self.assert_refused()

    def test_empty_registry_file_is_preserved(self):
        (self.tree / "sensors/registry/registry/empty_config").touch()
        self.make_persist()
        self.export()
        self.assertEqual(
            self.contents("sensor-registry.tar.gz")["registry/empty_config"], b""
        )

    def test_source_mutation_prevents_publication(self):
        import sensor_export

        read_files = sensor_export.PersistReader.files

        def mutate(reader):
            result = read_files(reader)
            with self.persist.open("r+b") as stream:
                stream.seek(-1, os.SEEK_END)
                stream.write(b"x")
            return result

        with patch.object(sensor_export.PersistReader, "files", mutate):
            self.assert_refused()

    def test_failed_write_removes_only_new_output(self):
        sentinel = self.root / "keep"
        sentinel.write_bytes(b"unrelated")
        opened = Path.open

        def fail(path, *args, **kwargs):
            if path == self.output / "manifest.json":
                raise OSError("write failed")
            return opened(path, *args, **kwargs)

        with patch.object(Path, "open", fail):
            self.assert_refused()
        self.assertEqual(sentinel.read_bytes(), b"unrelated")

    def test_archives_and_receipt_are_deterministic(self):
        self.export()
        first = {p.name: p.read_bytes() for p in self.output.iterdir()}
        self.output = self.root / "repeat"
        self.export()
        self.assertEqual(first, {p.name: p.read_bytes() for p in self.output.iterdir()})

    def test_per_file_count_and_total_bounds(self):
        import sensor_export

        for name, value in (("MAX_TOTAL_BYTES", 1), ("MAX_FILES", 3)):
            with self.subTest(bound=name), patch.object(sensor_export, name, value):
                self.assert_refused()

    def test_oversized_file_is_rejected_before_its_contents_are_read(self):
        path = self.tree / "sensors/registry/registry/oversized"
        path.write_bytes(bytes(1024 * 1024 + 1))
        self.make_persist()
        self.assert_refused()

    def test_cli_help_and_error_do_not_expose_private_inputs(self):
        import sys

        command = [sys.executable, str(Path(oem.__file__))]
        help_result = subprocess.run(
            command + ["export-sensors", "--help"], capture_output=True, text=True
        )
        self.assertEqual(help_result.returncode, 0)
        self.assertIn("--persist-image", help_result.stdout)
        result = subprocess.run(
            command
            + [
                "export-sensors",
                "--persist-image",
                str(self.persist),
                "--vendor-image",
                str(self.vendor),
                "--output",
                str(self.output),
            ],
            capture_output=True,
            text=True,
        )
        self.assertEqual(result.returncode, 1)
        self.assertFalse(json.loads(result.stdout)["complete"])
        self.assertNotIn(str(self.root), result.stdout + result.stderr)
        self.assertNotIn("Traceback", result.stderr)


if __name__ == "__main__":
    unittest.main()
