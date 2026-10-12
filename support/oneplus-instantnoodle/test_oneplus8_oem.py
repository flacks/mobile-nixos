"""Policy, privacy and real FAT-export regressions; no phone is modified."""

import hashlib
import json
import os
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

import oneplus8_oem as oem

CURRENT_ABL = "cfdb88445e7028482f58202b039ad3b4e5c332beadcecc0285f84a913a1703d6"
GLOBAL_ABL = "d0e82457850bbc81df2847f1b950b6ec1ad04a0a08f346e51022ea1aadef2826"


class PolicyTests(unittest.TestCase):
    def assess(self, project, digest=CURRENT_ABL):
        boot = {
            "kernel": oem.boot_fields(
                f"androidboot.prj_version={project} androidboot.slot_suffix=_a"
            )
        }
        return oem.classify(boot, {"abl_a": {"sha256": digest}})

    def test_same_firmware_has_different_runtime_variant_gate(self):
        global_board = self.assess(19821)
        carrier_board = self.assess(19855)
        self.assertIs(
            global_board["slots"]["_a"]["token_required_in_traced_predicate"], False
        )
        self.assertIs(
            carrier_board["slots"]["_a"]["token_required_in_traced_predicate"], True
        )
        self.assertFalse(global_board["lock_unlock_transition_qualified"])
        self.assertFalse(carrier_board["firmware_replacement_qualified"])

    def test_unknown_firmware_is_not_an_unlock_recommendation(self):
        report = self.assess(19821, "0" * 64)
        self.assertEqual(report["slots"]["_a"]["policy"], "unknown")
        self.assertIsNone(report["slots"]["_a"]["token_required_in_traced_predicate"])
        self.assertFalse(report["lock_unlock_transition_qualified"])

    def test_missing_or_conflicting_project_is_unknown(self):
        for boot in (
            {},
            {
                "kernel": {"prj_version": [19821]},
                "device_tree": {"prj_version": [19855]},
            },
            {"kernel": {"prj_version": [19821, 19855]}},
        ):
            result = oem.classify(boot, {"abl_a": {"sha256": CURRENT_ABL}})
            self.assertIsNone(
                result["slots"]["_a"]["token_required_in_traced_predicate"]
            )

    def test_compiled_global_token_skip_does_not_qualify_replacement(self):
        report = self.assess(19855, GLOBAL_ABL)
        self.assertIs(
            report["slots"]["_a"]["token_required_in_traced_predicate"], False
        )
        self.assertFalse(report["firmware_replacement_qualified"])

    def test_private_and_invalid_arguments_do_not_escape_filter(self):
        marker = "private-identifier-fixture"
        fields = oem.boot_fields(
            f"androidboot.serialno={marker} androidboot.imei={marker} "
            f"androidboot.prj_version={marker} androidboot.verifiedbootstate={marker} "
            "androidboot.slot_suffix=_a androidboot.hw_version=15"
        )
        self.assertNotIn(marker, json.dumps(fields))
        self.assertIsNone(oem.consensus({"kernel": fields}, "prj_version"))
        self.assertEqual(fields["hw_version"], [15])

    def test_frp_reports_only_eligibility_and_reads_one_byte(self):
        with tempfile.TemporaryDirectory() as temporary:
            source = Path(temporary) / "frp-fixture"
            source.write_bytes(b"private-provisioning-fixture" * 20 + b"\x81")
            size = source.stat().st_size
            with (
                patch.object(oem, "geometry", return_value=(size, 512)),
                patch.object(oem.os, "pread", wraps=oem.os.pread) as read,
            ):
                result = oem.partition_fact(source, "frp")
            self.assertEqual(read.call_count, 1)
            self.assertEqual(read.call_args.args[1:], (1, size - 1))
            self.assertIs(result["oem_unlock_eligibility_bit"], True)
            self.assertEqual(
                set(result),
                {"bytes", "logical_block_bytes", "oem_unlock_eligibility_bit"},
            )


@unittest.skipUnless(
    all(shutil.which(tool) for tool in ("mformat", "mmd", "mcopy", "mtype")),
    "mtools is required for real FAT integration tests",
)
class ExportTests(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory()
        self.addCleanup(self.temporary.cleanup)
        self.root = Path(self.temporary.name)
        self.image = self.root / "modem.img"
        with self.image.open("wb") as stream:
            stream.truncate(64 * 1024 * 1024)
        subprocess.run(
            ["mformat", "-i", str(self.image), "-F", "::"],
            check=True,
            capture_output=True,
        )
        subprocess.run(
            ["mmd", "-i", str(self.image), "::/image", "::/image/sdx55m"],
            check=True,
            capture_output=True,
        )
        self.generic = b"generic-firmware-fixture\x00"
        for name, data in (
            ("generic.mbn", self.generic),
            ("efs1.bin", b"private-adjacent-efs-fixture"),
        ):
            path = self.root / name
            path.write_bytes(data)
            subprocess.run(
                ["mcopy", "-i", str(self.image), str(path), "::/image/sdx55m/" + name],
                check=True,
                capture_output=True,
            )
        with self.image.open("rb") as stream:
            self.source_digest = hashlib.file_digest(stream, "sha256").hexdigest()
        self.manifest = self.root / "manifest.json"
        self.data = {
            "schema": 1,
            "source": {
                "bytes": self.image.stat().st_size,
                "sha256": self.source_digest,
            },
            "files": {
                "qcom/sdx55m/generic.mbn": {
                    "fat_path": "::/image/sdx55m/generic.mbn",
                    "bytes": len(self.generic),
                    "sha256": hashlib.sha256(self.generic).hexdigest(),
                }
            },
        }
        self.write_manifest()

    def write_manifest(self):
        self.manifest.write_text(json.dumps(self.data))

    def test_real_fat_export_excludes_adjacent_private_data_and_preserves_source(self):
        output = self.root / "export"
        receipt = oem.export_firmware(self.image, output, self.manifest)
        self.assertEqual(
            (output / "qcom/sdx55m/generic.mbn").read_bytes(), self.generic
        )
        self.assertEqual(set(receipt["files"]), {"qcom/sdx55m/generic.mbn"})
        self.assertFalse(list(output.rglob("efs*")))
        self.assertEqual(output.stat().st_mode & 0o777, 0o700)
        with self.image.open("rb") as stream:
            self.assertEqual(
                hashlib.file_digest(stream, "sha256").hexdigest(), self.source_digest
            )

    def test_unknown_source_leaves_no_output(self):
        self.data["source"]["sha256"] = "0" * 64
        self.write_manifest()
        output = self.root / "export"
        with self.assertRaises(oem.ProbeError):
            oem.export_firmware(self.image, output, self.manifest)
        self.assertFalse(output.exists())

    def test_incorrect_payload_digest_removes_partial_export(self):
        self.data["files"]["qcom/sdx55m/generic.mbn"]["sha256"] = "0" * 64
        self.write_manifest()
        output = self.root / "export"
        with self.assertRaises(oem.ProbeError):
            oem.export_firmware(self.image, output, self.manifest)
        self.assertFalse(output.exists())

    def test_existing_output_and_symlink_are_not_overwritten(self):
        output = self.root / "existing"
        output.mkdir()
        sentinel = output / "keep"
        sentinel.write_text("existing owner data")
        symlink = self.root / "link"
        symlink.symlink_to(output, target_is_directory=True)
        for destination in (output, symlink):
            with self.assertRaises(FileExistsError):
                oem.export_firmware(self.image, destination, self.manifest)
        self.assertEqual(sentinel.read_text(), "existing owner data")

    def test_manifest_cannot_escape_output_directory(self):
        entry = self.data["files"].pop("qcom/sdx55m/generic.mbn")
        self.data["files"]["../escaped.mbn"] = entry
        self.write_manifest()
        with self.assertRaises(oem.ProbeError):
            oem.export_firmware(self.image, self.root / "export", self.manifest)
        self.assertFalse((self.root / "escaped.mbn").exists())


@unittest.skipUnless(
    all(shutil.which(tool) for tool in ("mke2fs", "debugfs")),
    "e2fsprogs is required for real ext4 integration tests",
)
class AudioPDExportTests(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory()
        self.addCleanup(self.temporary.cleanup)
        self.root = Path(self.temporary.name)
        tree = self.root / "dsp-tree"
        (tree / "adsp").mkdir(parents=True)
        self.library = b"qualified DSP library fixture\0"
        (tree / "adsp/voice.so.1").write_bytes(self.library)
        (tree / "private-adjacent-data").write_bytes(b"do not export")
        self.image = self.root / "dsp.img"
        with self.image.open("wb") as stream:
            stream.truncate(16 * 1024 * 1024)
        subprocess.run(
            ["mke2fs", "-q", "-t", "ext4", "-F", "-d", str(tree), str(self.image)],
            capture_output=True,
            check=True,
        )
        self.config = self.root / "avs.acdb"
        self.config.write_bytes(b"qualified AVS fixture")
        self.data = {
            "schema": 1,
            "sources": {
                "dsp_image": self.identity(self.image),
                "avs_config": self.identity(self.config),
            },
            "files": {
                "acdb/adsp_avs_config.acdb": {
                    "source": "avs_config",
                    **self.identity(self.config),
                },
                "dsp/adsp/voice.so.1": {
                    "source": "dsp_image",
                    "ext4_path": "/adsp/voice.so.1",
                    "bytes": len(self.library),
                    "sha256": hashlib.sha256(self.library).hexdigest(),
                },
            },
        }
        self.manifest = self.root / "manifest.json"
        self.output = self.root / "export"

    def identity(self, path):
        return {
            "bytes": path.stat().st_size,
            "sha256": hashlib.sha256(path.read_bytes()).hexdigest(),
        }

    def export(self):
        self.manifest.write_text(json.dumps(self.data))
        return oem.export_audio_pd(self.image, self.config, self.output, self.manifest)

    def test_real_ext4_exports_only_approved_files_with_provisionable_permissions(self):
        receipt = self.export()
        self.assertEqual(
            (self.output / "root/dsp/adsp/voice.so.1").read_bytes(), self.library
        )
        self.assertEqual(set(receipt["files"]), set(self.data["files"]))
        self.assertFalse(receipt["device_writes"])
        self.assertNotIn(str(self.root), json.dumps(receipt))
        self.assertEqual(self.identity(self.image), self.data["sources"]["dsp_image"])
        self.assertEqual(self.identity(self.config), self.data["sources"]["avs_config"])
        actual = set()
        for path in self.output.rglob("*"):
            if path.is_dir():
                self.assertEqual(path.stat().st_mode & 0o777, 0o700)
            elif path.name != "manifest.json":
                self.assertEqual(path.stat().st_mode & 0o777, 0o400)
                actual.add(str(path.relative_to(self.output / "root")))
        self.assertEqual(actual, set(self.data["files"]))

    def test_unknown_image_or_config_leaves_no_export(self):
        for key in self.data["sources"]:
            with self.subTest(source=key):
                old = self.data["sources"][key]["sha256"]
                self.data["sources"][key]["sha256"] = "0" * 64
                with self.assertRaises(oem.ProbeError):
                    self.export()
                self.assertFalse(self.output.exists())
                self.data["sources"][key]["sha256"] = old

    def test_fifo_source_does_not_block(self):
        self.config.unlink()
        os.mkfifo(self.config)
        with self.assertRaises(oem.ProbeError):
            self.export()
        self.assertFalse(self.output.exists())

    def test_missing_payload_or_wrong_digest_cleans_partial_export(self):
        entry = self.data["files"]["dsp/adsp/voice.so.1"]
        for field, value in [("ext4_path", "/adsp/missing.so"), ("sha256", "0" * 64)]:
            with self.subTest(field=field):
                old = entry[field]
                entry[field] = value
                with self.assertRaises(oem.ProbeError):
                    self.export()
                self.assertFalse(self.output.exists())
                entry[field] = old

    def test_existing_output_and_symlink_are_preserved(self):
        existing = self.root / "existing"
        existing.mkdir()
        sentinel = existing / "keep"
        sentinel.write_text("owner data")
        link = self.root / "link"
        link.symlink_to(existing, target_is_directory=True)
        for output in (existing, link):
            self.output = output
            with self.assertRaises(FileExistsError):
                self.export()
        self.assertEqual(sentinel.read_text(), "owner data")

    def test_unsafe_manifest_paths_are_rejected(self):
        original = self.data["files"].copy()
        for path in ("../outside", "/outside", "dsp/../outside", "", "dsp//file"):
            self.data["files"] = {path: original["dsp/adsp/voice.so.1"]}
            with self.subTest(path=path), self.assertRaises(oem.ProbeError):
                self.export()
            self.assertFalse(self.output.exists())
        self.data["files"] = original
        for path in ("/adsp/../../private", "/adsp/voice.so.1\nquit", "/private"):
            self.data["files"]["dsp/adsp/voice.so.1"]["ext4_path"] = path
            with self.subTest(path=path), self.assertRaises(oem.ProbeError):
                self.export()
            self.assertFalse(self.output.exists())

    def test_source_change_during_extraction_is_rejected(self):
        run = subprocess.run

        def change_source(*args, **kwargs):
            result = run(*args, **kwargs)
            with self.config.open("ab") as stream:
                stream.write(b"changed")
            return result

        with patch.object(oem.subprocess, "run", side_effect=change_source):
            with self.assertRaises(oem.ProbeError):
                self.export()
        self.assertFalse(self.output.exists())


class FingerprintExportTests(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory()
        self.addCleanup(self.temporary.cleanup)
        self.root = Path(self.temporary.name)
        self.odm = self.root / "odm"
        self.firmware = self.odm / "vendor/firmware"
        self.firmware.mkdir(parents=True)
        self.files = {}
        for name in ["gfp9608.mdt", *(f"gfp9608.b{i:02}" for i in range(8))]:
            data = ("public firmware fixture " + name).encode()
            (self.firmware / name).write_bytes(data)
            self.files[name] = {
                "bytes": len(data),
                "sha256": hashlib.sha256(data).hexdigest(),
            }
        # These must not be walked, opened, or exported.
        (self.odm / "persist").mkdir()
        (self.odm / "persist/private-calibration").write_bytes(b"private fixture")
        (self.firmware / "gfp9638.mdt").write_bytes(b"other sensor")
        self.manifest = self.root / "manifest.json"
        self.output = self.root / "export"

    def export(self):
        self.manifest.write_text(json.dumps({"schema": 1, "files": self.files}))
        return oem.export_fingerprint(self.odm, self.output, self.manifest)

    def test_only_qualified_firmware_is_read_and_exported(self):
        with patch.object(oem.os, "open", wraps=os.open) as opened:
            receipt = self.export()
        self.assertFalse(receipt["private_state_exported"])
        self.assertEqual(receipt["files"], self.files)
        self.assertNotIn(str(self.root), json.dumps(receipt))
        names = [str(call.args[0]) for call in opened.call_args_list]
        self.assertEqual(names, [str(self.odm), "vendor", "firmware", *self.files])
        self.assertEqual(
            {p.name for p in self.output.iterdir()}, {"firmware", "manifest.json"}
        )
        self.assertEqual(
            {p.name for p in (self.output / "firmware").iterdir()}, set(self.files)
        )
        for name in self.files:
            output = self.output / "firmware" / name
            self.assertEqual(output.read_bytes(), (self.firmware / name).read_bytes())
            self.assertEqual(output.stat().st_mode & 0o777, 0o400)
        self.assertEqual((self.output / "firmware").stat().st_mode & 0o777, 0o700)

    def test_unknown_firmware_and_missing_segment_leave_no_output(self):
        segment = self.firmware / "gfp9608.b02"
        segment.write_bytes(b"unqualified sensor firmware")
        with self.assertRaises(oem.ProbeError):
            self.export()
        self.assertFalse(self.output.exists())
        segment.unlink()
        with self.assertRaises(FileNotFoundError):
            self.export()
        self.assertFalse(self.output.exists())

    def test_same_size_changed_firmware_is_rejected(self):
        segment = self.firmware / "gfp9608.b02"
        segment.write_bytes(b"X" * segment.stat().st_size)
        with self.assertRaises(oem.ProbeError):
            self.export()
        self.assertFalse(self.output.exists())

    def test_source_file_symlink_and_fifo_are_rejected(self):
        segment = self.firmware / "gfp9608.b02"
        preserved = self.root / "preserved"
        segment.rename(preserved)
        segment.symlink_to(preserved)
        with self.assertRaises(OSError):
            self.export()
        segment.unlink()
        os.mkfifo(segment)
        with self.assertRaises(oem.ProbeError):
            self.export()
        self.assertFalse(self.output.exists())

    def test_source_directory_symlinks_are_rejected(self):
        for source in (self.odm, self.odm / "vendor", self.firmware):
            with self.subTest(path=source.name):
                moved = source.with_name(source.name + "-moved")
                source.rename(moved)
                source.symlink_to(moved, target_is_directory=True)
                try:
                    with self.assertRaises(OSError):
                        self.export()
                    self.assertFalse(self.output.exists())
                finally:
                    source.unlink()
                    moved.rename(source)

    def test_existing_output_and_symlink_are_preserved(self):
        self.output.mkdir()
        sentinel = self.output / "keep"
        sentinel.write_text("owner data")
        with self.assertRaises(FileExistsError):
            self.export()
        link = self.root / "linked-output"
        link.symlink_to(self.output, target_is_directory=True)
        self.output = link
        with self.assertRaises(FileExistsError):
            self.export()
        self.assertEqual(sentinel.read_text(), "owner data")

    def test_changed_source_removes_export(self):
        fstat = os.fstat
        calls = 0

        def inspect(fd):
            nonlocal calls
            calls += 1
            if calls == 10:
                with (self.firmware / "gfp9608.mdt").open("ab") as stream:
                    stream.write(b"changed during export")
            return fstat(fd)

        with patch.object(oem.os, "fstat", side_effect=inspect):
            with self.assertRaises(oem.ProbeError):
                self.export()
        self.assertFalse(self.output.exists())

    def test_incomplete_or_unsafe_manifest_is_rejected(self):
        entry = self.files.pop("gfp9608.b02")
        with self.assertRaises(oem.ProbeError):
            self.export()
        for name in ("../private", "persist/calibration", "gfp9638.mdt", "/tmp/escape"):
            self.files[name] = entry
            with self.subTest(name=name), self.assertRaises(oem.ProbeError):
                self.export()
            del self.files[name]
        self.assertFalse(self.output.exists())

    def test_write_failure_cleans_partial_export(self):
        open_path = Path.open

        def fail(path, *args, **kwargs):
            if args and args[0] == "xb":
                raise OSError("fixture disk full")
            return open_path(path, *args, **kwargs)

        with patch.object(Path, "open", fail):
            with self.assertRaises(OSError):
                self.export()
        self.assertFalse(self.output.exists())


if __name__ == "__main__":
    unittest.main()
