"""Fixed stock device and processor wire layouts, without DSP I/O."""

import struct
from . import processor as PROCESSOR
from . import processor as P
from . import cvd as CVD

DYNAMIC_COLUMNS = (
    CVD.COLUMNS[:3] + (("volume_index", 0x11358, 0xFFFFFFFF),) + CVD.COLUMNS[3:]
)


def device(parts, tx, rx):
    rows = PROCESSOR.AUDIT.records(parts["VDPILUT0"], 4)
    selected = [row for row in rows if row[:2] == (tx, rx)]
    if len(selected) != 1:
        raise ValueError("Missing or ambiguous device pair")
    parameters = PROCESSOR.parameter_data(
        parts, "VDPI", *selected[0][-2:], instance_aware=False
    )
    # The stock ACDB command appends TX/RX sound-device IDs for VP3 support.
    parameters += [
        ((0x130B0, 0, 0x130B5), struct.pack("<I", tx)),
        ((0x130B0, 0, 0x130B1), struct.pack("<I", rx)),
    ]
    result = bytearray()
    seen = set()
    for (module, instance, parameter), payload in parameters:
        if instance or (module, parameter) in seen:
            raise ValueError("Instance or duplicate parameter cannot be represented")
        if not payload or len(payload) > 0xFFFF or len(payload) % 4:
            raise ValueError("Device parameter must fit its aligned 16-bit size")
        seen.add((module, parameter))
        result.extend(struct.pack("<IIHH", module, parameter, len(payload), 0))
        result.extend(payload)
    return bytes(result), PROCESSOR.metadata(parameters)


def processor_tables(parts, kind, key):
    audit = P.processor(parts, kind, key)
    prefix, width, columns = (
        ("VSTI", 6, CVD.COLUMNS) if kind == "static" else ("VDYI", 5, DYNAMIC_COLUMNS)
    )
    selection = next(
        row
        for row in P.AUDIT.records(parts[prefix + "LUT0"], width)
        if row[:-2] == tuple(key)
    )
    offsets = P.block(parts[prefix + "OFST"], selection[-2], 2)
    common = P.block(parts[prefix + "CVD0"], selection[-1], len(columns))
    rows = [
        values + locations for values, locations in zip(common, offsets, strict=True)
    ]
    table, column_data, metadata = CVD.encode(
        rows, parts[prefix + "CDFT"], parts[prefix + "CDOT"], parts["DATAPOOL"], columns
    )
    metadata.update({"kind": kind, "lookup_key": list(key), "source_audit": audit})
    return table, column_data, metadata
