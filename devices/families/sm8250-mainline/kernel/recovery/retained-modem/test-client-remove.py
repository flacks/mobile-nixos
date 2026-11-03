#!/usr/bin/env python3
"""Execute real bus removal and unprepare entry, including refused admission."""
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
    source = args.source / "drivers/bus/mhi/host"
    main_source = (source / "main.c").read_text()
    actual = []
    # Before the fix, execute the existing void API for a behavioral RED.
    if "int mhi_unprepare_from_transfer_checked(" in main_source:
        actual.append(function(main_source, "mhi_unprepare_from_transfer_checked"))
    actual.append(function(main_source, "mhi_unprepare_from_transfer"))
    actual.append(function((source / "init.c").read_text(), "mhi_remove"))
    fixture = (directory / "client-remove.c").read_text()
    args.workdir.mkdir(parents=True, exist_ok=True)
    generated = args.workdir / "client-remove.c"
    generated.write_text(fixture.replace("/* ACTUAL_FUNCTIONS */", "\n\n".join(actual)))
    binary = args.workdir / "client-remove"
    command = shlex.split(os.environ.get("HOST_CC", "cc")) + [
        "-std=gnu11", "-g", "-Wall", "-Wextra", "-Werror",
        "-Wno-unused-parameter", "-Wno-unused-function", "-o", str(binary), str(generated)]
    if args.sanitize:
        command += ["-fsanitize=address,undefined", "-fno-sanitize-recover=all",
                    "-fno-omit-frame-pointer", "-fno-pie", "-no-pie"]
    subprocess.run(command, check=True)
    cases = [args.case] if args.case else [
        "controller", "legacy", "healthy", "healthy-one-channel", "detached-pending",
        "detached-fenced", "old-generation-fenced", "foreign-generation-pending"]
    env = dict(os.environ, ASAN_OPTIONS="detect_leaks=1:abort_on_error=1",
               UBSAN_OPTIONS="halt_on_error=1:print_stacktrace=1")
    for case in cases:
        result = subprocess.run([str(binary), case], env=env, capture_output=True,
                                text=True, timeout=10)
        if result.returncode:
            raise SystemExit(f"{case}: exit {result.returncode}\n{result.stdout}{result.stderr}")
    print(f"PASS: {len(cases)} actual-C client removal/admission cases")


if __name__ == "__main__":
    main()
