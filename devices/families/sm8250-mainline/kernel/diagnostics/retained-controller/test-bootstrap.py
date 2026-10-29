"""Actual-C retained BHI ownership and transfer regressions."""
from pathlib import Path
import argparse
import os
import re
import resource
import shlex
import subprocess
import tempfile


def function(source, name):
    match = re.search(r"(?m)^[A-Za-z_][^;{}]*?\b" + re.escape(name) + r"\([^;{}]*\)\n\{", source)
    if not match:
        raise SystemExit("FAIL: missing retained bootstrap capability: " + name)
    return source[match.start():source.index("\n}", match.end()) + 2]


def main():
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
    parser = argparse.ArgumentParser()
    parser.add_argument("source", type=Path)
    parser.add_argument("--sanitize", action="store_true")
    parser.add_argument("--transfer-only", action="store_true")
    parser.add_argument("--run-only", action="store_true")
    parser.add_argument("--admission-only", action="store_true")
    parser.add_argument("--composed-only", action="store_true")
    args = parser.parse_args()
    if args.admission_only:
        pci = (args.source / "drivers/bus/mhi/host/pci_generic.c").read_text()
        code = "\n\n".join(function(pci, n) for n in ["mhi_pci_retained_run", "mhi_pci_retained_store", "retained_diagnostic_once_store", "retained_bootstrap_once_store", "retained_transport_once_store"])
        fixture = Path(__file__).with_name("entry.c").read_text().replace("/* ENTRY CODE */", code)
        with tempfile.TemporaryDirectory(prefix="retained-bhi-") as work:
            c, exe = Path(work) / "test.c", Path(work) / "test"
            c.write_text(fixture)
            command = shlex.split(os.environ.get("HOST_CC", "cc")) + ["-std=gnu11", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function", "-Wno-unused-parameter"]
            if args.sanitize:
                command += ["-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-fno-omit-frame-pointer"]
            subprocess.run(command + [str(c), "-o", str(exe)], check=True)
            cases = ["bootstrap-success", "bootstrap-no-flag", "bootstrap-no-hold", "bootstrap-no-provenance", "bootstrap-no-core-hold", "bootstrap-no-owner"]
            cases += ['transport-' + n for n in ['success','no-mode','no-bootstrap','no-cap','no-provenance','no-core-hold','no-owner','legacy-bootstrap','legacy-diagnostic','bad-command','wrong-device','domain-change','active','repeat','controller-refusal','restore-failure',*["lock-"+s for s in ['serial','sleep','host','rescan','root','endpoint','mhi']]]]
            for case in cases:
                subprocess.run([str(exe), case], check=True, timeout=10)
            print(f"PASS: {len(cases)} retained bootstrap/transport admission cases")
        return
    if args.run_only:
        pci = (args.source / "drivers/bus/mhi/host/pci_generic.c").read_text()
        code = "\n\n".join(function(pci, n) for n in ["mhi_pci_retained_bhi_image", "mhi_pci_retained_bootstrap_run"])
        fixture = Path(__file__).with_name("bootstrap-run.c").read_text().replace("/* BOOTSTRAP RUN CODE */", code)
        with tempfile.TemporaryDirectory(prefix="retained-bhi-") as work:
            c, exe = Path(work) / "test.c", Path(work) / "test"
            c.write_text(fixture)
            command = shlex.split(os.environ.get("HOST_CC", "cc")) + ["-std=gnu11", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function", "-Wno-unused-parameter"]
            if args.sanitize:
                command += ["-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-fno-omit-frame-pointer"]
            subprocess.run(command + [str(c), "-o", str(exe)], check=True)
            cases = ["success", "unconfigured", "wrong-size", "wrong-digest", "wrong-hash", "missing-image", "controller-refusal", "controller-failure", "restore-failure", "transfer-failure", "revoke-failure", "abort-failure"]
            for case in cases:
                subprocess.run([str(exe), case], check=True, timeout=10)
            print(f"PASS: {len(cases)} retained bootstrap transaction cases")
        return
    if args.transfer_only:
        pci = (args.source / "drivers/bus/mhi/host/pci_generic.c").read_text()
        code = "\n\n".join(function(pci, n) for n in ["mhi_pci_retained_bhi_range", "mhi_pci_retained_bhi_transfer"])
        fixture = Path(__file__).with_name("bootstrap.c").read_text().replace("/* BOOTSTRAP TRANSFER CODE */", code)
        with tempfile.TemporaryDirectory(prefix="retained-bhi-") as work:
            c, exe = Path(work) / "test.c", Path(work) / "test"
            c.write_text(fixture)
            command = shlex.split(os.environ.get("HOST_CC", "cc")) + ["-std=gnu11", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function", "-Wno-unused-parameter"]
            if args.sanitize:
                command += ["-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-fno-omit-frame-pointer"]
            subprocess.run(command + [str(c), "-o", str(exe)], check=True)
            cases = ["captured-BHI-only", "success", "short-BAR", "short-registers", "oversize-registers", "invalid-registers", "bad-BHI", "unaligned-BHI", "BHI-inside-registers", "bad-BHIE", "invalid-BHIE", "unaligned-BHIE", "absent-BHIE", "absent-BHIE-requires-fbc", "absent-BHIE-requires-rddm", "absent-BHIE-requires-segments", "overlap-BHIE", "BHIE-inside-registers", "short-BHIE-window", "wrong-EE", "pre-reset", "pre-invalid-status", "pre-syserr", "pre-ready-bit", "pre-ready-state", "pre-M0", "stale-status", "stale-doorbell", "stale-BHIE-tx-low", "stale-BHIE-tx-high", "stale-BHIE-tx-size", "stale-BHIE-tx-doorbell", "stale-BHIE-tx-status", "stale-BHIE-rx-low", "stale-BHIE-rx-high", "stale-BHIE-rx-size", "stale-BHIE-rx-doorbell", "stale-BHIE-rx-status", "stale-context", "buffer-failure", "dma-range", "metadata-ignored", "grant-failure", "transfer-timeout", "transfer-invalid", "transfer-error", "transfer-reserved", "unexpected-EE", "ready-timeout", "syserr"]
            cases += ["captured-BHI-only:" + case for case in ["wrong-EE", "pre-reset", "pre-invalid-status", "pre-syserr", "pre-ready-bit", "pre-M0", "stale-status", "stale-doorbell", "stale-context", "buffer-failure", "dma-range", "metadata-ignored", "partial-address", "grant-failure", "transfer-timeout", "transfer-invalid", "transfer-error", "transfer-reserved", "unexpected-EE", "ready-timeout", "syserr"]]
            for case in cases:
                subprocess.run([str(exe), case], check=True, timeout=10)
            print(f"PASS: {len(cases)} retained bootstrap transfer cases")
        return
    pcie = (args.source / "drivers/pci/controller/dwc/pcie-qcom.c").read_text()
    names = ["qcom_pcie_retained_bhi_owner", "qcom_pcie_retained_bhi_prepare", "qcom_pcie_retained_bhi_dma"]
    code = "\n\n".join(function(pcie, name) for name in names)
    start = pcie.index("struct qcom_pcie_retained_bhi {")
    keeper = pcie[start:pcie.index("\n};", start) + 3]
    fixture = Path(__file__).with_name("bootstrap-controller.c").read_text()
    fixture = fixture.replace("/* KEEPER STRUCT */", keeper).replace("/* CONTROLLER BOOTSTRAP CODE */", code)
    if args.composed_only:
        pci = (args.source / "drivers/bus/mhi/host/pci_generic.c").read_text()
        transfer = Path(__file__).with_name("bootstrap.c").read_text().replace("/* BOOTSTRAP TRANSFER CODE */", "\n\n".join(function(pci, n) for n in ["mhi_pci_retained_bhi_range", "mhi_pci_retained_bhi_transfer"]))
        fixture = "#define BOOTSTRAP_COMPOSED\n" + fixture + transfer + Path(__file__).with_name("bootstrap-composed.c").read_text()
    with tempfile.TemporaryDirectory(prefix="retained-bhi-", dir=os.environ.get("NIX_BUILD_TOP")) as work:
        c, exe = Path(work) / "test.c", Path(work) / "test"
        c.write_text(fixture)
        command = shlex.split(os.environ.get("HOST_CC", "cc")) + ["-std=gnu11", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function", "-Wno-unused-parameter"]
        if args.sanitize:
            command += ["-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-fno-omit-frame-pointer"]
        subprocess.run(command + [str(c), "-o", str(exe)], check=True)
        if args.composed_only:
            cases = ["success", "stale-BHIE", "dma-oom", "partial-address", "metadata-ignored", "enable-ignored", "readback-invalid", "revoke-ignored", "transfer-timeout", "ready-timeout"]
            cases += ["captured-BHI-only", "absent-BHIE-requires-fbc", "absent-BHIE-requires-rddm", "absent-BHIE-requires-segments"]
            cases += ["captured-BHI-only:" + case for case in ["wrong-EE", "pre-reset", "pre-syserr", "stale-doorbell", "dma-oom", "partial-address", "metadata-ignored", "enable-ignored", "readback-invalid", "revoke-ignored", "transfer-timeout", "ready-timeout"]]
        else:
            cases = ["success", "unowned", "invalid-cycle", "removed", "foreign-domain", "empty-image", "keeper-oom", "group-failure", "domain-use-failure", "dma-oom", "prepare-repeat", "enable-ignored", "readback-invalid", "map-failure", "revoke-ignored"]
        for case in cases:
            subprocess.run([str(exe), case], check=True, timeout=10)
        print(f"PASS: {len(cases)} retained bootstrap {'composed' if args.composed_only else 'controller'} cases")


if __name__ == "__main__":
    main()
