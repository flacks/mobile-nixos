#!/usr/bin/env python3
"""Compile real channel release paths with a synchronous fence peer."""
import argparse
import os
from pathlib import Path
import re
import subprocess
import shlex


def function(source, name):
    match = re.search(r"^[A-Za-z_][^;{}]*?\b" + re.escape(name) +
                      r"\([^;{}]*\)\n\{", source, re.M)
    if not match:
        raise ValueError(f"missing actual function: {name}")
    opening = source.index("{", match.start())
    depth = 1
    position = opening + 1
    while depth:
        depth += (source[position] == "{") - (source[position] == "}")
        position += 1
    return source[match.start():position]


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("source", type=Path)
    parser.add_argument("--workdir", required=True, type=Path)
    parser.add_argument("--sanitize", action="store_true")
    parser.add_argument("--case")
    args = parser.parse_args()
    source = (args.source / "drivers/bus/mhi/host/main.c").read_text()
    names = ["mhi_unprepare_channel", "mhi_prepare_channel"]
    if "mhi_unprepare_channel_mode(" in source:
        names.insert(0, "mhi_unprepare_channel_mode")
    bodies = "\n\n".join(function(source, name) for name in names)
    fixture = Path(__file__).with_name("channel-retirement.c").read_text()
    args.workdir.mkdir(parents=True, exist_ok=True)
    generated = args.workdir / "channels.c"
    generated.write_text(fixture.replace("/* ACTUAL_FUNCTIONS */", bodies))
    binary = args.workdir / "channels"
    command = shlex.split(os.environ.get("HOST_CC", os.environ.get("CC", "cc"))) + ["-std=gnu11", "-g", "-Wall",
               "-Wextra", "-Werror", "-Wno-unused-variable",
               "-Wno-unused-parameter", "-o", str(binary), str(generated)]
    if args.sanitize:
        command[1:1] = ["-fsanitize=address,undefined", "-fno-omit-frame-pointer",
                        "-fno-pie", "-no-pie"]
    subprocess.run(command, check=True)
    env = dict(os.environ, ASAN_OPTIONS="detect_leaks=1:abort_on_error=1",
               UBSAN_OPTIONS="halt_on_error=1:print_stacktrace=1")
    cases = [args.case] if args.case else ["legacy", "reset-ack", "reset-failed",
        "ee-changed", "already-quiescing", "already-uninitialized",
        "start-ambiguous", "legacy-start-error", "offload-reset",
        "offload-reset-failed", "offload-start-ambiguous"]
    for case in cases:
        subprocess.run([str(binary), case], env=env, check=True, timeout=10)
    print(f"PASS: {len(cases)} actual-C channel retirement cases")


if __name__ == "__main__":
    main()
