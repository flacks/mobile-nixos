"""Verify resolved Android image extraction and existing-exporter contracts."""

import hashlib
import json
from pathlib import Path
import shutil
import subprocess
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
    shutil.which("mkfs.erofs") and shutil.which("dump.erofs"),
    "erofs-utils is required",
)
class AndroidInputs(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.manifest = {"schema": 1, "sources": {}, "files": {}}
        self.inputs = {}
        self.fingerprint = {"schema": 1, "files": {}}
        for source in ("vendor", "odm"):
            tree = self.root / source
            tree.mkdir()
            names = (
                ["etc/acdbdata/adsp_avs_config.acdb"]
                if source == "vendor"
                else [
                    "vendor/firmware/gfp9608." + suffix
                    for suffix in ["mdt", *(f"b{i:02}" for i in range(8))]
                ]
            )
            for name in names:
                path = tree / name
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_bytes(("generic fixture " + name).encode())
                entry = identity(path)
                self.manifest["files"][source + "/" + name] = {
                    "source": source + "_image",
                    "path": "/" + name,
                    **entry,
                }
                if source == "odm":
                    self.fingerprint["files"][path.name] = entry
            (tree / "private-state").write_bytes(b"must not export")
            image = self.root / (source + ".img")
            subprocess.run(
                ["mkfs.erofs", "-T0", str(image), str(tree)],
                check=True,
                capture_output=True,
            )
            self.inputs[source + "_image"] = image
            self.manifest["sources"][source + "_image"] = identity(image)
        self.manifest_path = self.root / "manifest.json"
        self.output = self.root / "output"

    def export(self):
        self.manifest_path.write_text(json.dumps(self.manifest))
        return oem.export_android_inputs(self.inputs, self.output, self.manifest_path)

    def test_real_images_feed_existing_fingerprint_exporter(self):
        with patch.object(oem.subprocess, "run", wraps=oem.subprocess.run) as run:
            receipt = self.export()
        self.assertEqual(len(receipt["files"]), 10)
        self.assertFalse(receipt["device_writes"])
        self.assertFalse(receipt["private_state_exported"])
        for call in run.call_args_list:
            self.assertNotIn("--path=/private-state", call.args[0])
        manifest = self.root / "fingerprint.json"
        manifest.write_text(json.dumps(self.fingerprint))
        downstream = oem.export_fingerprint(
            self.output / "odm", self.root / "fingerprint", manifest
        )
        self.assertEqual(downstream["files"], self.fingerprint["files"])
        avs = self.output / "vendor/etc/acdbdata/adsp_avs_config.acdb"
        self.assertEqual(
            identity(avs),
            identity(self.root / "vendor/etc/acdbdata/adsp_avs_config.acdb"),
        )
        self.assertEqual(avs.stat().st_mode & 0o777, 0o400)
        for source, image in self.inputs.items():
            self.assertEqual(identity(image), self.manifest["sources"][source])

    def test_wrong_resolved_image_is_rejected_before_output(self):
        self.inputs["odm_image"] = self.inputs["vendor_image"]
        with self.assertRaises(oem.ProbeError):
            self.export()
        self.assertFalse(self.output.exists())

    def test_explicit_alternate_image_set_retains_the_same_payload_pins(self):
        self.manifest["source_variants"] = [dict(self.manifest["sources"])]
        self.manifest["sources"] = {
            key: {"bytes": entry["bytes"] + 4096, "sha256": "0" * 64}
            for key, entry in self.manifest["sources"].items()
        }
        receipt = self.export()
        self.assertEqual(receipt["sources"], self.manifest["source_variants"][0])
        self.assertEqual(receipt["files"], self.manifest["files"])

    def test_private_path_is_rejected_before_extraction(self):
        self.manifest["files"]["odm/vendor/firmware/gfp9608.mdt"][
            "path"
        ] = "/private-state"
        with patch.object(oem.subprocess, "run") as run, self.assertRaises(
            oem.ProbeError
        ):
            self.export()
        run.assert_not_called()
        self.assertFalse(self.output.exists())

    def test_missing_file_or_wrong_output_mapping_is_rejected(self):
        entry = self.manifest["files"].pop("odm/vendor/firmware/gfp9608.mdt")
        with self.assertRaises(oem.ProbeError):
            self.export()
        self.manifest["files"]["odm/vendor/firmware/gfp9608.b08"] = entry
        with self.assertRaises(oem.ProbeError):
            self.export()
        self.assertFalse(self.output.exists())


class ManifestCompatibility(unittest.TestCase):
    def test_production_inputs_match_existing_exporter_identities(self):
        root = Path(__file__).parent
        files = json.loads((root / "stock-android-inputs.json").read_text())["files"]
        fingerprint = json.loads((root / "stock-fingerprint.json").read_text())["files"]
        for name, expected in fingerprint.items():
            entry = files["odm/vendor/firmware/" + name]
            self.assertEqual({key: entry[key] for key in ("bytes", "sha256")}, expected)
        avs = json.loads((root / "stock-audio-pd.json").read_text())["sources"][
            "avs_config"
        ]
        entry = files["vendor/etc/acdbdata/adsp_avs_config.acdb"]
        self.assertEqual({key: entry[key] for key in ("bytes", "sha256")}, avs)


if __name__ == "__main__":
    unittest.main()
