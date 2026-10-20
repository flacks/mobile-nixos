#!/usr/bin/env python3
"""Read-only OnePlus 8 boot-policy probe and allowlisted stock firmware export."""

import argparse
import fcntl
import hashlib
import json
import os
import re
import shutil
import stat
import struct
import subprocess
import sys
import tempfile
from contextlib import ExitStack
from datetime import datetime, timezone
from pathlib import Path

# These identify complete, padded 8 MiB ABL partitions, not extracted PE files.
# Only the specified token predicate has been traced; none authorizes flashing.
ABL_POLICIES = {
    "0486b150b43311cc6edf1dc2e506794fc8b5d7e16e8708b1f73dad2bb6f46e2d": "runtime-project",
    "23f78b4d964a1fa7f4e3b50ba039694b164a94fd0a93b3530817b07ba7ddce59": "runtime-project",
    "cfdb88445e7028482f58202b039ad3b4e5c332beadcecc0285f84a913a1703d6": "runtime-project",
    "095f3d40d28efc276b44e6ebacf4f99dec5ad6120151a401c16754ca6f5673ac": "runtime-project",
    "656f080f52f87e2330bbe24687f3fe5cc3d73c6a12268ab5d01fb22b687f6541": "compiled-carrier",
    "318ba4a2eea3d0ea02e9d7766bb9042612526f4fcd77bc4cc2eba1cb05f1259c": "compiled-carrier",
    "d0e82457850bbc81df2847f1b950b6ec1ad04a0a08f346e51022ea1aadef2826": "compiled-global",
}
TOKEN_PROJECTS = frozenset((19855, 19861, 19863, 20809))
PARTITIONS = ("abl_a", "abl_b", "xbl_a", "xbl_b", "xbl_config_a", "xbl_config_b", "frp")
NUMERIC_FIELDS = ("prj_version", "hw_version", "rf_version")
ENUM_FIELDS = {
    "verifiedbootstate": ("green", "yellow", "orange", "red"),
    "flash.locked": ("0", "1"),
    "vbmeta.device_state": ("locked", "unlocked"),
    "slot_suffix": ("_a", "_b"),
}


class ProbeError(Exception):
    """An incomplete or unsupported acquisition, without private error details."""


def boot_fields(text):
    """Filter values as well as names; never include raw boot arguments."""
    result = {}
    for field in (*NUMERIC_FIELDS, *ENUM_FIELDS):
        values = re.findall(
            r"(?:^|\s)androidboot\." + re.escape(field) + r"=([^\s]+)", text
        )
        if not values:
            continue
        if field in NUMERIC_FIELDS:
            result[field] = [
                int(v) if re.fullmatch(r"[0-9]{1,6}", v) else None for v in values
            ]
        else:
            result[field] = [v if v in ENUM_FIELDS[field] else None for v in values]
    return result


def consensus(boot, field):
    values = [value for facts in boot.values() for value in facts.get(field, [])]
    if not values or any(v is None for v in values) or len(set(values)) != 1:
        return None
    return values[0]


def classify(boot, firmware):
    project = consensus(boot, "prj_version")
    slot = consensus(boot, "slot_suffix")
    slots = {}
    for suffix in ("_a", "_b"):
        policy = ABL_POLICIES.get(firmware.get("abl" + suffix, {}).get("sha256"))
        required = None
        if policy == "runtime-project" and project is not None:
            required = project in TOKEN_PROJECTS
        elif policy in ("compiled-carrier", "compiled-global"):
            required = policy == "compiled-carrier"
        slots[suffix] = {
            "policy": policy or "unknown",
            "token_required_in_traced_predicate": required,
        }
    return {
        "evidence": "static token predicate plus current boot observations",
        "runtime_project": project,
        "active_slot": slot,
        "slots": slots,
        "oem_unlock_eligibility_bit": firmware.get("frp", {}).get(
            "oem_unlock_eligibility_bit"
        ),
        "firmware_replacement_qualified": False,
        "lock_unlock_transition_qualified": False,
        "unverified": [
            "hardware trust root, rollback floor and revocation",
            "mixed ABL/XBL/TEE compatibility",
            "locked-device recovery and owner AVB enforcement",
            "complete unlock result, confirmation and data/key destruction",
        ],
    }


def geometry(fd, maximum):
    if not stat.S_ISBLK(os.fstat(fd).st_mode):
        raise ProbeError("Live partition source is not a block device")
    size = struct.unpack("<Q", fcntl.ioctl(fd, 0x80081272, bytes(8)))[0]
    block = struct.unpack("<I", fcntl.ioctl(fd, 0x1268, bytes(4)))[0]
    if not 1 <= size <= maximum or block not in (512, 4096):
        raise ProbeError("Unsupported partition geometry")
    return size, block


def digest_fd(fd, size):
    digest = hashlib.sha256()
    offset = 0
    while offset < size:
        data = os.pread(fd, min(1024 * 1024, size - offset), offset)
        if not data:
            raise ProbeError("Incomplete source read")
        digest.update(data)
        offset += len(data)
    return digest.hexdigest()


def partition_fact(source, name):
    # No ioctl that writes state; no O_RDWR, mounts or fastboot commands.
    fd = os.open(source, os.O_RDONLY | os.O_CLOEXEC)
    try:
        size, block = geometry(fd, 16 * 1024 * 1024)
        fact = {"bytes": size, "logical_block_bytes": block}
        if name == "frp":
            last = os.pread(fd, 1, size - 1)
            if len(last) != 1:
                raise ProbeError("Incomplete eligibility read")
            fact["oem_unlock_eligibility_bit"] = bool(last[0] & 1)
        else:
            fact["sha256"] = digest_fd(fd, size)
        return fact
    finally:
        os.close(fd)


def probe():
    tree = Path("/sys/firmware/devicetree/base")
    compatible = (tree / "compatible").read_bytes().split(b"\0")
    if b"oneplus,instantnoodle" not in compatible or b"qcom,sm8250" not in compatible:
        raise ProbeError("Unsupported device family")
    boot = {}
    for name, source in (
        ("kernel", Path("/proc/cmdline")),
        ("device_tree", tree / "chosen/bootargs"),
    ):
        if source.exists():
            boot[name] = boot_fields(
                source.read_bytes().rstrip(b"\0").decode("ascii", "replace")
            )
    firmware = {}
    for name in PARTITIONS:
        source = Path("/dev/disk/by-partlabel") / name
        firmware[name] = partition_fact(source, name)
    return {
        "schema": 1,
        "at": datetime.now(timezone.utc).isoformat(),
        "device_family": "OnePlus 8 / instantnoodle / SM8250",
        "retail_sku_independently_verified": False,
        "device_writes": False,
        "boot": boot,
        "firmware": firmware,
        "assessment": classify(boot, firmware),
    }


def export_firmware(image, destination, manifest_path):
    """Extract only known generic files from a digest-pinned stock modem image."""
    manifest = json.loads(manifest_path.read_text())
    if manifest.get("schema") != 1:
        raise ProbeError("Unsupported export manifest")
    reader = shutil.which("mtype")
    if reader is None:
        raise ProbeError("Install mtools before exporting")
    fd = os.open(image, os.O_RDONLY | os.O_CLOEXEC)
    created = False
    try:
        info = os.fstat(fd)
        if stat.S_ISBLK(info.st_mode):
            size, _ = geometry(fd, 1024 * 1024 * 1024)
        elif stat.S_ISREG(info.st_mode):
            size = info.st_size
        else:
            raise ProbeError("Unsupported modem image source")
        if (
            size != manifest["source"]["bytes"]
            or digest_fd(fd, size) != manifest["source"]["sha256"]
        ):
            raise ProbeError("Unrecognized modem image; no files exported")
        os.mkdir(
            destination, 0o700
        )  # An existing directory or symlink is never reused.
        created = True
        files = {}
        for name, expected in manifest["files"].items():
            # The checked-in allowlist has relative destinations and explicit FAT paths.
            relative = Path(name)
            if relative.is_absolute() or ".." in relative.parts:
                raise ProbeError("Invalid export destination")
            target = destination / relative
            target.parent.mkdir(parents=True, exist_ok=True, mode=0o700)
            environment = dict(os.environ, MTOOLSRC="/dev/null")
            with target.open("xb") as stream:
                result = subprocess.run(
                    [reader, "-i", f"/proc/self/fd/{fd}", expected["fat_path"]],
                    stdout=stream,
                    stderr=subprocess.DEVNULL,
                    env=environment,
                    pass_fds=(fd,),
                    timeout=120,
                    check=False,
                )
            if result.returncode != 0 or target.stat().st_size != expected["bytes"]:
                raise ProbeError("Allowlisted firmware extraction failed")
            with target.open("rb") as stream:
                digest = hashlib.file_digest(stream, "sha256").hexdigest()
            if digest != expected["sha256"]:
                raise ProbeError("Extracted firmware identity mismatch")
            files[name] = {"bytes": expected["bytes"], "sha256": digest}
        # Check the source again: a source changing during extraction is not a release.
        if digest_fd(fd, size) != manifest["source"]["sha256"]:
            raise ProbeError("Modem image changed during extraction")
        receipt = {
            "schema": 1,
            "source_sha256": manifest["source"]["sha256"],
            "device_writes": False,
            "files": files,
        }
        (destination / "manifest.json").write_text(json.dumps(receipt, indent=2) + "\n")
        return receipt
    except BaseException:
        if created:
            shutil.rmtree(destination)
        raise
    finally:
        os.close(fd)


def verified_source(stack, path, expected, maximum, allow_block=False):
    """Hold a read-only source descriptor for the entire export."""
    fd = os.open(path, os.O_RDONLY | os.O_CLOEXEC | os.O_NONBLOCK)
    stack.callback(os.close, fd)
    info = os.fstat(fd)
    if allow_block and stat.S_ISBLK(info.st_mode):
        size, _ = geometry(fd, maximum)
    elif stat.S_ISREG(info.st_mode):
        size = info.st_size
    else:
        raise ProbeError("Unsupported firmware source")
    if (
        not 0 < size <= maximum
        or size != expected["bytes"]
        or digest_fd(fd, size) != expected["sha256"]
    ):
        raise ProbeError("Unrecognized firmware source; no files exported")
    return fd


def export_audio_pd(image, avs_config, destination, manifest_path):
    """Export qualified DSP libraries and AVS configuration without mounting."""
    manifest = json.loads(manifest_path.read_text())
    if manifest.get("schema") != 1:
        raise ProbeError("Unsupported export manifest")
    reader = shutil.which("debugfs")
    if reader is None:
        raise ProbeError("Install e2fsprogs before exporting AudioPD firmware")
    created = False
    with ExitStack() as stack:
        sources = manifest["sources"]
        image_fd = verified_source(
            stack, image, sources["dsp_image"], 256 * 1024 * 1024, allow_block=True
        )
        config_fd = verified_source(
            stack, avs_config, sources["avs_config"], 4 * 1024 * 1024
        )
        try:
            destination.mkdir(mode=0o700)
            created = True
            root = destination / "root"
            root.mkdir(mode=0o700)
            files = {}
            for name, expected in manifest["files"].items():
                relative = Path(name)
                if (
                    not relative.parts
                    or relative.is_absolute()
                    or ".." in relative.parts
                    or str(relative) != name
                ):
                    raise ProbeError("Invalid AudioPD export destination")
                target = root / relative
                parent = root
                for part in relative.parts[:-1]:
                    parent = parent / part
                    parent.mkdir(exist_ok=True, mode=0o700)
                with target.open("xb") as stream:
                    os.fchmod(stream.fileno(), 0o400)
                    if expected["source"] == "dsp_image":
                        path = expected["ext4_path"]
                        if not re.fullmatch(r"/adsp/[a-zA-Z0-9_.-]+", path):
                            raise ProbeError("Invalid allowlisted DSP path")
                        result = subprocess.run(
                            [reader, "-R", "cat " + path, f"/proc/self/fd/{image_fd}"],
                            stdout=stream,
                            stderr=subprocess.DEVNULL,
                            pass_fds=(image_fd,),
                            timeout=120,
                            check=False,
                        )
                        if result.returncode != 0:
                            raise ProbeError("DSP extraction failed")
                    elif expected["source"] == "avs_config":
                        stream.write(
                            os.pread(config_fd, sources["avs_config"]["bytes"], 0)
                        )
                    else:
                        raise ProbeError("Unknown AudioPD source")
                with target.open("rb") as stream:
                    digest = hashlib.file_digest(stream, "sha256").hexdigest()
                if (
                    target.stat().st_size != expected["bytes"]
                    or digest != expected["sha256"]
                ):
                    raise ProbeError("Extracted AudioPD firmware identity mismatch")
                files[name] = {"bytes": expected["bytes"], "sha256": digest}
            for key, fd in (("dsp_image", image_fd), ("avs_config", config_fd)):
                info = os.fstat(fd)
                if (
                    stat.S_ISREG(info.st_mode) and info.st_size != sources[key]["bytes"]
                ) or digest_fd(fd, sources[key]["bytes"]) != sources[key]["sha256"]:
                    raise ProbeError("AudioPD source changed during extraction")
            receipt = {
                "schema": 1,
                "component": "audio-pd",
                "device_writes": False,
                "sources": sources,
                "files": files,
            }
            (destination / "manifest.json").write_text(
                json.dumps(receipt, indent=2) + "\n"
            )
            return receipt
        except BaseException:
            if created:
                shutil.rmtree(destination)
            raise


def export_fingerprint(source, destination, manifest_path):
    """Copy only digest-qualified G5 firmware from an owner's extracted ODM tree."""
    manifest = json.loads(manifest_path.read_text())
    if manifest.get("schema") != 1:
        raise ProbeError("Unsupported export manifest")
    created = False
    with ExitStack() as stack:
        directory_flags = os.O_RDONLY | os.O_CLOEXEC | os.O_DIRECTORY | os.O_NOFOLLOW
        directory = os.open(source, directory_flags)
        stack.callback(os.close, directory)
        # No recursive walk: persist, enrollment and credential paths are never read.
        for name in ("vendor", "firmware"):
            directory = os.open(name, directory_flags, dir_fd=directory)
            stack.callback(os.close, directory)
        payloads = {}
        descriptors = {}
        for name, expected in manifest["files"].items():
            if not re.fullmatch(r"gfp9608\.(?:mdt|b0[0-7])", name):
                raise ProbeError("Unsupported fingerprint firmware name")
            fd = os.open(
                name,
                os.O_RDONLY | os.O_CLOEXEC | os.O_NOFOLLOW | os.O_NONBLOCK,
                dir_fd=directory,
            )
            stack.callback(os.close, fd)
            info = os.fstat(fd)
            if (
                not stat.S_ISREG(info.st_mode)
                or not 0 < info.st_size <= 8 * 1024 * 1024
                or info.st_size != expected["bytes"]
            ):
                raise ProbeError("Unsupported fingerprint firmware file")
            data = os.pread(fd, info.st_size + 1, 0)
            if (
                len(data) != info.st_size
                or hashlib.sha256(data).hexdigest() != expected["sha256"]
            ):
                raise ProbeError("Fingerprint firmware identity mismatch")
            payloads[name] = data
            descriptors[name] = fd
        if set(payloads) != {"gfp9608.mdt", *(f"gfp9608.b{i:02}" for i in range(8))}:
            raise ProbeError("Incomplete fingerprint firmware manifest")
        try:
            destination.mkdir(mode=0o700)
            created = True
            firmware = destination / "firmware"
            firmware.mkdir(mode=0o700)
            for name, data in payloads.items():
                with (firmware / name).open("xb") as stream:
                    os.fchmod(stream.fileno(), 0o400)
                    stream.write(data)
            for name, fd in descriptors.items():
                expected = manifest["files"][name]
                if (
                    os.fstat(fd).st_size != expected["bytes"]
                    or digest_fd(fd, expected["bytes"]) != expected["sha256"]
                ):
                    raise ProbeError("Fingerprint source changed during export")
                with (firmware / name).open("rb") as stream:
                    if (
                        hashlib.file_digest(stream, "sha256").hexdigest()
                        != expected["sha256"]
                    ):
                        raise ProbeError("Fingerprint output identity mismatch")
            receipt = {
                "schema": 1,
                "component": "goodix-g5-firmware",
                "device_writes": False,
                "private_state_exported": False,
                "files": manifest["files"],
            }
            (destination / "manifest.json").write_text(
                json.dumps(receipt, indent=2) + "\n"
            )
            return receipt
        except BaseException:
            if created:
                shutil.rmtree(destination)
            raise


def export_platform(inputs, destination, manifest_path):
    """Acquire fixed generic platform files; do not select runtime replacements."""
    manifest = json.loads(manifest_path.read_text())
    # Keep physical calibration, EFS and other trusted apps outside this scope.
    rules = {
        "modem_image": (
            1024 * 1024 * 1024,
            r"/image/(?:(?:adsp|cdsp|venus)\.(?:mdt|b[0-9]{2})|"
            r"(?:adspr|adspua|cdspr)\.jsn|qca6390/(?:amss20\.bin|m3\.bin|bdwlan\.elf))",
            "mtype",
        ),
        "bluetooth_image": (
            8 * 1024 * 1024,
            r"/image/(?:htbtfw20\.tlv|htnv20\.bin)",
            "mtype",
        ),
        "vendor_image": (
            2 * 1024 * 1024 * 1024,
            r"/firmware/(?:a650_gmu\.bin|a650_sqe\.fw|a650_zap\.elf|ipa_fws\.elf)",
            "dump.erofs",
        ),
    }
    return export_images(
        inputs,
        destination,
        manifest,
        rules,
        "firmware",
        ("qcom", "qca", "ath11k"),
        "sm8250-platform-acquisition",
    )


def export_sensor_state(persist, vendor, destination, manifest_path):
    """Export this handset's sensor inputs; keep private identities in its receipt."""
    from sensor_export import export as export_sensors

    manifest = json.loads(manifest_path.read_text())
    if (
        manifest.get("schema") != 1
        or not 1 <= len(manifest.get("vendor_images", [])) <= 8
    ):
        raise ProbeError("Unsupported sensor manifest")
    candidates = [
        entry
        for entry in manifest["vendor_images"]
        if entry["bytes"] == vendor.stat().st_size
    ]
    if len(candidates) != 1:
        raise ProbeError("Unsupported vendor image")
    selected = {
        "schema": 1,
        "sources": {"vendor_image": candidates[0]},
        "files": {
            "sns_reg_config": {
                "source": "vendor_image",
                "path": "/etc/sensors/sns_reg_config",
                **manifest["sensor_config"],
            }
        },
    }
    with tempfile.TemporaryDirectory(prefix="oneplus8-sensor-config-") as temporary:
        source = Path(temporary) / "config"
        receipt = export_images(
            {"vendor_image": vendor},
            source,
            selected,
            {"vendor_image": (1024**3, r"/etc/sensors/sns_reg_config", "dump.erofs")},
            None,
            ("sns_reg_config",),
            "sensor-stock-configuration",
        )
        return export_sensors(
            persist, source / "sns_reg_config", destination, receipt["sources"]
        )


def export_voice_calibration(image, destination, manifest_path):
    """Reproduce the accepted private voice table archive from fixed stock ACDB."""
    from voice_calibration import build

    manifest = json.loads(manifest_path.read_text())
    names = {"Global_cal.acdb", "Speaker_cal.acdb"}
    headers = {
        f"oneplus8-voice-{kind}-data.h" for kind in ("stream", "device", "processor")
    }
    if (
        set(manifest.get("files", {})) != names
        or set(manifest.get("headers", {})) != headers
        or manifest.get("archive", {}).get("name")
        != "oneplus8-voice-calibration-v1.tar.xz"
    ):
        raise ProbeError("Unsupported voice calibration manifest")
    for name, entry in manifest["files"].items():
        if entry["source"] != "odm_image" or entry["path"] != "/etc/acdbdata/" + name:
            raise ProbeError("Invalid ACDB source path")
    with tempfile.TemporaryDirectory(prefix="oneplus8-acdb-") as temporary:
        source = Path(temporary) / "inputs"
        export_images(
            {"odm_image": image},
            source,
            manifest,
            {
                "odm_image": (
                    1024**3,
                    r"/etc/acdbdata/(?:Global|Speaker)_cal\.acdb",
                    "dump.erofs",
                )
            },
            None,
            tuple(names),
            "voice-acdb-source-acquisition",
        )
        generated, archive = build(
            {name: (source / name).read_bytes() for name in names}
        )
    generated[manifest["archive"]["name"]] = archive
    outputs = {
        **manifest["headers"],
        manifest["archive"]["name"]: {
            key: manifest["archive"][key] for key in ("bytes", "sha256")
        },
    }
    for name, data in generated.items():
        if (
            len(data) != outputs[name]["bytes"]
            or hashlib.sha256(data).hexdigest() != outputs[name]["sha256"]
        ):
            raise ProbeError("Generated calibration identity mismatch")
    created = False
    try:
        destination.mkdir(mode=0o700)
        created = True
        for name, data in generated.items():
            with (destination / name).open("xb") as stream:
                os.fchmod(stream.fileno(), 0o400)
                stream.write(data)
        receipt = {
            "schema": 1,
            "component": "voice-calibration-owner-export",
            "device_writes": False,
            "runtime_substitution_qualified": False,
            "sources": manifest["sources"],
            "inputs": manifest["files"],
            "headers": manifest["headers"],
            "archive": manifest["archive"],
        }
        with (destination / "manifest.json").open("x") as stream:
            os.fchmod(stream.fileno(), 0o600)
            stream.write(json.dumps(receipt, indent=2) + "\n")
        return receipt
    except BaseException:
        if created:
            shutil.rmtree(destination)
        raise


def export_modem_runtime(image, destination, manifest_path):
    """Reproduce the RF module and four generic MCFG indices from stock FAT."""
    manifest = json.loads(manifest_path.read_text())
    paths = {"firmware.bin": "/image/modem_pr/so/662_0_0.mbn"}
    for kind in ("hw", "sw"):
        for suffix in ("dig", "txt"):
            name = f"mbn_{kind}.{suffix}"
            paths[name] = f"/image/modem_pr/mcfg/configs/mcfg_{kind}/{name}"
    if set(manifest.get("files", {})) != set(paths):
        raise ProbeError("Incomplete runtime manifest")
    for name, entry in manifest["files"].items():
        if entry["source"] != "modem_image" or entry["path"] != paths[name]:
            raise ProbeError("Invalid runtime source path")
    return export_images(
        {"modem_image": image},
        destination,
        manifest,
        {"modem_image": (1024**3, r"/image/modem_pr/.*", "mtype")},
        None,
        tuple(paths),
        "sdx55-modem-runtime-acquisition",
    )


def export_android_inputs(inputs, destination, manifest_path):
    """Acquire generic inputs from complete resolved vendor and ODM images."""
    manifest = json.loads(manifest_path.read_text())
    variants = [manifest["sources"], *manifest.get("source_variants", [])]
    if len(variants) > 8 or set(inputs) != {"vendor_image", "odm_image"}:
        raise ProbeError("Invalid Android image variants")
    with ExitStack() as stack:
        sizes = {}
        for key, path in inputs.items():
            fd = os.open(path, os.O_RDONLY | os.O_CLOEXEC | os.O_NONBLOCK)
            stack.callback(os.close, fd)
            info = os.fstat(fd)
            if stat.S_ISBLK(info.st_mode):
                sizes[key], _ = geometry(fd, 2 * 1024**3)
            elif stat.S_ISREG(info.st_mode):
                sizes[key] = info.st_size
            else:
                raise ProbeError("Unsupported Android source")
        matches = [
            variant
            for variant in variants
            if set(variant) == set(inputs)
            and all(variant[key]["bytes"] == sizes[key] for key in inputs)
        ]
    if len(matches) != 1:
        raise ProbeError("Unknown or ambiguous Android image set")
    # Size selects the source set; export_images still verifies complete hashes
    # on held read-only descriptors before creating any output.
    manifest["sources"] = matches[0]
    expected = {
        "vendor/etc/acdbdata/adsp_avs_config.acdb",
        "odm/vendor/firmware/gfp9608.mdt",
        *(f"odm/vendor/firmware/gfp9608.b{i:02}" for i in range(8)),
    }
    if set(manifest.get("files", {})) != expected:
        raise ProbeError("Incomplete Android input manifest")
    for name, entry in manifest["files"].items():
        source, path = name.split("/", 1)
        if entry["source"] != source + "_image" or entry["path"] != "/" + path:
            raise ProbeError("Invalid Android input mapping")
    rules = {
        "vendor_image": (
            2 * 1024**3,
            r"/etc/acdbdata/adsp_avs_config\.acdb",
            "dump.erofs",
        ),
        "odm_image": (
            1024**3,
            r"/vendor/firmware/gfp9608\.(?:mdt|b0[0-7])",
            "dump.erofs",
        ),
    }
    return export_images(
        inputs,
        destination,
        manifest,
        rules,
        None,
        ("odm", "vendor"),
        "android-generic-input-acquisition",
    )


def export_images(
    inputs, destination, manifest, rules, root_name, top_directories, component
):
    """Extract checked paths from held, digest-pinned filesystem images."""
    if (
        manifest.get("schema") != 1
        or set(manifest.get("sources", {})) != set(rules)
        or set(inputs) != set(rules)
        or not 0 < len(manifest.get("files", {})) <= 128
    ):
        raise ProbeError("Unsupported image export manifest")
    files = manifest["files"]
    for name, entry in files.items():
        relative = Path(name)
        source = entry["source"]
        if (
            not relative.parts
            or relative.is_absolute()
            or ".." in relative.parts
            or str(relative) != name
            or relative.parts[0] not in top_directories
            or source not in rules
            or not re.fullmatch(rules[source][1], entry["path"])
            or not 0 < entry["bytes"] <= 64 * 1024 * 1024
        ):
            raise ProbeError("Invalid image export path or size")
    readers = {rule[2]: shutil.which(rule[2]) for rule in rules.values()}
    if not all(readers.values()):
        raise ProbeError("Install mtools and erofs-utils before exporting")
    created = False
    with ExitStack() as stack:
        descriptors = {
            key: verified_source(
                stack, inputs[key], manifest["sources"][key], rule[0], allow_block=True
            )
            for key, rule in rules.items()
        }
        try:
            destination.mkdir(mode=0o700)
            created = True
            root = destination / root_name if root_name else destination
            if root_name:
                root.mkdir(mode=0o700)
            for name, entry in files.items():
                fd = descriptors[entry["source"]]
                image = f"/proc/self/fd/{fd}"
                if rules[entry["source"]][2] == "dump.erofs":
                    command = [
                        readers["dump.erofs"],
                        "--cat",
                        "--path=" + entry["path"],
                        image,
                    ]
                else:
                    command = [readers["mtype"], "-i", image, "::" + entry["path"]]
                target = root / name
                parent = root
                for part in Path(name).parts[:-1]:
                    parent = parent / part
                    parent.mkdir(exist_ok=True, mode=0o700)
                with target.open("xb") as stream:
                    os.fchmod(stream.fileno(), 0o400)
                    result = subprocess.run(
                        command,
                        stdout=stream,
                        stderr=subprocess.DEVNULL,
                        env=dict(os.environ, MTOOLSRC="/dev/null"),
                        pass_fds=(fd,),
                        timeout=120,
                        check=False,
                    )
                if result.returncode != 0 or target.stat().st_size != entry["bytes"]:
                    raise ProbeError("Image extraction failed")
                with target.open("rb") as stream:
                    if (
                        hashlib.file_digest(stream, "sha256").hexdigest()
                        != entry["sha256"]
                    ):
                        raise ProbeError("Image output identity mismatch")
            for key, fd in descriptors.items():
                expected = manifest["sources"][key]
                info = os.fstat(fd)
                if (
                    stat.S_ISREG(info.st_mode) and info.st_size != expected["bytes"]
                ) or digest_fd(fd, expected["bytes"]) != expected["sha256"]:
                    raise ProbeError("Image source changed during export")
            receipt = {
                "schema": 1,
                "component": component,
                "device_writes": False,
                "private_state_exported": False,
                "runtime_substitution_qualified": False,
                "sources": manifest["sources"],
                "files": files,
            }
            with (destination / "manifest.json").open("x") as stream:
                os.fchmod(stream.fileno(), 0o600)
                stream.write(json.dumps(receipt, indent=2) + "\n")
            return receipt
        except BaseException:
            if created:
                shutil.rmtree(destination)
            raise


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    commands.add_parser(
        "probe", help="read public boot facts and partition digests on the phone"
    )
    export = commands.add_parser(
        "export", help="export known stock SDX55 and SLPI firmware"
    )
    export.add_argument("--modem-image", type=Path, required=True)
    export.add_argument(
        "--output",
        type=Path,
        required=True,
        help="new private directory; never overwritten",
    )
    audio = commands.add_parser(
        "export-audio-pd", help="export qualified stock AudioPD voice firmware"
    )
    audio.add_argument("--dsp-image", type=Path, required=True)
    audio.add_argument("--avs-config", type=Path, required=True)
    audio.add_argument(
        "--output", type=Path, required=True, help="new private directory"
    )
    fingerprint = commands.add_parser(
        "export-fingerprint",
        help="export qualified G5 firmware from an extracted ODM tree",
    )
    fingerprint.add_argument("--odm-root", type=Path, required=True)
    fingerprint.add_argument(
        "--output", type=Path, required=True, help="new private directory"
    )
    platform = commands.add_parser(
        "export-platform", help="acquire stock GPU, DSP, Wi-Fi and Bluetooth inputs"
    )
    for source in ("modem", "bluetooth", "vendor"):
        platform.add_argument(f"--{source}-image", type=Path, required=True)
    platform.add_argument(
        "--output", type=Path, required=True, help="new private directory"
    )
    android_inputs = commands.add_parser(
        "export-android-inputs",
        help="extract G5 and AVS inputs from resolved EROFS images",
    )
    android_inputs.add_argument("--vendor-image", type=Path, required=True)
    android_inputs.add_argument("--odm-image", type=Path, required=True)
    android_inputs.add_argument("--output", type=Path, required=True)
    logical = commands.add_parser(
        "acquire-android-images",
        help="materialize qualified embedded Android snapshots offline",
    )
    logical.add_argument("--super-image", type=Path, required=True)
    logical.add_argument("--slot", choices=("a", "b"), required=True)
    logical.add_argument("--output", type=Path, required=True)
    runtime = commands.add_parser(
        "export-modem-runtime", help="export stock RF module and generic MCFG indices"
    )
    runtime.add_argument("--modem-image", type=Path, required=True)
    runtime.add_argument("--output", type=Path, required=True)
    voice = commands.add_parser(
        "export-voice-calibration",
        help="regenerate accepted private voice table headers and archive",
    )
    voice.add_argument("--odm-image", type=Path, required=True)
    voice.add_argument("--output", type=Path, required=True)
    sensors = commands.add_parser(
        "export-sensors",
        help="export this handset's private sensor registry and configuration",
    )
    sensors.add_argument("--persist-image", type=Path, required=True)
    sensors.add_argument("--vendor-image", type=Path, required=True)
    sensors.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    try:
        if args.command == "probe":
            result = probe()
        elif args.command == "acquire-android-images":
            from android_snapshots import acquire

            result = acquire(
                args.super_image,
                args.slot,
                args.output,
                Path(__file__).with_name("stock-android-logical.json"),
            )
        elif args.command == "export-modem-runtime":
            result = export_modem_runtime(
                args.modem_image,
                args.output,
                Path(__file__).with_name("stock-modem-runtime.json"),
            )
        elif args.command == "export-sensors":
            result = export_sensor_state(
                args.persist_image,
                args.vendor_image,
                args.output,
                Path(__file__).with_name("stock-sensors.json"),
            )
        elif args.command == "export-voice-calibration":
            result = export_voice_calibration(
                args.odm_image,
                args.output,
                Path(__file__).with_name("stock-voice-calibration.json"),
            )
        elif args.command == "export-audio-pd":
            manifest = Path(__file__).with_name("stock-audio-pd.json")
            result = export_audio_pd(
                args.dsp_image, args.avs_config, args.output, manifest
            )
        elif args.command == "export-fingerprint":
            manifest = Path(__file__).with_name("stock-fingerprint.json")
            result = export_fingerprint(args.odm_root, args.output, manifest)
        elif args.command == "export-platform":
            manifest = Path(__file__).with_name("stock-platform.json")
            result = export_platform(
                {
                    name: getattr(args, name)
                    for name in ("modem_image", "bluetooth_image", "vendor_image")
                },
                args.output,
                manifest,
            )
        elif args.command == "export-android-inputs":
            result = export_android_inputs(
                {name: getattr(args, name) for name in ("vendor_image", "odm_image")},
                args.output,
                Path(__file__).with_name("stock-android-inputs.json"),
            )
        else:
            manifest = Path(__file__).with_name("stock-firmware.json")
            result = export_firmware(args.modem_image, args.output, manifest)
    except (OSError, ValueError, KeyError, ProbeError, subprocess.TimeoutExpired):
        # Do not echo private source paths, device names, raw bootargs or stderr.
        print(
            json.dumps(
                {
                    "schema": 1,
                    "complete": False,
                    "error": "Acquisition failed; check device access, input identity and prerequisites",
                }
            )
        )
        return 1
    print(json.dumps(result, indent=2))
    return 0


if __name__ == "__main__":
    sys.exit(main())
