#!/usr/bin/env python3
"""Classify filtered OnePlus 8 OxygenOS 13 gauge evidence, without probing hardware."""

import json
import re
import sys


# Oplus charger/gauge_ic/oplus_bq27541.{c,h}. The proc label is the
# driver's classification, not necessarily a positive device ID.
LABELS = {"bq27411": "TI", "bq27541": "TI", "zy0602": "ZY", "zy0603": "ZY",
          "unknown": "UNKNOWN"}
MODELS = {0x0421: "bq27411", 0x0602: "zy0602", 0xA5FF: "zy0603",
          0xFFA5: "bq28z610"}


def classify(text):
    lines = text.splitlines()
    if not lines or lines.pop() != "complete":
        raise ValueError("incomplete capture")
    labels = {}
    probes = set()
    sources = set()
    for line in lines:
        field = re.fullmatch(r"(version|maker) ([a-zA-Z0-9]+)", line)
        if field:
            key, value = field.groups()
            if key in labels:
                raise ValueError("duplicate label")
            labels[key] = value
            continue
        match = re.fullmatch(
            r"(boot|kernel) probe ([0-9a-fA-F]{2,4}) ([0-9a-fA-F]{2,4}) ([01])", line)
        if not match:
            raise ValueError("unexpected record")
        source, code, fw, zy = match.groups()
        sources.add(source)
        probes.add((int(code, 16), int(fw, 16), int(zy)))
    label = labels.get("version")
    if labels and (label not in LABELS or labels.get("maker") != LABELS[label]):
        raise ValueError("partial or inconsistent gauge label")
    if len(probes) > 1:
        raise ValueError("conflicting probes or multiple gauges")
    result = dict(label=label, sources=sorted(sources), device_type=None,
                  firmware=None, family=None, evidence="unavailable")
    if not probes:
        if label in ("bq27411", "zy0602", "zy0603"):
            result.update(family=label, evidence="label-only")
        elif label:
            result.update(evidence="ambiguous-label")
        return result

    code, fw, zy = probes.pop()
    if not code or not fw or zy != (code == 0xA5FF):
        raise ValueError("invalid or inconsistent probe")
    family = MODELS.get(code)
    # The BQ28Z610 and unknown paths use the generic BQ27541 label in the vendor driver.
    expected = family if family in LABELS else "bq27541"
    if label and label != expected:
        raise ValueError("probe and label disagree")
    result.update(device_type=f"0x{code:04x}", firmware=f"0x{fw:04x}", family=family,
                  evidence="probe" if family else "unrecognized-type")
    return result


if __name__ == "__main__":
    try:
        data = sys.stdin.read(4097)
        if len(data) > 4096:
            raise ValueError("oversized capture")
        print(json.dumps(classify(data), sort_keys=True))
    except ValueError as exc:
        raise SystemExit(str(exc)) from None
