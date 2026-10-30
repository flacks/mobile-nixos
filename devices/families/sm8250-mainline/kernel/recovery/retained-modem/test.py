"""Compile the actual kernel policy; peers do not qualify hardware fences."""

import argparse
import os
from pathlib import Path
import shlex
import subprocess


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("source", type=Path)
    parser.add_argument("--workdir", required=True, type=Path)
    parser.add_argument("--sanitize", action="store_true")
    parser.add_argument("--suite", choices=("epoch", "buffer"), default="epoch")
    args = parser.parse_args()
    core = args.source / "drivers/bus/mhi/host/recovery.c"
    header = args.source / "include/linux/mhi-recovery.h"
    if not core.is_file() or not header.is_file():
        print("FAIL: operational recovery generation/retirement contract is missing")
        return 1
    args.workdir.mkdir(parents=True, exist_ok=True)
    stubs = args.workdir / "stubs/linux"
    stubs.mkdir(parents=True, exist_ok=True)
    for name, body in {
        "types.h": "#pragma once\n#include <stdint.h>\n#include <stdbool.h>\ntypedef uint64_t u64;\n",
        "limits.h": "#pragma once\n#include <stdint.h>\n#define U64_MAX UINT64_MAX\n",
        "string.h": "#pragma once\n#include <string.h>\n",
        "export.h": "#define EXPORT_SYMBOL_GPL(name)\n",
    }.items():
        (stubs / name).write_text(body)
    command = shlex.split(os.environ.get("HOST_CC", "cc")) + [
        "-std=gnu11", "-Wall", "-Wextra", "-Werror",
        "-I", str(stubs.parent), "-I", str(args.source / "include"),
        str(core), str(Path(__file__).with_name(
            "epoch.c" if args.suite == "epoch" else "buffer-gate.c")),
        "-o", str(args.workdir / args.suite),
    ]
    if args.sanitize:
        command += [
            "-fsanitize=address,undefined", "-fno-sanitize-recover=all",
            "-fno-omit-frame-pointer",
        ]
    subprocess.run(command, check=True, timeout=45)
    subprocess.run(
        [str(args.workdir / args.suite)],
        check=True, timeout=10,
        env={**os.environ, "ASAN_OPTIONS": "detect_leaks=1:halt_on_error=1",
             "UBSAN_OPTIONS": "halt_on_error=1:print_stacktrace=1"},
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
