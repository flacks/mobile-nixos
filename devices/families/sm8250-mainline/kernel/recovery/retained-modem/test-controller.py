"""Exercise actual QCOM recovery ownership with hardware operations substituted."""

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
    directory = Path(__file__).resolve().parent
    extractor = runpy.run_path(str(directory / "test-channels.py"),
                              run_name="extractor")["function"]
    code = (args.source / "drivers/pci/controller/dwc/pcie-qcom.c").read_text()
    names = [
        "qcom_pcie_retained_cfg_read", "qcom_pcie_retained_cfg_write",
        "qcom_pcie_retained_gate_config", "__qcom_pcie_retained_diagnostic",
        "qcom_pcie_retained_diagnostic",
        "qcom_pcie_retained_bhi_owner", "qcom_pcie_recovery_release",
        "qcom_pcie_recovery_owner", "qcom_pcie_recovery_begin",
        "__qcom_pcie_recovery_check", "qcom_pcie_recovery_check_reset",
        "qcom_pcie_recovery_check",
        "qcom_pcie_recovery_handoff", "qcom_pcie_recovery_abort",
    ]
    actual = "\n\n".join(extractor(code, name) for name in names)
    # The real gate installs the real rejecting ops; no stubbed fence here.
    start = code.index("static struct pci_ops qcom_pcie_retained_cfg_ops = {")
    ops = code[start:code.index("\n};", start) + 3]
    actual = actual.replace(extractor(code, "qcom_pcie_retained_gate_config"),
        ops + "\n" + extractor(code, "qcom_pcie_retained_gate_config"))
    fixture = (directory / "controller-handoff.c").read_text().replace(
        "/* ACTUAL QCOM HANDOFF CODE */", actual,
    )
    args.workdir.mkdir(parents=True, exist_ok=True)
    source = args.workdir / "controller.c"
    source.write_text(fixture)
    binary = args.workdir / "controller"
    command = shlex.split(os.environ.get("HOST_CC", "cc")) + [
        "-std=gnu11", "-Wall", "-Wextra", "-Werror",
        "-Wno-unused-parameter", "-Wno-unused-function",
        str(source), "-o", str(binary),
    ]
    if args.sanitize:
        command += [
            "-fsanitize=address,undefined", "-fno-sanitize-recover=all",
            "-fno-omit-frame-pointer",
        ]
    subprocess.run(command, check=True, timeout=45)
    cases = [
        "success", "repeated", "group-failure", "domain-use-failure",
        "foreign-domain", "domain-after-hold", "no-effect", "cycle-failure",
        "abort", "wrong-task", "irq-begin", "irq-handoff", "private-keeper",
        "invalid-read", "master-on", "memory-off", "link-lost", "stale-handoff",
        "board", "missing-consumer", "missing-apply", "consume-refusal", "legacy",
        "sid-lost", "root-lost", "wrong-fence-domain", "check-generation",
        "offline-success", "offline-failure",
    ]
    for case in cases:
        subprocess.run(
            [str(binary), case], check=True, timeout=10,
            env={**os.environ, "ASAN_OPTIONS": "detect_leaks=1:halt_on_error=1",
                 "UBSAN_OPTIONS": "halt_on_error=1:print_stacktrace=1"},
        )
    print(f"PASS: {len(cases)} actual-QCOM ownership/return cases")


if __name__ == "__main__":
    main()
