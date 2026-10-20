"""Regenerate private voice headers from synthetic stock ACDB, with no DSP I/O."""

import contextlib
import hashlib
import io
import json
import lzma
from pathlib import Path
import shutil
import struct
import subprocess
import tarfile
import tempfile
import unittest
from unittest.mock import patch

import oneplus8_oem as oem


def pack(*values):
    return struct.pack("<" + "I" * len(values), *values)


COLUMNS = [
    (0x11350, 0x1135E),
    (0x11352, 0),
    (0x11351, 0),
    (0x13082, 0x13085),
    (0x13083, 0x13085),
    (0x13081, 0x10FC0),
    (0x13084, 0x1308A),
]
KEYS = [na for _, na in COLUMNS]


def source_parts():
    global_parts = {
        "VS2ILUT0": pack(1, *KEYS, 0, 0),
        "VS2ICDFT": pack(1, 0x1000, 0, 0x2000),
        "VS2ICDOT": pack(1, 0),
        "DATAPOOL": pack(4) + b"data",
        "GPROPLUT": pack(0),
    }
    speaker = {
        "DATAPOOL": pack(4) + b"data",
        "VDPILUT0": pack(1, 11, 15, 0, 0),
        "VDPICDFT": pack(1, 0x1000, 0x2000),
        "VDPICDOT": pack(1, 0),
    }
    for prefix, route, keys in (
        ("VSTI", [11, 15, 48000, 48000], KEYS),
        ("VDYI", [11, 15, 0], KEYS[:3] + [0] + KEYS[3:]),
    ):
        speaker.update(
            {
                prefix + "LUT0": pack(1, *route, 0, 0),
                prefix + "OFST": pack(1, 0, 0),
                prefix + "CVD0": pack(1, *keys),
                prefix + "CDFT": pack(1, 0x1000, 0, 0x2000),
                prefix + "CDOT": pack(1, 0),
            }
        )
    return global_parts, speaker


def acdb(parts, kind):
    body = b"".join(
        name.encode() + pack(len(value)) + value for name, value in parts.items()
    )
    return b"QCMSNDDB" + bytes(8) + kind + bytes(4) + pack(len(body), len(body)) + body


def cvd_reference(keys):
    # One LUT row, one instance-aware definition, one offset and one 4-byte value.
    lut = pack(1, *keys, 0, 0)
    definition = pack(1) + struct.pack("<IHHI", 0x1000, 0, 0, 0x2000)
    offsets, data = pack(1, 0), pack(4) + b"data"
    return pack(1, 1) + b"".join(
        pack(len(x)) + x for x in (lut, definition, offsets, data)
    )


def array(name, blob, trailing):
    rows = [
        ", ".join(f"0x{x:02x}" for x in blob[i : i + 12])
        for i in range(0, len(blob), 12)
    ]
    return (
        f"static const u8 {name}[] = {{\n\t"
        + ",\n\t".join(rows)
        + ("," if trailing else "")
        + "\n};\n"
    )


def expected_outputs():
    columns = pack(7) + b"".join(
        pack(identifier, 0x1135C, na) for identifier, na in COLUMNS
    )
    dynamic = COLUMNS[:3] + [(0x11358, 0xFFFFFFFF)] + COLUMNS[3:]
    dynamic_columns = pack(8) + b"".join(
        pack(identifier, 0x1135C, na) for identifier, na in dynamic
    )
    device = b"".join(
        struct.pack("<IIHHI", module, parameter, 4, 0, value)
        for module, parameter, value in [
            (0x1000, 0x2000, 0x61746164),
            (0x130B0, 0x130B5, 11),
            (0x130B0, 0x130B1, 15),
        ]
    )
    headers = {
        "oneplus8-voice-stream-data.h": (
            "/* Private diagnostic data from preserved Crystal base ACDB. */\n"
            + "\n".join(
                [
                    array("stream_data", cvd_reference(KEYS), True),
                    array("stream_columns", columns, True),
                ]
            )
        ).encode(),
        "oneplus8-voice-device-data.h": (
            "/* Private factory TX 11 / RX 15 device configuration; generated from validated wire payload. */\n"
            + array("device_data", device, True)
        ).encode(),
        "oneplus8-voice-processor-data.h": (
            "/* Private factory calibration; do not redistribute. */\n"
            + "\n".join(
                [
                    array("processor_static_data", cvd_reference(KEYS), False),
                    array("processor_static_columns", columns, False),
                    array(
                        "processor_dynamic_data",
                        cvd_reference(KEYS[:3] + [0] + KEYS[3:]),
                        False,
                    ),
                    array("processor_dynamic_columns", dynamic_columns, False),
                ]
            )
        ).encode(),
    }
    stream = io.BytesIO()
    with tarfile.open(fileobj=stream, mode="w", format=tarfile.USTAR_FORMAT) as archive:
        for name, data in headers.items():
            info = tarfile.TarInfo(name)
            info.mode = 0o444
            info.size = len(data)
            archive.addfile(info, io.BytesIO(data))
    return headers, lzma.compress(stream.getvalue())


def identity(data):
    return {"bytes": len(data), "sha256": hashlib.sha256(data).hexdigest()}


@unittest.skipUnless(
    shutil.which("mkfs.erofs") and shutil.which("dump.erofs"), "erofs-utils required"
)
class VoiceCalibration(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.tree = self.root / "odm"
        (self.tree / "etc/acdbdata").mkdir(parents=True)
        self.parts = source_parts()
        for name, parts, kind in [
            ("Global", self.parts[0], b"GCDB"),
            ("Speaker", self.parts[1], b"AVDB"),
        ]:
            (self.tree / f"etc/acdbdata/{name}_cal.acdb").write_bytes(acdb(parts, kind))
        (self.tree / "private-state").write_bytes(b"never export")
        self.image = self.root / "odm.img"
        self.output = self.root / "output"
        self.headers, self.archive = expected_outputs()
        self.make_image()
        self.manifest = {
            "schema": 1,
            "sources": {"odm_image": identity(self.image.read_bytes())},
            "files": {
                name
                + "_cal.acdb": {
                    "source": "odm_image",
                    "path": f"/etc/acdbdata/{name}_cal.acdb",
                    **identity(
                        (self.tree / f"etc/acdbdata/{name}_cal.acdb").read_bytes()
                    ),
                }
                for name in ("Global", "Speaker")
            },
            "headers": {name: identity(data) for name, data in self.headers.items()},
            "archive": {
                "name": "oneplus8-voice-calibration-v1.tar.xz",
                **identity(self.archive),
            },
        }

    def make_image(self):
        subprocess.run(
            ["mkfs.erofs", "-T0", str(self.image), str(self.tree)],
            check=True,
            capture_output=True,
        )

    def export(self):
        (self.root / "stock-voice-calibration.json").write_text(
            json.dumps(self.manifest)
        )
        argv = [
            "owner-tools",
            "export-voice-calibration",
            "--odm-image",
            str(self.image),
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

    def test_regenerates_exact_headers_and_archive_without_private_adjacent_files(self):
        before = self.image.read_bytes()
        with patch.object(oem.subprocess, "run", wraps=subprocess.run) as run:
            code, text = self.export()
        self.assertEqual(code, 0, text)
        for name, data in self.headers.items():
            self.assertEqual((self.output / name).read_bytes(), data)
        self.assertEqual(
            (self.output / "oneplus8-voice-calibration-v1.tar.xz").read_bytes(),
            self.archive,
        )
        self.assertEqual(self.image.read_bytes(), before)
        self.assertEqual(
            {a.args[0][2] for a in run.call_args_list},
            {
                "--path=/etc/acdbdata/Global_cal.acdb",
                "--path=/etc/acdbdata/Speaker_cal.acdb",
            },
        )
        self.assertEqual(
            {p.name for p in self.output.iterdir()},
            set(self.headers)
            | {"oneplus8-voice-calibration-v1.tar.xz", "manifest.json"},
        )

    def assert_failed(self):
        code, text = self.export()
        self.assertNotEqual(code, 0)
        self.assertFalse(self.output.exists())
        self.assertFalse(json.loads(text)["complete"])
        self.assertNotIn(str(self.root), text)

    def test_source_and_generated_hash_failures_never_publish_output(self):
        for entry in (
            self.manifest["sources"]["odm_image"],
            self.manifest["files"]["Global_cal.acdb"],
            self.manifest["headers"]["oneplus8-voice-stream-data.h"],
            self.manifest["archive"],
        ):
            with self.subTest(entry=entry):
                old = entry["sha256"]
                entry["sha256"] = "0" * 64
                self.assert_failed()
                entry["sha256"] = old

    def test_private_path_and_output_traversal_are_rejected_before_extraction(self):
        self.manifest["files"]["Global_cal.acdb"]["path"] = "/private-state"
        with patch.object(oem.subprocess, "run") as run:
            self.assert_failed()
        run.assert_not_called()
        self.manifest["files"]["Global_cal.acdb"][
            "path"
        ] = "/etc/acdbdata/Global_cal.acdb"
        self.manifest["archive"]["name"] = "../escape.tar.xz"
        with patch.object(oem.subprocess, "run") as run:
            self.assert_failed()
        run.assert_not_called()

    def test_existing_destination_is_preserved(self):
        self.output.mkdir()
        keep = self.output / "owner-data"
        keep.write_text("keep")
        code, _ = self.export()
        self.assertNotEqual(code, 0)
        self.assertEqual(keep.read_text(), "keep")
        self.assertEqual(list(self.output.iterdir()), [keep])

    def test_outputs_are_private_and_read_only(self):
        code, text = self.export()
        self.assertEqual(code, 0, text)
        self.assertEqual(self.output.stat().st_mode & 0o777, 0o700)
        for path in self.output.iterdir():
            self.assertEqual(
                path.stat().st_mode & 0o777,
                0o600 if path.name == "manifest.json" else 0o400,
            )

    def test_write_failure_cleans_only_new_output(self):
        real_open = Path.open

        def fail(path, *args, **kwargs):
            if path == self.output / "oneplus8-voice-processor-data.h":
                raise OSError("simulated output failure")
            return real_open(path, *args, **kwargs)

        with patch.object(Path, "open", fail):
            self.assert_failed()

    def test_changed_source_is_rejected_without_final_output(self):
        real_run = subprocess.run

        def change(args, **kwargs):
            result = real_run(args, **kwargs)
            with self.image.open("ab") as stream:
                stream.write(b"changed")
            return result

        with patch.object(oem.subprocess, "run", side_effect=change):
            self.assert_failed()


class WireValidation(unittest.TestCase):
    def setUp(self):
        from voice_calibration import acdb as parser, build, cvd, tables

        self.parser, self.build, self.cvd, self.tables = parser, build, cvd, tables

    def test_wire_tables_and_archive_match_independent_small_reference(self):
        g, s = source_parts()
        headers, archive = self.build(
            {"Global_cal.acdb": acdb(g, b"GCDB"), "Speaker_cal.acdb": acdb(s, b"AVDB")}
        )
        self.assertEqual((headers, archive), expected_outputs())

    def test_parser_rejects_bad_magic_length_duplicate_and_truncation(self):
        g, _ = source_parts()
        good = acdb(g, b"GCDB")
        for bad in (
            bytes(32),
            good[:-1],
            good[:24] + pack(1, 2) + good[32:],
            good + b"short",
        ):
            with self.subTest(size=len(bad)), self.assertRaises(ValueError):
                self.parser.sections(bad)
        repeated = good[32:] + b"DATAPOOL" + pack(4) + b"more"
        with self.assertRaises(ValueError):
            self.parser.sections(
                good[:24] + pack(len(repeated), len(repeated)) + repeated
            )

    def test_unaligned_parameter_payloads_are_padded_in_cvd(self):
        g, _ = source_parts()
        g["DATAPOOL"] = pack(3) + b"abc"
        table, _, _ = self.cvd.build(g)
        self.assertTrue(table.endswith(pack(4) + b"abc" + bytes(1)))

    def test_duplicate_keys_lossy_instances_and_bad_references_fail(self):
        for mutation in (
            "duplicate",
            "instance",
            "unaligned",
            "truncated",
            "parameter",
        ):
            g, _ = source_parts()
            if mutation == "duplicate":
                g["VS2ILUT0"] = pack(2, *KEYS, 0, 0, *KEYS, 0, 0)
            if mutation == "instance":
                g["VS2ICDFT"] = pack(1, 0x1000, 0x10000, 0x2000)
            if mutation == "unaligned":
                g["VS2ILUT0"] = pack(1, *KEYS, 1, 0)
            if mutation == "truncated":
                g["DATAPOOL"] = pack(100) + b"data"
            if mutation == "parameter":
                g["VS2ICDFT"] = pack(2, 0x1000, 0, 0x2000, 0x1000, 0, 0x2000)
                g["VS2ICDOT"] = pack(2, 0, 0)
            with self.subTest(mutation=mutation), self.assertRaises(ValueError):
                self.cvd.build(g)

    def test_processor_rejects_unknown_ambiguous_and_mismatched_rows(self):
        for mutation in ("missing", "duplicate", "count"):
            _, s = source_parts()
            if mutation == "missing":
                s["VSTILUT0"] = pack(1, 99, 15, 48000, 48000, 0, 0)
            if mutation == "duplicate":
                s["VSTILUT0"] = pack(2, *([11, 15, 48000, 48000, 0, 0] * 2))
            if mutation == "count":
                s["VSTICVD0"] = pack(0)
            with self.subTest(mutation=mutation), self.assertRaises(ValueError):
                self.tables.processor_tables(s, "static", (11, 15, 48000, 48000))

    def test_offloaded_parameters_are_not_silently_ignored(self):
        g, s = source_parts()
        g["GPROPLUT"] = pack(1, 0x133B7, 0)
        with self.assertRaisesRegex(ValueError, "Offloaded"):
            self.build(
                {
                    "Global_cal.acdb": acdb(g, b"GCDB"),
                    "Speaker_cal.acdb": acdb(s, b"AVDB"),
                }
            )


if __name__ == "__main__":
    unittest.main()
