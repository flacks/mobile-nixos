"""Acquire only one handset's sensor inputs from an offline persist image."""

from contextlib import ExitStack
import gzip
import hashlib
import io
import json
import os
from pathlib import Path
import re
import resource
import shutil
import stat
import struct
import subprocess
import tarfile
import tempfile

from android_snapshots import opened_source, unchanged, read_exact

PERSIST_BYTES = 32 * 1024 * 1024
MAX_FILES = 8192
MAX_FILE_BYTES = 1024 * 1024
MAX_TOTAL_BYTES = 16 * 1024 * 1024


def digest(fd, size):
    result = hashlib.sha256()
    for offset in range(0, size, 1024 * 1024):
        result.update(read_exact(fd, offset, min(1024 * 1024, size - offset)))
    return result.hexdigest()


def identity(data):
    return {"bytes": len(data), "sha256": hashlib.sha256(data).hexdigest()}


class PersistReader:
    def __init__(self, fd):
        self.fd = fd
        self.program = shutil.which("debugfs")
        if not self.program:
            raise ValueError("e2fsprogs is required")
        superblock = read_exact(fd, 1024, 1024)
        magic, state = struct.unpack_from("<HH", superblock, 56)
        features = struct.unpack_from("<I", superblock, 96)[0]
        if magic != 0xEF53 or state != 1 or features & 4:
            raise ValueError(
                "Persist must be a clean ext filesystem without journal replay"
            )
        self._stat(2, "directory")

    def _run(self, request, maximum):
        # Requests contain only fixed commands and validated integer inode IDs.
        # debugfs defaults to read-only; the held source descriptor is O_RDONLY.
        with tempfile.TemporaryFile() as output, tempfile.TemporaryFile() as errors:

            def limit():
                resource.setrlimit(resource.RLIMIT_FSIZE, (maximum, maximum))

            result = subprocess.run(
                [self.program, "-R", request, f"/proc/self/fd/{self.fd}"],
                stdout=output,
                stderr=errors,
                pass_fds=(self.fd,),
                env=dict(os.environ, LC_ALL="C"),
                timeout=30,
                preexec_fn=limit,
            )
            errors.seek(0)
            message = errors.read(maximum + 1)
            if result.returncode or not re.fullmatch(rb"debugfs [^\n]+\n", message):
                raise ValueError("Filesystem inspection failed")
            output.seek(0)
            value = output.read(maximum + 1)
            if len(value) > maximum:
                raise ValueError("Filesystem output exceeds its bound")
            return value

    def _stat(self, inode, kind):
        value = self._run(f"stat <{inode}>", 16384).decode("ascii")
        header = re.search(r"^Inode: (\d+) +Type: (\w+) +Mode:", value, re.M)
        links = re.search(r"^Links: (\d+) +Blockcount:", value, re.M)
        size = re.search(r"^User:.*? +Size: (\d+)$", value, re.M)
        if (
            not header
            or int(header[1]) != inode
            or header[2] != kind
            or not links
            or not size
        ):
            raise ValueError("Unexpected inode metadata")
        return int(size[1]), int(links[1])

    def directory(self, inode):
        self._stat(inode, "directory")
        data = self._run(f"ls -p <{inode}>", 4 * 1024 * 1024).decode("ascii")
        entries = {}
        for line in data.splitlines():
            if not line:
                continue
            match = re.fullmatch(
                r"/(\d+)/([0-7]{5,7})/(\d+)/(\d+)/([^/\n]*)/(\d*)/", line
            )
            if not match:
                raise ValueError("Malformed directory entry")
            number, mode, name, size = (
                int(match[1]),
                int(match[2], 8),
                match[5],
                match[6],
            )
            if name in (".", ".."):
                continue
            if not number or not name or name in entries:
                raise ValueError("Unsafe or duplicate directory entry")
            entries[name] = (number, mode, int(size) if size else None)
            if len(entries) > MAX_FILES:
                raise ValueError("Too many directory entries")
        return entries

    def lookup(self, path, kind):
        inode = 2
        components = path.strip("/").split("/")
        for index, name in enumerate(components):
            entry = self.directory(inode).get(name)
            expected = kind if index == len(components) - 1 else stat.S_IFDIR
            if entry is None or stat.S_IFMT(entry[1]) != expected:
                raise ValueError("Missing or unsupported sensor path")
            inode = entry[0]
        return entry

    def file(self, entry, maximum=MAX_FILE_BYTES):
        inode, mode, declared = entry
        if not stat.S_ISREG(mode):
            raise ValueError("Sensor inputs must be regular files")
        size, links = self._stat(inode, "regular")
        if size != declared or not 0 <= size <= maximum or links != 1:
            raise ValueError("Invalid sensor file size or link count")
        # Leave enough room for debugfs's version banner even for empty files.
        data = self._run(f"cat <{inode}>", max(size, 1024))
        if len(data) != size:
            raise ValueError("Incomplete sensor file")
        return data

    def files(self):
        registry_entry = self.lookup("/sensors/registry/registry", stat.S_IFDIR)
        entries = self.directory(registry_entry[0])
        if not entries:
            raise ValueError("Sensor registry is empty")
        registry = {}
        total = 0
        for name, entry in sorted(entries.items()):
            if not re.fullmatch(r"[A-Za-z0-9_][A-Za-z0-9_.-]{0,254}", name):
                raise ValueError("Unsafe registry filename")
            data = self.file(entry)
            total += len(data)
            if total > MAX_TOTAL_BYTES:
                raise ValueError("Sensor registry exceeds size limit")
            registry["registry/" + name] = data
        config = {}
        for name, path in (
            ("sns_reg_version", "/sensors/registry/sns_reg_version"),
            ("cali_coe", "/engineermode/cali_coe"),
        ):
            config[name] = self.file(self.lookup(path, stat.S_IFREG), 16384)
            if not config[name]:
                raise ValueError("Required sensor configuration is empty")
        return registry, config


def archive(files):
    output = io.BytesIO()
    with tarfile.open(fileobj=output, mode="w", format=tarfile.USTAR_FORMAT) as tar:
        for name, data in sorted(files.items()):
            member = tarfile.TarInfo(name)
            member.size = len(data)
            member.mode = 0o600
            tar.addfile(member, io.BytesIO(data))
    return gzip.compress(output.getvalue(), mtime=0)


def export(persist, sensor_config, destination, vendor_sources):
    if os.path.lexists(destination):
        raise FileExistsError("Output already exists")
    with ExitStack() as stack:
        fd, before = opened_source(stack, persist, PERSIST_BYTES)
        if before.st_size != PERSIST_BYTES:
            raise ValueError("Unexpected persist image geometry")
        source = {"bytes": before.st_size, "sha256": digest(fd, before.st_size)}
        registry, configuration = PersistReader(fd).files()
        configuration["vendor-sensors/sns_reg_config"] = sensor_config.read_bytes()
        unchanged(fd, before)
        if digest(fd, before.st_size) != source["sha256"]:
            raise ValueError("Persist changed during export")
    bundles = {
        "sensor-registry.tar.gz": archive(registry),
        "sensor-config.tar.gz": archive(configuration),
    }
    receipt = {
        "schema": 1,
        "component": "sensor-state-owner-export",
        "complete": True,
        "device_writes": False,
        "private_state_exported": True,
        "sources": {"persist_image": source, **vendor_sources},
        "files": {
            **{k: identity(v) for k, v in registry.items()},
            **{"configuration/" + k: identity(v) for k, v in configuration.items()},
        },
        "archives": {k: identity(v) for k, v in bundles.items()},
    }
    created = False
    try:
        destination.mkdir(mode=0o700)
        created = True
        for name, data in bundles.items():
            with (destination / name).open("xb") as stream:
                os.fchmod(stream.fileno(), 0o600)
                stream.write(data)
        with (destination / "manifest.json").open("x") as stream:
            os.fchmod(stream.fileno(), 0o600)
            stream.write(json.dumps(receipt, indent=2) + "\n")
    except BaseException:
        if created:
            shutil.rmtree(destination)
        raise
    return {
        key: receipt[key]
        for key in (
            "schema",
            "component",
            "complete",
            "device_writes",
            "private_state_exported",
        )
    } | {"registry_files": len(registry), "configuration_files": len(configuration)}
