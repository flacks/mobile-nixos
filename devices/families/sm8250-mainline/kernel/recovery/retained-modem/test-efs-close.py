#!/usr/bin/env python3
"""Run actual EFS open/close/remove and MHI cleanup against ownership peers."""
import argparse
import os
from pathlib import Path
import runpy
import shlex
import subprocess


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("source", type=Path)
    parser.add_argument("--workdir", type=Path, required=True)
    parser.add_argument("--sanitize", action="store_true")
    parser.add_argument("--case")
    args = parser.parse_args()
    directory = Path(__file__).resolve().parent
    function = runpy.run_path(str(directory / "test-channels.py"))["function"]
    host = args.source / "drivers/bus/mhi/host"
    main_source = (host / "main.c").read_text()
    efs_source = (host / "clients/efs/mhi_efs.c").read_text()
    first = efs_source.index("struct mhi_efs_dev {")
    last = efs_source.index("\n};", first) + len("\n};")
    actual = [efs_source[first:last]]
    optional = ("mhi_unprepare_channel_mode", "mhi_try_unprepare_from_transfer")
    for name in ("mhi_unprepare_channel_mode", "mhi_unprepare_channel",
                 "mhi_unprepare_from_transfer_checked", "mhi_unprepare_from_transfer",
                 "mhi_try_unprepare_from_transfer"):
        if name in optional and name + "(" not in main_source:
            continue
        actual.append(function(main_source, name))
    for name in ("mhi_efs_free", "mhi_efs_cleanup", "mhi_efs_open",
                 "mhi_efs_release", "mhi_efs_remove"):
        if name == "mhi_efs_cleanup" and name + "(" not in efs_source:
            continue
        actual.append(function(efs_source, name))
    fixture = (directory / "efs-close-lifetime.c").read_text()
    args.workdir.mkdir(parents=True, exist_ok=True)
    generated = args.workdir / "efs-close.c"
    # The unchanged parent compiles too: RED must be the actual wait, not a missing API.
    fixture = fixture.replace("/* HAS_TRY_API */", "1" if "cleanup_pending" in efs_source else "0")
    fixture = fixture.replace("/* ACTUAL_STRUCT */", actual.pop(0))
    generated.write_text(fixture.replace("/* ACTUAL_FUNCTIONS */", "\n\n".join(actual)))
    binary = args.workdir / "efs-close"
    command = shlex.split(os.environ.get("HOST_CC", "cc")) + [
        "-std=gnu11", "-g", "-Wall", "-Wextra", "-Werror",
        "-Wno-unused-parameter", "-Wno-unused-function", "-Wno-unused-variable",
        "-o", str(binary), str(generated)]
    if args.sanitize:
        command += ["-fsanitize=address,undefined", "-fno-sanitize-recover=all",
                    "-fno-omit-frame-pointer", "-fno-pie", "-no-pie"]
    subprocess.run(command, check=True)
    cases = [args.case] if args.case else [
        "blocked-close", "healthy-close-reopen", "reset-ambiguous", "detached-close",
        "channel-busy", "pending-reopen-refused", "partial-open-error", "multiple-opens",
        "fenced-old-close", "remove-before-close", "partial-two-channel", "legacy"]
    env = dict(os.environ, ASAN_OPTIONS="detect_leaks=1:abort_on_error=1",
               UBSAN_OPTIONS="halt_on_error=1:print_stacktrace=1")
    for case in cases:
        result = subprocess.run([str(binary), case], env=env, capture_output=True,
                                text=True, timeout=10)
        if result.returncode:
            raise SystemExit(f"{case}: exit {result.returncode}\n{result.stdout}{result.stderr}")
    print(f"PASS: {len(cases)} actual-C EFS close/retained ownership cases")


if __name__ == "__main__":
    main()
