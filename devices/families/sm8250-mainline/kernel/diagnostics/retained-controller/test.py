"""Compile actual retained diagnostic functions with synthetic hardware peers."""
import argparse
import os
from pathlib import Path
import shlex
import subprocess
import tempfile


def function(source, name):
    # Restrict the signature to its final paragraph, not previous functions.
    pos = source.find(name + "(")
    if pos < 0:
        raise SystemExit("FAIL: retained capability missing: " + name)
    start = source.rfind("\n\n", 0, pos) + 2
    end = source.index("\n}", pos) + 2
    return source[start:end]


def main():
    p = argparse.ArgumentParser()
    p.add_argument("source", type=Path)
    p.add_argument("--sanitize", action="store_true")
    args = p.parse_args()
    source = (args.source / "drivers/pci/controller/dwc/pcie-qcom.c").read_text()
    names = ["qcom_pcie_retained_cycle"]
    code = "\n\n".join(function(source, name) for name in names)
    with tempfile.TemporaryDirectory(prefix="retained-", dir=os.environ.get("NIX_BUILD_TOP")) as work:
        c = Path(work) / "test.c"
        exe = Path(work) / "test"
        command = shlex.split(os.environ.get("HOST_CC", "cc")) + ["-std=gnu11", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function", "-Wno-unused-parameter", str(c), "-o", str(exe)]
        if args.sanitize:
            command += ["-fsanitize=address,undefined", "-fno-omit-frame-pointer"]
        mhi = (args.source / "drivers/bus/mhi/host/pci_generic.c").read_text()
        pci = (args.source / "drivers/pci/pci-driver.c").read_text()
        start = mhi.index("static DEVICE_ATTR(retained_diagnostic_once,")
        end = mhi.index("\n};", mhi.index("retained_diagnostic_groups[]", start)) + 3
        registration = mhi[start:end]
        start = mhi.index("static struct pci_driver mhi_pci_driver = {")
        end = mhi.index("\n};", start) + 3
        registration += "\n\n" + mhi[start:end]
        fixture = Path(__file__).with_name("registration.c").read_text()
        fixture = fixture.replace("/* ATTRIBUTE REGISTRATION */", registration)
        fixture = fixture.replace("/* PCI REGISTRATION */", function(pci, "__pci_register_driver"))
        c.write_text(fixture)
        subprocess.run(command, check=True)
        for case in ["embedded", "disabled", "generic"]:
            subprocess.run([str(exe), case], check=True, timeout=10)
        print("PASS: 3 PCI registration/attribute visibility cases")
        c.write_text(Path(__file__).with_suffix(".c").read_text().replace("/* CONTROLLER CODE */", code))
        subprocess.run(command, check=True)
        cases = ["success", "wrong-id", "unexpected-master", "repeat", "perst", "init", "phy", "phy-off", "sid-readback", "root", "sid", "setup", "link", "config"]
        for case in cases:
            subprocess.run([str(exe), case], check=True, timeout=10)
        print(f"PASS: {len(cases)} controller cases")
        names = ["mhi_pci_retained_child", "mhi_pci_retained_offline", "mhi_pci_retained_restore", "mhi_pci_retained_epoch"]
        code = "\n\n".join(function(mhi, name) for name in names)
        c.write_text(Path(__file__).with_name("mhi.c").read_text().replace("/* MHI CODE */", code))
        subprocess.run(command, check=True)
        cases = ["offline-" + s for s in ["clean", "started", "suspended", "context", "bhi", "bhie", "fbc", "rddm", "fast", "pm", "wake", "packets", "child"]]
        cases += ["restore-" + s for s in ["ok", "load", "master", "bar"]]
        cases += ["epoch-" + s for s in ["ok", "length", "register-length", "offset", "unaligned", "old-amss", "reset-timeout", "ready-timeout", "ignored", "control"]]
        for case in cases:
            subprocess.run([str(exe), case], check=True, timeout=10)
        print(f"PASS: {len(cases)} MHI cases")
        code = "\n\n".join(function(mhi, name) for name in ["mhi_pci_retained_run", "retained_diagnostic_once_store"])
        c.write_text(Path(__file__).with_name("entry.c").read_text().replace("/* ENTRY CODE */", code))
        subprocess.run(command, check=True)
        cases = ["success", "disabled", "no-cap", "bad-command", "wrong-board", "wrong-host", "wrong-device", "removed", "extra-endpoint", "wrong-domain", "wrong-rc", "domain-null", "domain-change", "active", "no-baseline", "bad-pm", "pending-transition", "pending-worker", "worker-restarted", "repeat", "controller-refusal", "controller-failure", "restore-failure", "epoch-failure", "abort-failure", "late-master"]
        cases += ["lock-" + s for s in ["serial", "sleep", "host", "rescan", "root", "endpoint", "mhi"]]
        for case in cases:
            subprocess.run([str(exe), case], check=True, timeout=10)
        print(f"PASS: {len(cases)} entry/transaction cases")
        code = "\n\n".join(function(mhi, name) for name in ["mhi_pci_recovery_work", "mhi_pci_reset_done"])
        c.write_text(Path(__file__).with_name("legacy.c").read_text().replace("/* RECOVERY CALLBACKS */", code))
        subprocess.run(command, check=True)
        for callback in ["recovery", "reset"]:
            for case in ["embedded", "generic", "prepare-failure", "start-failure", "offline", "owned"]:
                subprocess.run([str(exe), callback, case], check=True, timeout=10)
        print("PASS: 10 existing callback cases and 2 quarantine cases")
        power = (args.source / "kernel/power/main.c").read_text()
        code = function(power, "trylock_system_sleep")
        code += "\n\n" + "\n\n".join(function(source, name) for name in ["qcom_pcie_retained_safe_write", "qcom_pcie_retained_cfg_read", "qcom_pcie_retained_cfg_write"])
        code += "\n\n" + "\n\n".join(function(mhi, name) for name in ["mhi_pci_read_reg", "mhi_pci_write_reg"])
        c.write_text(Path(__file__).with_name("fences.c").read_text().replace("/* FENCES CODE */", code))
        subprocess.run(command, check=True)
        subprocess.run([str(exe)], check=True, timeout=10)

if __name__ == "__main__":
    main()
