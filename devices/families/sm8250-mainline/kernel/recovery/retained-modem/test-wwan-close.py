#!/usr/bin/env python3
"""Execute actual WWAN FD-close/reopen and MHI cleanup against ownership peers."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shlex
import subprocess


def function(source, name):
    # Unlike name.index(), this excludes the WWAN core's forward declarations.
    matches = list(re.finditer(r"^(?:static\s+)?(?:void|int)\s+" + re.escape(name) +
                              r"\s*\([^;{]*\)\s*\{", source, re.M))
    if len(matches) != 1:
        raise ValueError(f"Expected exactly one definition of {name}")
    start = matches[0].start()
    opening = matches[0].end() - 1
    depth = 0
    for index in range(opening, len(source)):
        depth += (source[index] == "{") - (source[index] == "}")
        if not depth:
            return source[start:index + 1]
    raise ValueError(f"Unterminated function {name}")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("source", type=Path)
    parser.add_argument("--workdir", type=Path, required=True)
    parser.add_argument("--sanitize", action="store_true")
    parser.add_argument("--case")
    args = parser.parse_args()
    directory = Path(__file__).resolve().parent
    paths = {
        "main": args.source / "drivers/bus/mhi/host/main.c",
        "wwan": args.source / "drivers/net/wwan/mhi_wwan_ctrl.c",
        "core": args.source / "drivers/net/wwan/wwan_core.c",
    }
    sources = {name: path.read_text() for name, path in paths.items()}
    wwan = sources["wwan"]
    first = wwan.index("struct mhi_wwan_dev {")
    last = wwan.index("\n};", first) + len("\n};")
    enum_start = wwan.index("enum mhi_wwan_flags {")
    enum_end = wwan.index("\n};", enum_start) + len("\n};")
    table_start = wwan.index("static const struct wwan_port_ops wwan_pops = {")
    table_end = wwan.index("\n};", table_start) + len("\n};")
    actual = []
    for name in ("mhi_unprepare_channel_mode", "mhi_unprepare_channel",
                 "mhi_unprepare_from_transfer_checked", "mhi_unprepare_from_transfer",
                 "mhi_try_unprepare_from_transfer"):
        actual.append(function(sources["main"], name))
    if "mhi_wwan_ctrl_cleanup(" in wwan:
        actual.append(function(wwan, "mhi_wwan_ctrl_cleanup"))
    for name in ("mhi_wwan_ctrl_start", "mhi_wwan_ctrl_stop"):
        actual.append(function(wwan, name))
    for name in ("mhi_wwan_rx_budget_inc", "__mhi_skb_destructor"):
        actual.append(function(wwan, name))
    actual.append(wwan[table_start:table_end])
    for name in ("wwan_port_op_start", "wwan_port_op_stop", "wwan_port_fops_open", "wwan_port_fops_release"):
        actual.append(function(sources["core"], name))
    fixture = (directory / "wwan-close-lifetime.c").read_text()
    fixture = fixture.replace("/* HAS_PENDING */", "1" if "cleanup_pending" in wwan else "0")
    fixture = fixture.replace("/* ACTUAL_ENUM */", wwan[enum_start:enum_end])
    fixture = fixture.replace("/* ACTUAL_STRUCT */", wwan[first:last])
    fixture = fixture.replace("/* ACTUAL_FUNCTIONS */", "\n\n".join(actual))
    args.workdir.mkdir(parents=True, exist_ok=True)
    generated = args.workdir / "wwan-close.c"
    generated.write_text(fixture)
    (args.workdir / "provenance.json").write_text(json.dumps({
        "source_hashes": {str(path.relative_to(args.source)): hashlib.sha256(path.read_bytes()).hexdigest()
                          for path in paths.values()},
        "generated_sha256": hashlib.sha256(generated.read_bytes()).hexdigest(),
        "has_pending_cleanup": "cleanup_pending" in wwan,
        "actual_fd_entrypoints": True,
    }, indent=2) + "\n")
    binary = args.workdir / "wwan-close"
    command = shlex.split(os.environ.get("HOST_CC", "cc")) + [
        "-std=gnu11", "-g", "-Wall", "-Wextra", "-Werror", "-Wno-unused-parameter",
        "-Wno-unused-function", "-Wno-unused-variable", "-o", str(binary), str(generated)]
    if args.sanitize:
        command += ["-fsanitize=address,undefined", "-fno-sanitize-recover=all",
                    "-fno-omit-frame-pointer", "-fno-pie", "-no-pie"]
    subprocess.run(command, check=True)
    cases = [args.case] if args.case else [
        "blocked-close", "healthy-close-reopen", "legacy", "detached-close", "channel-busy",
        "pending-reopen-refused", "fenced-retry", "partial-two-channel", "multiple-opens"]
    env = dict(os.environ, ASAN_OPTIONS="detect_leaks=1:abort_on_error=1",
               UBSAN_OPTIONS="halt_on_error=1:print_stacktrace=1")
    for case in cases:
        result = subprocess.run([str(binary), case], env=env, capture_output=True, text=True, timeout=10)
        if result.returncode:
            raise SystemExit(f"{case}: exit {result.returncode}\n{result.stdout}{result.stderr}")
    print(f"PASS: {len(cases)} actual-C WWAN close/reopen ownership cases")


if __name__ == "__main__":
    main()
