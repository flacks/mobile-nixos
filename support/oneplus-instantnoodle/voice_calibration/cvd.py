"""Stock CVD 1.1 instance-aware serialization with rebased parameter pools."""

import struct
from . import acdb as AUDIT

COLUMNS = (
    ("network", 0x11350, 0x1135E),
    ("tx_pp_rate", 0x11352, 0),
    ("rx_pp_rate", 0x11351, 0),
    ("tx_vocoder_mode", 0x13082, 0x13085),
    ("rx_vocoder_mode", 0x13083, 0x13085),
    ("media", 0x13081, 0x10FC0),
    ("feature", 0x13084, 0x1308A),
)


def pack(*values):
    return struct.pack(f"<{len(values)}I", *values)


def encode(rows, definitions_source, offsets_source, pool, columns):
    """Encode instance-aware CVD rows with checked references and rebased pools."""
    if not 1 <= len(rows) <= 4096 or len(columns) not in (7, 8):
        raise ValueError("Unexpected CVD row or column count")
    if any(len(row) != len(columns) + 2 for row in rows):
        raise ValueError("Wrong CVD row width")
    if len({tuple(row[:-2]) for row in rows}) != len(rows):
        raise ValueError("Duplicate column keys")
    module_ids = set()
    output = {name: bytearray() for name in ("lut", "cdft", "cdot", "data")}
    mapped = {name: {} for name in ("cdft", "cdot", "data")}

    def append(name, source_offset, payload):
        if source_offset not in mapped[name]:
            mapped[name][source_offset] = len(output[name])
            output[name].extend(payload)
        return mapped[name][source_offset]

    output["lut"].extend(pack(len(rows)))
    for row in rows:
        cdft_offset, cdot_offset = row[-2:]
        if cdft_offset % 4 or cdot_offset % 4:
            raise ValueError("Unaligned definition or offset block")
        count = AUDIT.words(definitions_source, cdft_offset, 1)[0]
        if (
            not 1 <= count <= 4096
            or count != AUDIT.words(offsets_source, cdot_offset, 1)[0]
        ):
            raise ValueError("Definition and data counts disagree")
        definitions = AUDIT.words(definitions_source, cdft_offset + 4, count * 3)
        offsets = AUDIT.words(offsets_source, cdot_offset + 4, count)
        parameter_keys = [
            tuple(definitions[i : i + 3]) for i in range(0, len(definitions), 3)
        ]
        if len(set(parameter_keys)) != count:
            raise ValueError("Duplicate module/instance/parameter")
        cdft = bytearray(pack(count))
        for index in range(count):
            module, instance, parameter = definitions[index * 3 : index * 3 + 3]
            if instance > 0xFFFF:
                raise ValueError("Instance needs a policy beyond lossless conversion")
            module_ids.add(f"0x{module:08x}")
            cdft.extend(struct.pack("<IHHI", module, instance, 0, parameter))
        rebased = []
        for offset in offsets:
            size = AUDIT.words(pool, offset, 1)[0]
            if size > 1024 * 1024 or offset + 4 + size > len(pool):
                raise ValueError("Truncated or excessive parameter")
            data = pool[offset + 4 : offset + 4 + size]
            # CVD stores the padded size; the source ACDB may be unaligned.
            padded = data + bytes((-size) % 4)
            rebased.append(append("data", offset, pack(len(padded)) + padded))
        output["lut"].extend(
            pack(
                *row[:-2],
                append("cdft", cdft_offset, cdft),
                append("cdot", cdot_offset, pack(count, *rebased)),
            )
        )
    if sum(map(len, output.values())) > 1024 * 1024:
        raise ValueError("CVD table exceeds diagnostic size bound")
    table = pack(1, 1) + b"".join(
        pack(len(output[name])) + output[name]
        for name in ("lut", "cdft", "cdot", "data")
    )
    column_blob = pack(len(columns)) + b"".join(
        pack(identifier, 0x1135C, na) for _, identifier, na in columns
    )
    metadata = {
        "format": "CVD 1.1, instance-aware, preserved base data only",
        "firmware_acceptance": "not tested; no registration performed",
        "rows": len(rows),
        "table_bytes": len(table),
        "table_sha256": AUDIT.digest(table),
        "columns_bytes": len(column_blob),
        "columns_sha256": AUDIT.digest(column_blob),
        "section_bytes": {key: len(value) for key, value in output.items()},
        "unique_blocks": {key: len(value) for key, value in mapped.items()},
        "columns": [
            {
                "name": name,
                "id": hex(identifier),
                "na": hex(na),
                "values": sorted({row[index] for row in rows}),
            }
            for index, (name, identifier, na) in enumerate(columns)
        ],
        "module_ids": sorted(module_ids),
        "media_is_wildcard_in_all_rows": all(
            row[next(i for i, column in enumerate(columns) if column[0] == "media")]
            == 0x10FC0
            for row in rows
        ),
    }
    return table, column_blob, metadata


def build(parts):
    return encode(
        AUDIT.records(parts["VS2ILUT0"], 9),
        parts["VS2ICDFT"],
        parts["VS2ICDOT"],
        parts["DATAPOOL"],
        COLUMNS,
    )
