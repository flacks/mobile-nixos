"""Exercise the actual retained lifecycle reservation and fixed PMIC sequence."""
import argparse
import os
from pathlib import Path
import runpy
import shlex
import subprocess


def structure(source, name):
    start = source.index("struct " + name + " {")
    return source[start:source.index("\n};", start) + 3]


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("source", type=Path)
    parser.add_argument("--workdir", required=True, type=Path)
    parser.add_argument("--sanitize", action="store_true")
    args = parser.parse_args()
    here = Path(__file__).resolve().parent
    source = (args.source / "drivers/soc/qcom/instantnoodle-sdx55-lifecycle.c").read_text()
    extract = runpy.run_path(str(here / "test-channels.py"), run_name="extractor")["function"]
    names = [
        "instantnoodle_sdx55_warm_reset", "instantnoodle_sdx55_reset_sequence",
        "instantnoodle_sdx55_reset_platform", "instantnoodle_sdx55_reset_release",
        "instantnoodle_sdx55_reset_get", "instantnoodle_sdx55_reset_apply",
        "instantnoodle_sdx55_reset_put",
    ]
    try:
        structs = "\n".join(structure(source, n) for n in [
            "instantnoodle_sdx55", "instantnoodle_sdx55_reset"])
        code = "\n\n".join(extract(source, n) for n in names)
    except ValueError as error:
        raise SystemExit("FAIL: no retained lifecycle reservation implementation") from error
    fixture = (here / "lifecycle.c").read_text()
    fixture = fixture.replace("/* ACTUAL STRUCTURES */", structs)
    fixture = fixture.replace("/* ACTUAL FUNCTIONS */", code)
    args.workdir.mkdir(parents=True, exist_ok=True)
    c = args.workdir / "lifecycle.c"
    c.write_text(fixture)
    exe = args.workdir / "lifecycle"
    command = shlex.split(os.environ.get("HOST_CC", "cc")) + [
        "-std=gnu11", "-Wall", "-Wextra", "-Werror", "-Wno-unused-parameter",
        "-Wno-unused-function", str(c), "-o", str(exe)]
    if args.sanitize:
        command += ["-fsanitize=address,undefined", "-fno-sanitize-recover=all",
                    "-fno-omit-frame-pointer", "-fno-pie", "-no-pie"]
    subprocess.run(command, check=True, timeout=45)
    cases = ["success", "later-generation", "overlap", "cold-consumed", "release-prepared",
             "no-output", "null-endpoint", "generation-zero", "generation-overflow",
             "generation-gap", "board", "endpoint", "subsystem", "vf", "domain",
             "host-path", "host-compatible", "host-unbound", "host-missing",
             "irq", "allocation", "provider-missing", "provider-compatible",
             "provider-device", "provider-busy", "provider-unbound", "provider-driver",
             "provider-data", "provider-state", "reset-busy", "stale-source",
             "arbiter-missing", "arbiter-compatible", "arbiter-device", "arbiter-busy",
             "arbiter-unbound", "arbiter-driver", "parent-missing", "parent-usid",
             "controller-number", "controller-parent", "modem-allocation", "revision-read",
             "pon-read", "revision", "pon", "errfatal", "errfatal-read", "status-read",
             "wrong-task", "wrong-endpoint", "wrong-generation", "wrong-put-task",
             "low-write", "low-readback", "high-write", "high-readback",
             "apply-errfatal", "apply-errfatal-read"]
    cases += [f"write-{i}" for i in range(1, 9)]
    for case in cases:
        subprocess.run([str(exe), case], check=True, timeout=10)
    print(f"PASS: {len(cases)} actual lifecycle reservation/reset cases; no hardware accessed")


if __name__ == "__main__":
    main()
