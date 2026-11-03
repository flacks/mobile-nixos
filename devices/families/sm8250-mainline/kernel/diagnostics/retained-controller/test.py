"""Compile actual retained diagnostic functions with synthetic hardware peers."""
import argparse
import os
import re
from pathlib import Path
import shlex
import subprocess
import sys
import tempfile


def function(source, name):
    match = re.search(r"(?m)^[A-Za-z_][^;{}]*?\b" + re.escape(name) + r"\([^;{}]*\)\n\{", source)
    if not match:
        raise SystemExit("FAIL: retained capability missing: " + name)
    return source[match.start():source.index("\n}", match.end()) + 2]


def main():
    p = argparse.ArgumentParser()
    p.add_argument("source", type=Path)
    p.add_argument("--sanitize", action="store_true")
    p.add_argument("--cold-core-only", action="store_true")
    p.add_argument("--cold-probe-only", action="store_true")
    args = p.parse_args()
    source = (args.source / "drivers/pci/controller/dwc/pcie-qcom.c").read_text()
    names = ["qcom_pcie_retained_cycle"]
    code = "\n\n".join(function(source, name) for name in names)
    with tempfile.TemporaryDirectory(prefix="retained-", dir=os.environ.get("NIX_BUILD_TOP")) as work:
        c = Path(work) / "test.c"
        exe = Path(work) / "test"
        command = shlex.split(os.environ.get("HOST_CC", "cc")) + ["-std=gnu11", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function", "-Wno-unused-parameter", str(c), "-o", str(exe)]
        if args.sanitize:
            command += ["-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-fno-omit-frame-pointer", "-fno-pie", "-no-pie"]
        core = (args.source / "drivers/bus/mhi/host/main.c").read_text()
        init = (args.source / "drivers/bus/mhi/host/init.c").read_text()
        pm = (args.source / "drivers/bus/mhi/host/pm.c").read_text()
        mhi = (args.source / "drivers/bus/mhi/host/pci_generic.c").read_text()
        offline = "\n\n".join(function(mhi, n) for n in ["mhi_pci_retained_child", "mhi_pci_retained_offline"])
        cold = "\n\n".join(function(core, n) for n in ["mhi_intvec_handler", "mhi_intvec_threaded_handler", "mhi_irq_handler"])
        cold += "\n\n" + function(init, "mhi_prepare_for_power_up") + "\n\n" + function(pm, "mhi_async_power_up")
        cold += "\n\n" + function(init, "mhi_init_irq_setup") + "\n\n" + function(init, "mhi_deinit_free_irq")
        cold += "\n\n" + function(init, "mhi_register_controller") + "\n\n" + function(init, "mhi_unregister_controller")
        attrs = init[init.index("static struct attribute *mhi_dev_attrs[]"):init.index("/* MHI protocol requires")]
        if "static umode_t mhi_dev_attr_visible(" in init:
            attrs = function(init, "mhi_dev_attr_visible") + "\n" + attrs
        header = (args.source / "include/linux/mhi.h").read_text()
        device_macro = next(line for line in header.splitlines() if line.startswith("#define to_mhi_device("))
        state_enum = re.search(r"enum mhi_state \{.*?\n\};", header, re.S)
        internal = (args.source / "drivers/bus/mhi/host/internal.h").read_text()
        queue_api = re.search(r"^int mhi_queue_state_transition\([^;]+;", internal, re.M)
        if not state_enum or not queue_api:
            raise SystemExit("FAIL: missing production MHI state/queue declarations")
        operation_api = ""
        runtime_header = args.source / "drivers/bus/mhi/host/recovery-internal.h"
        if runtime_header.exists():
            operation_api = "#define COLD_HAS_RECOVERY_RUNTIME 1\n"
            if "mhi_recovery_publish_initial" in runtime_header.read_text():
                operation_api += "#define COLD_HAS_INITIAL_CONSTRUCTION 1\n"
                cold += "\n\n" + function((args.source / "drivers/bus/mhi/host/recovery-runtime.c").read_text(), "mhi_recovery_publish_initial")
            for path in [args.source / "include/linux/mhi-recovery.h", runtime_header]:
                operation_api += re.sub(r'^#include [^\n]+\n', '', path.read_text(), flags=re.M) + "\n"
        c.write_text(Path(__file__).with_name("cold-core.c").read_text().replace("/* CORE CODE */", cold).replace("/* OFFLINE CODE */", offline).replace("/* ATTRIBUTE CODE */", attrs).replace("/* MHI DEVICE MACRO */", device_macro).replace("/* PRODUCTION MHI STATE */", state_enum.group()).replace("/* PRODUCTION QUEUE API */", queue_api.group()).replace("/* PRODUCTION OPERATION API */", operation_api))
        subprocess.run(command + ["-Wno-sign-compare"], check=True)
        core_cases = ["register-held-offline", "register-held-transport-child", "register-held-foreign-child", "register-device-add", "register-held", "register-normal", "register-parse", "register-command", "register-workqueue", "register-ida", "register-primary-irq", "register-event-irq", "register-device", "irq-setup", "irq-setup-error", "visibility", "normal-visibility", "primary", "threaded", "event", "prepare", "start", "normal-primary", "normal-prepare", "normal-start"]
        if runtime_header.exists():
            core_cases += [f'{prefix}{kind}' for prefix in ['unregistered-', 'blocked-irq-']
                           for kind in ['primary', 'threaded', 'event']]
        if "COLD_HAS_INITIAL_CONSTRUCTION" in operation_api:
            core_cases += ["operational-register", "operational-register-fails", "operational-add-fails", "operational-sysfs-fails", "operational-publish", "operational-live-context"]
        for case in core_cases:
            subprocess.run([str(exe), case], check=True, timeout=10)
        print(f"PASS: {len(core_cases)} cold/normal core/registration-to-offline cases")
        if args.cold_core_only:
            return
        mhi = (args.source / "drivers/bus/mhi/host/pci_generic.c").read_text()
        probe_names = ["mhi_pci_recovery_mode", "mhi_pci_controller_init", "mhi_pci_probe_hold_put", "mhi_pci_probe_hold", "mhi_pci_probe", "mhi_pci_remove"]
        probe = function(mhi, "mhi_pci_claim") + "\n\n" + function(mhi, "mhi_pci_get_irqs") + "\n\n"
        probe += "\n\n".join(function(mhi, n) for n in probe_names if re.search(r"(?m)^static [^;{}]*?\b" + n + r"\(", mhi))
        c.write_text(Path(__file__).with_name("cold-probe.c").read_text().replace("/* PROBE CODE */", probe))
        subprocess.run(command, check=True)
        cases = ["transport", "transport-no-bootstrap", "transport-no-diagnostic", "transport-no-hold", "cold", "cold-remove", "cold-consumed-remove", "normal", "disabled", "consumed", "generic", "board", "subsystem", "vf", "wrong-rc", "wrong-host", "removed", "extra-endpoint", "domain-null", "domain-type", "domain-change", "serial", "sleep", "host-lock", "rescan", "root-lock", "inactive-host", "inactive-root", "transition-endpoint", "pm-error", "wrapper", "enable", "map", "mask", "vectors", "irq-array", "save", "store", "registration", "not-offline", "master", "all-ones", "command-read", "late-master", "claim-master", "claim-all-ones", "claim-command-read", "late-all-ones", "late-command-read"]
        cases += ["normal-" + variant for variant in ["vf", "vf-fallback", "sideband", "edl", "no-poll", "sahara", "qdu100", "qdu100-name"]]
        for case in cases:
            subprocess.run([str(exe), case], check=True, timeout=10)
        print(f"PASS: {len(cases)} cold probe/normal/failure cases")
        if args.cold_probe_only:
            return
        pci = (args.source / "drivers/pci/pci-driver.c").read_text()
        start = mhi.index("static DEVICE_ATTR(retained_diagnostic_once,")
        end = mhi.index("\n};", mhi.index("retained_diagnostic_groups[]", start)) + 3
        registration = mhi[start:end]
        # The operational group's real metadata/visibility is exercised too;
        # callbacks remain typed leaves in this PCI-registration-only fixture.
        if 'static DEVICE_ATTR(operational_recovery_status,' in mhi:
            op_start = mhi.index('static DEVICE_ATTR(operational_recovery_status,')
            op_end = mhi.index('\n};', mhi.index('static const struct attribute_group mhi_pci_operational_group', op_start)) + 3
            registration = function(mhi, 'mhi_pci_recovery_mode') + '\n' + mhi[op_start:op_end] + '\n' + registration
        start = mhi.index("static struct pci_driver mhi_pci_driver = {")
        end = mhi.index("\n};", start) + 3
        registration += "\n\n" + mhi[start:end]
        fixture = Path(__file__).with_name("registration.c").read_text()
        fixture = fixture.replace("/* ATTRIBUTE REGISTRATION */", registration)
        fixture = fixture.replace("/* PCI REGISTRATION */", function(pci, "__pci_register_driver"))
        c.write_text(fixture)
        subprocess.run(command, check=True)
        for case in ["embedded", "disabled", "generic", "bootstrap", "bootstrap-no-hold", "bootstrap-generic", "transport", "transport-no-hold", "transport-no-bootstrap", "transport-disabled", "transport-generic"]:
            subprocess.run([str(exe), case], check=True, timeout=10)
        print("PASS: 11 PCI registration/attribute visibility cases")
        fixture = Path(__file__).with_suffix(".c").read_text()
        if "(*offline_effect)(void *)" in code:
            fixture = fixture.replace("qcom_pcie_retained_cycle(&p)",
                                      "qcom_pcie_retained_cycle(&p, NULL, NULL)")
        c.write_text(fixture.replace("/* CONTROLLER CODE */", code))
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
        cases += ["epoch-" + s for s in ["ok", "length", "register-length", "offset", "unaligned", "old-amss", "reset-timeout", "ready-timeout", "ignored", "control", "pre-control", "pre-reset", "reset-read", "status-read", "syserr", "wrong-state", "no-ready-flag", "last-polls", "pbl"]]
        for case in cases:
            subprocess.run([str(exe), case], check=True, timeout=10)
        print(f"PASS: {len(cases)} MHI cases")
        code = "\n\n".join(function(mhi, name) for name in ["mhi_pci_retained_run", "mhi_pci_retained_store", "retained_diagnostic_once_store", "retained_bootstrap_once_store", "retained_transport_once_store"])
        c.write_text(Path(__file__).with_name("entry.c").read_text().replace("/* ENTRY CODE */", code))
        subprocess.run(command, check=True)
        cases = ["success", "disabled", "no-cap", "bad-command", "wrong-board", "wrong-host", "wrong-device", "removed", "extra-endpoint", "wrong-domain", "wrong-rc", "domain-null", "domain-change", "active", "no-baseline", "bad-pm", "pending-transition", "pending-worker", "worker-restarted", "repeat", "controller-refusal", "cold-controller-refusal", "controller-failure", "restore-failure", "epoch-failure", "abort-failure", "late-master"]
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
        strip_includes = lambda value: re.sub(r"^#include [^\n]+\n", "", value, flags=re.M)
        policy_header = operation_header = operation_bodies = ""
        if runtime_header.exists():
            policy_header = "#define FENCES_HAS_OPERATIONAL 1\n" + strip_includes(
                (args.source / "include/linux/mhi-recovery.h").read_text())
            operation_header = strip_includes(runtime_header.read_text())
            runtime_source = (args.source / "drivers/bus/mhi/host/recovery-runtime.c").read_text()
            operation_bodies = "\n\n".join(function(runtime_source, name) for name in
                ["mhi_recovery_operation_get", "mhi_recovery_operation_put", "mhi_recovery_blocked"])
        c.write_text(Path(__file__).with_name("fences.c").read_text()
            .replace("/* FENCES CODE */", code)
            .replace("/* PRODUCTION POLICY HEADER */", policy_header)
            .replace("/* PRODUCTION RUNTIME HEADER */", operation_header)
            .replace("/* PRODUCTION OPERATION BODIES */", operation_bodies))
        subprocess.run(command, check=True)
        subprocess.run([str(exe)], check=True, timeout=10)
        bootstrap = [sys.executable, "-B", str(Path(__file__).with_name("test-bootstrap.py")), str(args.source)]
        if args.sanitize:
            bootstrap += ["--sanitize"]
        for mode in [[], ["--transfer-only"], ["--run-only"], ["--admission-only"], ["--composed-only"]]:
            subprocess.run(bootstrap + mode, check=True)


        transport = [sys.executable, "-B", str(Path(__file__).with_name("test-transport.py")), str(args.source)]
        if args.sanitize:
            transport += ["--sanitize"]
        for mode in ["--context-only", "--core-only", "--integration-only", "--chain-only"]:
            subprocess.run(transport + [mode], check=True)

if __name__ == "__main__":
    main()
