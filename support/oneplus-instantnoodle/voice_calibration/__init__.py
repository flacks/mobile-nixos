"""Reproduce the accepted factory header/archive format from selected ACDB bytes.

Legacy comments are retained for the existing archive's byte identity. They do
not select a handset or substitute private calibration from another device.
"""

import io
import lzma
import tarfile
from . import acdb, cvd, tables


def array(name, blob, trailing=False):
    rows = [
        ", ".join(f"0x{byte:02x}" for byte in blob[i : i + 12])
        for i in range(0, len(blob), 12)
    ]
    return (
        f"static const u8 {name}[] = {{\n\t"
        + ",\n\t".join(rows)
        + ("," if trailing else "")
        + "\n};\n"
    )


def build(inputs):
    global_parts = acdb.sections(inputs["Global_cal.acdb"])
    speaker = acdb.sections(inputs["Speaker_cal.acdb"])
    if any(prop == 0x133B7 for prop, _ in acdb.records(global_parts["GPROPLUT"], 2)):
        raise ValueError("Offloaded parameters require a separate serializer")
    stream, columns, _ = cvd.build(global_parts)
    device, _ = tables.device(speaker, 11, 15)
    processor = []
    for kind, key in (("static", (11, 15, 48000, 48000)), ("dynamic", (11, 15, 0))):
        data, column_data, _ = tables.processor_tables(speaker, kind, key)
        processor.extend(
            [
                array(f"processor_{kind}_data", data),
                array(f"processor_{kind}_columns", column_data),
            ]
        )
    headers = {
        "oneplus8-voice-stream-data.h": (
            "/* Private diagnostic data from preserved Crystal base ACDB. */\n"
            + "\n".join(
                [
                    array("stream_data", stream, True),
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
            + "\n".join(processor)
        ).encode(),
    }
    output = io.BytesIO()
    with tarfile.open(fileobj=output, mode="w", format=tarfile.USTAR_FORMAT) as archive:
        for name, data in headers.items():
            member = tarfile.TarInfo(name)
            member.size = len(data)
            member.mode = 0o444
            archive.addfile(member, io.BytesIO(data))
    return headers, lzma.compress(output.getvalue(), preset=6, check=lzma.CHECK_CRC64)
