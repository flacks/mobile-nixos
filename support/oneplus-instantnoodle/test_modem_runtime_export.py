"""Stock modem runtime export must never read adjacent private FAT files."""

import contextlib
import hashlib
import io
import json
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest
from unittest.mock import patch

import oneplus8_oem as oem

PATHS = {"firmware.bin": "/image/modem_pr/so/662_0_0.mbn"}
for kind in ("hw", "sw"):
    for suffix in ("dig", "txt"):
        name = f"mbn_{kind}.{suffix}"
        PATHS[name] = f"/image/modem_pr/mcfg/configs/mcfg_{kind}/{name}"


def identity(path):
    with path.open("rb") as stream:
        digest = hashlib.file_digest(stream, "sha256").hexdigest()
    return {"bytes": path.stat().st_size, "sha256": digest}


@unittest.skipUnless(
    all(shutil.which(n) for n in ("mformat", "mmd", "mcopy", "mtype")),
    "mtools required",
)
class ModemRuntime(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.image = self.root / "modem.img"
        self.image.write_bytes(bytes(4 * 1024**2))
        subprocess.run(
            ["mformat", "-i", str(self.image), "::"], check=True, capture_output=True
        )
        made = set()
        self.files = {}
        for name, source in PATHS.items():
            parts = Path(source).parts[1:-1]
            for count in range(1, len(parts) + 1):
                directory = "/" + "/".join(parts[:count])
                if directory not in made:
                    subprocess.run(
                        ["mmd", "-i", str(self.image), "::" + directory],
                        check=True,
                        capture_output=True,
                    )
                    made.add(directory)
            path = self.root / name
            path.write_bytes(("generic fixture " + name).encode())
            subprocess.run(
                ["mcopy", "-i", str(self.image), str(path), "::" + source],
                check=True,
                capture_output=True,
            )
            self.files[name] = {
                "source": "modem_image",
                "path": source,
                **identity(path),
            }
        private = self.root / "private.bin"
        private.write_bytes(b"private adjacent state")
        subprocess.run(
            ["mcopy", "-i", str(self.image), str(private), "::/private.bin"],
            check=True,
            capture_output=True,
        )
        self.manifest = {
            "schema": 1,
            "sources": {"modem_image": identity(self.image)},
            "files": self.files,
        }
        self.output = self.root / "output"

    def export(self):
        (self.root / "stock-modem-runtime.json").write_text(json.dumps(self.manifest))
        text = io.StringIO()
        argv = [
            "owner-tools",
            "export-modem-runtime",
            "--modem-image",
            str(self.image),
            "--output",
            str(self.output),
        ]
        with patch.object(oem, "__file__", str(self.root / "oneplus8_oem.py")), patch(
            "sys.argv", argv
        ), contextlib.redirect_stdout(text):
            try:
                code = oem.main()
            except SystemExit as exc:
                code = exc.code
        return code, text.getvalue()

    def test_runtime_files_are_reproduced_without_adjacent_private_state(self):
        before = identity(self.image)
        with patch.object(oem.subprocess, "run", wraps=subprocess.run) as run:
            code, text = self.export()
        self.assertEqual(code, 0, text)
        for name in PATHS:
            self.assertEqual(identity(self.output / name), identity(self.root / name))
        self.assertEqual(identity(self.image), before)
        self.assertEqual(
            set(p.name for p in self.output.iterdir()), set(PATHS) | {"manifest.json"}
        )
        self.assertEqual(
            {call.args[0][-1] for call in run.call_args_list},
            {"::" + path for path in PATHS.values()},
        )

    def test_path_redirection_and_extra_files_are_rejected_before_reading(self):
        for kind in ("redirect", "extra"):
            with self.subTest(kind=kind):
                entry = dict(self.manifest["files"]["firmware.bin"])
                entry["path"] = "/private.bin"
                self.manifest["files"][
                    "firmware.bin" if kind == "redirect" else "private.bin"
                ] = entry
                with patch.object(oem.subprocess, "run") as run:
                    code, _ = self.export()
                self.assertNotEqual(code, 0)
                run.assert_not_called()
                self.assertFalse(self.output.exists())

    def test_wrong_payload_and_source_hashes_remove_or_avoid_output(self):
        for section, name in (("files", "firmware.bin"), ("sources", "modem_image")):
            with self.subTest(section=section):
                self.manifest[section][name]["sha256"] = "0" * 64
                code, _ = self.export()
                self.assertNotEqual(code, 0)
                self.assertFalse(self.output.exists())


if __name__ == "__main__":
    unittest.main()
