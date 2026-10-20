"""Bounded ACDB sections and lookup records; no Android runtime state."""

import hashlib
import struct


def digest(data):
    return hashlib.sha256(data).hexdigest()


def words(data, offset, count):
    if offset < 0 or count < 0 or offset + count * 4 > len(data):
        raise ValueError("ACDB reference extends outside its section")
    return struct.unpack_from(f"<{count}I", data, offset)


def sections(data):
    if not 32 <= len(data) <= 16 * 1024 * 1024:
        raise ValueError("Unexpected ACDB size")
    if data[:16] != b"QCMSNDDB" + bytes(8):
        raise ValueError("Unexpected ACDB magic")
    if data[16:24] not in (b"GCDB" + bytes(4), b"AVDB" + bytes(4)):
        raise ValueError("Unsupported ACDB type")
    if words(data, 24, 2) != (len(data) - 32, len(data) - 32):
        raise ValueError("Compressed or inconsistent ACDB length")
    result = {}
    offset = 32
    while offset < len(data):
        if offset + 12 > len(data):
            raise ValueError("Truncated section header")
        name = data[offset : offset + 8].decode("ascii")
        size = words(data, offset + 8, 1)[0]
        offset += 12
        if name in result or offset + size > len(data):
            raise ValueError("Duplicate or truncated section")
        result[name] = data[offset : offset + size]
        offset += size
    return result


def records(data, width):
    count = words(data, 0, 1)[0]
    if len(data) != 4 + count * width * 4:
        raise ValueError("Lookup table record size differs")
    return [words(data, 4 + index * width * 4, width) for index in range(count)]
