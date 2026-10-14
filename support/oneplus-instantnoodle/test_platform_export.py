"""Exercise stock platform extraction with real FAT and EROFS fixtures."""

import hashlib
import json
import os
from pathlib import Path
import shutil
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
    all(
        shutil.which(tool)
        for tool in ("mformat", "mmd", "mcopy", "mtype", "mkfs.erofs", "dump.erofs")
    ),
    "mtools and erofs-utils are required for platform integration tests",
)
class PlatformExportTests(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory()
        self.addCleanup(self.temporary.cleanup)
        self.root = Path(self.temporary.name)
        self.inputs = {}
        self.data = {"schema": 1, "sources": {}, "files": {}}
        for source, name, output in (
            ("modem_image", "adsp.mdt", "qcom/sm8250/OnePlus/adsp.mdt"),
            ("bluetooth_image", "htbtfw20.tlv", "qca/htbtfw20.tlv"),
        ):
            image = self.root / (source + ".img")
            with image.open("wb") as stream:
                stream.truncate(4 * 1024 * 1024)
            self.command(["mformat", "-i", str(image), "::"])
            self.command(["mmd", "-i", str(image), "::/image"])
            blob = self.root / name
            blob.write_bytes(("generic " + name).encode())
            self.command(["mcopy", "-i", str(image), str(blob), "::/image/" + name])
            private = self.root / "efs.bin"
            private.write_bytes(b"private-adjacent-fixture")
            self.command(["mcopy", "-i", str(image), str(private), "::/image/efs.bin"])
            self.inputs[source] = image
            self.data["sources"][source] = identity(image)
            self.data["files"][output] = {
                "source": source,
                "path": "/image/" + name,
                **identity(blob),
            }
        tree = self.root / "vendor"
        (tree / "firmware").mkdir(parents=True)
        blob = tree / "firmware/a650_gmu.bin"
        blob.write_bytes(b"generic GPU fixture")
        (tree / "private-state").write_bytes(b"private-adjacent-fixture")
        image = self.root / "vendor.img"
        self.command(["mkfs.erofs", "-T0", str(image), str(tree)])
        self.inputs["vendor_image"] = image
        self.data["sources"]["vendor_image"] = identity(image)
        self.data["files"]["qcom/a650_gmu.bin"] = {
            "source": "vendor_image",
            "path": "/firmware/a650_gmu.bin",
            **identity(blob),
        }
        self.manifest = self.root / "manifest.json"
        self.output = self.root / "export"

    def command(self, args):
        subprocess.run(args, check=True, capture_output=True)

    def export(self):
        self.manifest.write_text(json.dumps(self.data))
        return oem.export_platform(self.inputs, self.output, self.manifest)

    def test_real_images_export_only_allowlisted_files_and_keep_sources_unchanged(self):
        with patch.object(oem.subprocess, "run", wraps=oem.subprocess.run) as run:
            receipt = self.export()
        paths = [arg for call in run.call_args_list for arg in call.args[0]]
        self.assertNotIn("::/image/efs.bin", paths)
        self.assertNotIn("--path=/private-state", paths)
        self.assertFalse(receipt["device_writes"])
        self.assertFalse(receipt["runtime_substitution_qualified"])
        self.assertEqual(set(receipt["files"]), set(self.data["files"]))
        for name, expected in self.data["files"].items():
            path = self.output / "firmware" / name
            self.assertEqual(
                identity(path), {key: expected[key] for key in ("bytes", "sha256")}
            )
            self.assertEqual(path.stat().st_mode & 0o777, 0o400)
        for source, path in self.inputs.items():
            self.assertEqual(identity(path), self.data["sources"][source])
        self.assertNotIn("private-adjacent-fixture", json.dumps(receipt))
        self.assertEqual(self.output.stat().st_mode & 0o777, 0o700)

    def test_bad_source_digest_does_not_create_output(self):
        self.data["sources"]["vendor_image"]["sha256"] = "0" * 64
        with self.assertRaises(oem.ProbeError):
            self.export()
        self.assertFalse(self.output.exists())

    def test_bad_payload_digest_removes_partial_output(self):
        self.data["files"]["qcom/a650_gmu.bin"]["sha256"] = "0" * 64
        with self.assertRaises(oem.ProbeError):
            self.export()
        self.assertFalse(self.output.exists())

    def test_missing_fat_file_removes_partial_output(self):
        self.data["files"]["qca/htbtfw20.tlv"]["path"] = "/image/htnv20.bin"
        with self.assertRaises(oem.ProbeError):
            self.export()
        self.assertFalse(self.output.exists())

    def test_missing_erofs_file_removes_partial_output(self):
        self.data["files"]["qcom/a650_gmu.bin"]["path"] = "/firmware/a650_sqe.fw"
        with self.assertRaises(oem.ProbeError):
            self.export()
        self.assertFalse(self.output.exists())

    def test_private_source_path_is_rejected_before_extraction(self):
        self.data["files"]["qca/htbtfw20.tlv"]["path"] = "/image/efs.bin"
        with patch.object(oem.subprocess, "run") as run, self.assertRaises(
            oem.ProbeError
        ):
            self.export()
        run.assert_not_called()
        self.assertFalse(self.output.exists())

    def test_destination_escape_is_rejected(self):
        entry = self.data["files"].pop("qcom/a650_gmu.bin")
        self.data["files"]["../escaped"] = entry
        with self.assertRaises(oem.ProbeError):
            self.export()
        self.assertFalse((self.root / "escaped").exists())
        self.assertFalse(self.output.exists())

    def test_existing_destination_is_preserved(self):
        self.output.mkdir()
        sentinel = self.output / "keep"
        sentinel.write_text("existing owner data")
        with self.assertRaises(FileExistsError):
            self.export()
        self.assertEqual(sentinel.read_text(), "existing owner data")

    def test_destination_symlink_is_preserved(self):
        target = self.root / "existing"
        target.mkdir()
        self.output.symlink_to(target, target_is_directory=True)
        with self.assertRaises(FileExistsError):
            self.export()
        self.assertTrue(self.output.is_symlink())
        self.assertEqual(list(target.iterdir()), [])

    def test_fifo_source_is_rejected_without_blocking(self):
        path = self.root / "fifo"
        os.mkfifo(path)
        self.inputs["vendor_image"] = path
        with self.assertRaises(oem.ProbeError):
            self.export()
        self.assertFalse(self.output.exists())

    def test_source_append_during_extraction_invalidates_receipt(self):
        original = oem.subprocess.run
        changed = False

        def mutate(*args, **kwargs):
            nonlocal changed
            result = original(*args, **kwargs)
            if not changed:
                with self.inputs["vendor_image"].open("ab") as stream:
                    stream.write(b"changed")
                changed = True
            return result

        with patch.object(oem.subprocess, "run", side_effect=mutate), self.assertRaises(
            oem.ProbeError
        ):
            self.export()
        self.assertFalse(self.output.exists())

    def test_missing_source_or_empty_manifest_is_rejected(self):
        for change in ("source", "files"):
            with self.subTest(change=change):
                saved = dict(self.data["sources"])
                if change == "source":
                    del self.data["sources"]["vendor_image"]
                else:
                    self.data["files"] = {}
                with self.assertRaises(oem.ProbeError):
                    self.export()
                self.assertFalse(self.output.exists())
                self.data["sources"] = saved


if __name__ == "__main__":
    unittest.main()
