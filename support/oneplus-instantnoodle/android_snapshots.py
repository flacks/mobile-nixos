"""Offline, digest-gated acquisition of embedded persistent Android snapshots.

Logical extents are interpreted by AOSP liblp tools. Persistent COW v1 follows
Linux drivers/md/dm-snap-persistent.c (area_location/read_exceptions). No mounts,
device-mapper mappings, Android merge operations or source writes are used.
"""

from contextlib import ExitStack
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import stat
import struct
import subprocess
import tempfile


def opened_source(stack, path, maximum):
    fd = os.open(path, os.O_RDONLY | os.O_CLOEXEC | os.O_NOFOLLOW | os.O_NONBLOCK)
    stack.callback(os.close, fd)
    info = os.fstat(fd)
    if not stat.S_ISREG(info.st_mode) or not 0 < info.st_size <= maximum:
        raise ValueError("Expected a bounded regular image")
    return fd, info


def unchanged(fd, before):
    now = os.fstat(fd)
    if (now.st_size, now.st_mtime_ns, now.st_ctime_ns) != (
        before.st_size,
        before.st_mtime_ns,
        before.st_ctime_ns,
    ):
        raise ValueError("Source changed during acquisition")


def read_exact(fd, offset, count):
    data = os.pread(fd, count, offset)
    if len(data) != count:
        raise ValueError("Truncated image")
    return data


def snapshot_exceptions(fd, cow_bytes, origin_bytes):
    magic, valid, version, sectors = struct.unpack("<4I", read_exact(fd, 0, 16))
    # Only the observed 4 KiB persistent format is qualified. In particular,
    # Android userspace/compressed COW formats must not become empty overlays.
    if (magic, valid, version, sectors) != (0x70416E53, 1, 1, 8):
        raise ValueError("Unsupported or invalid snapshot")
    chunk = 4096
    if cow_bytes % chunk or origin_bytes % chunk:
        raise ValueError("Unaligned snapshot source")
    stride = chunk // 16 + 1
    exceptions = {}
    used = set()
    for area_chunk in range(1, cow_bytes // chunk, stride):
        area = read_exact(fd, area_chunk * chunk, chunk)
        for offset in range(0, chunk, 16):
            old, new = struct.unpack_from("<QQ", area, offset)
            if new == 0:
                if any(area[offset:]):
                    raise ValueError("Nonzero snapshot terminator")
                return exceptions
            if (
                old >= origin_bytes // chunk
                or new >= cow_bytes // chunk
                or new % stride == 1
                or old in exceptions
                or new in used
            ):
                raise ValueError("Invalid snapshot exception")
            exceptions[old] = new
            used.add(new)
    raise ValueError("Missing snapshot terminator")


def materialize(origin, cow, target, expected):
    with ExitStack() as stack:
        origin_fd, origin_info = opened_source(stack, origin, 2 * 1024**3)
        cow_fd, cow_info = opened_source(stack, cow, 2 * 1024**3)
        if origin_info.st_size != expected["bytes"]:
            raise ValueError("Unexpected logical image size")
        exceptions = snapshot_exceptions(cow_fd, cow_info.st_size, origin_info.st_size)
        with target.open("xb+") as output:
            os.fchmod(output.fileno(), 0o400)
            for offset in range(0, origin_info.st_size, 1024**2):
                output.write(
                    read_exact(
                        origin_fd, offset, min(1024**2, origin_info.st_size - offset)
                    )
                )
            for old, new in sorted(exceptions.items()):
                output.seek(old * 4096)
                output.write(read_exact(cow_fd, new * 4096, 4096))
            output.flush()
            output.seek(0)
            digest = hashlib.file_digest(output, "sha256").hexdigest()
            if digest != expected["sha256"]:
                raise ValueError("Unrecognized resolved image")
            os.fsync(output.fileno())
        unchanged(origin_fd, origin_info)
        unchanged(cow_fd, cow_info)
    return {
        "format": "dm-persistent-v1",
        "chunk_bytes": 4096,
        "exceptions": len(exceptions),
    }


def acquire(super_image, slot, destination, manifest_path):
    manifest = json.loads(manifest_path.read_text())
    sources = manifest.get("sources", {})
    if manifest.get("schema") != 1 or set(sources) != {"vendor_image", "odm_image"}:
        raise ValueError("Unsupported logical image manifest")
    for entry in sources.values():
        if (
            not isinstance(entry.get("bytes"), int)
            or not 0 < entry["bytes"] <= 2 * 1024**3
            or entry["bytes"] % 4096
            or not re.fullmatch("[0-9a-f]{64}", entry.get("sha256", ""))
        ):
            raise ValueError("Invalid logical image identity")
    if slot not in ("a", "b"):
        raise ValueError("Explicit Android slot required")
    tools = {name: shutil.which(name) for name in ("lpdump", "lpunpack")}
    if not all(tools.values()):
        raise ValueError("Install android-tools")
    created = False
    with ExitStack() as stack:
        fd, info = opened_source(stack, super_image, 32 * 1024**3)
        # Never hash or copy adjacent Linux volumes or other super contents.
        prefix = read_exact(fd, 0, min(info.st_size, 1024**2))
        image = f"/proc/self/fd/{fd}"
        slot_arg = "--slot=" + str("ab".index(slot))
        result = subprocess.run(
            [tools["lpdump"], slot_arg, "--json", image],
            capture_output=True,
            pass_fds=(fd,),
            timeout=30,
            check=False,
        )
        if result.returncode:
            raise ValueError("Invalid logical metadata")
        layout = json.loads(result.stdout)
        devices = layout.get("block_devices", [])
        if (
            len(devices) != 1
            or devices[0].get("name") != "super"
            or int(devices[0]["size"]) != info.st_size
        ):
            raise ValueError("Unsupported physical image layout")
        partitions = layout.get("partitions", [])
        sizes = {p["name"]: int(p["size"]) for p in partitions}
        if len(sizes) != len(partitions):
            raise ValueError("Duplicate logical partition")
        names = [
            n + "_" + slot + suffix
            for n in ("vendor", "odm")
            for suffix in ("", "-cow")
        ]
        for name in names:
            if name not in sizes or not 0 < sizes[name] <= 2 * 1024**3:
                raise ValueError("Missing or oversized logical image")
            if (
                not name.endswith("-cow")
                and sizes[name] != sources[name.split("_")[0] + "_image"]["bytes"]
            ):
                raise ValueError("Unrecognized logical size")
        try:
            destination.mkdir(mode=0o700)
            created = True
            snapshots = {}
            with tempfile.TemporaryDirectory(
                prefix=".logical-", dir=destination
            ) as temporary:
                command = [tools["lpunpack"], slot_arg]
                command += ["--partition=" + name for name in names]
                result = subprocess.run(
                    command + [image, temporary],
                    capture_output=True,
                    pass_fds=(fd,),
                    timeout=300,
                    check=False,
                )
                if result.returncode:
                    raise ValueError("Logical image extraction failed")
                for name in ("vendor", "odm"):
                    snapshots[name] = materialize(
                        Path(temporary) / (name + "_" + slot + ".img"),
                        Path(temporary) / (name + "_" + slot + "-cow.img"),
                        destination / (name + ".img"),
                        sources[name + "_image"],
                    )
            unchanged(fd, info)
            if prefix != read_exact(fd, 0, len(prefix)):
                raise ValueError("Logical metadata changed")
            receipt = {
                "schema": 1,
                "component": "android-logical-image-acquisition",
                "device_writes": False,
                "runtime_substitution_qualified": False,
                "metadata_slot": "ab".index(slot),
                "android_slot": slot,
                "source_bytes": info.st_size,
                "metadata_prefix_sha256": hashlib.sha256(prefix).hexdigest(),
                "sources": sources,
                "snapshots": snapshots,
            }
            with (destination / "manifest.json").open("x") as stream:
                os.fchmod(stream.fileno(), 0o600)
                stream.write(json.dumps(receipt, indent=2) + "\n")
            return receipt
        except BaseException:
            if created:
                shutil.rmtree(destination)
            raise
