"""Validate selected processor rows before CVD serialization."""

import json
from . import acdb as AUDIT

MAX_ROWS = 4096
MAX_PARAMS = 4096


def block(data, offset, width):
    if offset % 4:
        raise ValueError("Unaligned table offset")
    count = AUDIT.words(data, offset, 1)[0]
    if not 1 <= count <= MAX_ROWS:
        raise ValueError("Unexpected row count")
    values = AUDIT.words(data, offset + 4, count * width)
    return [values[i : i + width] for i in range(0, len(values), width)]


def parameter_data(parts, prefix, definition_offset, data_offset, instance_aware=True):
    definitions = block(
        parts[prefix + "CDFT"], definition_offset, 3 if instance_aware else 2
    )
    offsets = block(parts[prefix + "CDOT"], data_offset, 1)
    if len(definitions) != len(offsets) or len(definitions) > MAX_PARAMS:
        raise ValueError("Mismatched parameter counts")
    result = []
    keys = set()
    for definition, (offset,) in zip(definitions, offsets, strict=True):
        # ACDB data pools may be unaligned; CVD serialization adds padding later.
        if instance_aware:
            module, instance, parameter = definition
        else:
            module, parameter = definition
            instance = 0
        if instance > 0xFFFF:
            raise ValueError("Instance cannot be represented without loss")
        key = (module, instance, parameter)
        if key in keys:
            raise ValueError("Duplicate module/instance/parameter")
        keys.add(key)
        pool = parts["DATAPOOL"]
        size = AUDIT.words(pool, offset, 1)[0]
        if size > 1024 * 1024 or offset + 4 + size > len(pool):
            raise ValueError("Truncated or excessive parameter")
        payload = pool[offset + 4 : offset + 4 + size]
        result.append((key, payload))
    return result


def metadata(parameters):
    return [
        {
            "module": hex(key[0]),
            "instance": key[1],
            "parameter": hex(key[2]),
            "bytes": len(payload),
            "sha256": AUDIT.digest(payload),
        }
        for key, payload in parameters
    ]


def processor(parts, kind, key):
    if kind not in ("static", "dynamic"):
        raise ValueError("Unknown table kind")
    prefix, width, columns = ("VSTI", 6, 7) if kind == "static" else ("VDYI", 5, 8)
    if len(key) != width - 2:
        raise ValueError("Incorrect lookup key width")
    matches = [
        row
        for row in AUDIT.records(parts[prefix + "LUT0"], width)
        if row[:-2] == tuple(key)
    ]
    if len(matches) != 1:
        raise ValueError("Missing or ambiguous device configuration")
    offset, common_offset = matches[0][-2:]
    offsets = block(parts[prefix + "OFST"], offset, 2)
    common = block(parts[prefix + "CVD0"], common_offset, columns)
    if len(offsets) != len(common):
        raise ValueError("Common and offset row counts disagree")
    if len(set(common)) != len(common):
        raise ValueError("Duplicate column keys")
    rows = []
    unique = {}
    for keys, (cdft, cdot) in zip(common, offsets, strict=True):
        params = parameter_data(parts, prefix, cdft, cdot)
        row = {"columns_raw": list(keys), "parameters": metadata(params)}
        rows.append(row)
        for parameter, payload in params:
            unique[(*parameter, AUDIT.digest(payload))] = len(payload)
    return {
        "lookup_key": list(key),
        "rows": len(rows),
        "columns": columns,
        "column_values": [sorted({row[i] for row in common}) for i in range(columns)],
        "unique_parameter_payloads": len(unique),
        "unique_parameter_bytes": sum(unique.values()),
        "modules": sorted({hex(k[0]) for k in unique}),
        "instances": sorted({k[1] for k in unique}),
        "content_sha256": AUDIT.digest(
            json.dumps(rows, sort_keys=True, separators=(",", ":")).encode()
        ),
    }
