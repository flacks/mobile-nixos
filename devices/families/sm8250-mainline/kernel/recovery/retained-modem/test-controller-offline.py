"""Run the real cycle: offline effects must fail closed before root reinit."""
import argparse
import os
from pathlib import Path
import runpy
import shlex
import subprocess


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("source", type=Path)
    parser.add_argument("--workdir", required=True, type=Path)
    parser.add_argument("--sanitize", action="store_true")
    args = parser.parse_args()
    here = Path(__file__).resolve().parent
    legacy = Path(os.environ.get(
        "MHI_COMPAT_TESTS", here.parent.parent / "diagnostics/retained-controller"))
    extract = runpy.run_path(str(here / "test-channels.py"), run_name="extractor")["function"]
    code = extract((args.source / "drivers/pci/controller/dwc/pcie-qcom.c").read_text(),
                   "qcom_pcie_retained_cycle")
    fixture = (legacy / "test.c").read_text().split("int main(", 1)[0]
    fixture = fixture.replace("/* CONTROLLER CODE */",
        "#define msleep offline_msleep\n"
        "static void offline_msleep(unsigned int milliseconds);\n"
        + code + "\n#undef msleep\n")
    # The old single-argument API still compiles for a behavioral RED: it simply
    # never invokes the new effect. Do not make a missing prototype the test.
    args_call = "(p), (effect), (data)" if "(*offline_effect)(void *)" in code else "(p)"
    fixture += f"\n#define CALL_CYCLE(p, effect, data) qcom_pcie_retained_cycle({args_call})\n"
    fixture += (here / "controller-offline.c").read_text()
    args.workdir.mkdir(parents=True, exist_ok=True)
    source = args.workdir / "offline.c"
    source.write_text(fixture)
    binary = args.workdir / "offline"
    cmd = shlex.split(os.environ.get("HOST_CC", "cc")) + [
        "-std=gnu11", "-Wall", "-Wextra", "-Werror", "-Wno-unused-parameter",
        "-Wno-unused-function", str(source), "-o", str(binary)]
    if args.sanitize:
        cmd += ["-fsanitize=address,undefined", "-fno-sanitize-recover=all",
                "-fno-omit-frame-pointer", "-fno-pie", "-no-pie"]
    subprocess.run(cmd, check=True, timeout=45)
    cases = ["success", "effect-fails", "assert-fails", "phy-off-fails",
             "later-init-fails", "later-link-fails", "default"]
    for case in cases:
        subprocess.run([str(binary), case], check=True, timeout=10)
    print(f"PASS: {len(cases)} actual offline-stage cases; no hardware accessed")


if __name__ == "__main__":
    main()
