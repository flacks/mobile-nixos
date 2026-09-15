#!/usr/bin/env python3
"""Exercise actual PMIC Type-C wake ownership with injected IRQ failures."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shlex
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent
REL = Path("drivers/usb/typec/tcpm/qcom")
FILES = ["qcom_pmic_typec.h", "qcom_pmic_typec.c",
         "qcom_pmic_typec_port.c", "qcom_pmic_typec_pdphy.c"]
FUNCTIONS = ["qcom_pmic_typec_register_wake_irq",
             "qcom_pmic_typec_clear_wake_irqs",
             "qcom_pmic_typec_cleanup_wake_irqs",
             "qcom_pmic_typec_suspend", "qcom_pmic_typec_complete"]

MOCKS = r"""
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
struct device { void *data; bool may_wakeup; };
#define dev_get_drvdata(dev) ((dev)->data)
#define device_may_wakeup(dev) ((dev)->may_wakeup)
#define dev_warn(...) ((void)0)
/* @wake_irq_type@ */
struct pmic_typec {
  struct device *dev;
  struct pmic_typec_wake_irq *wake_irqs;
  unsigned int max_wake_irqs, nr_wake_irqs;
};
static int depth[32], enables[32], disables[32], shared_parent_depth;
static int fail_enable, fail_disable, underflows;
static int enable_irq_wake(int irq)
{
  enables[irq]++;
  if (irq == fail_enable) return -EIO;
  depth[irq]++;
  shared_parent_depth++;
  return 0;
}
static int disable_irq_wake(int irq)
{
  disables[irq]++;
  if (!depth[irq]) { underflows++; return -EINVAL; }
  if (irq == fail_disable) return -EIO;
  depth[irq]--;
  shared_parent_depth--;
  return 0;
}
"""


def sha(data):
    return hashlib.sha256(data).hexdigest()


def reconstruct(kernel, root):
    for name in FILES:
        path = root / REL / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes((kernel / REL / name).read_bytes())
    package = HERE.parent
    names = re.findall(r"\./(patches/[^\s]+\.patch)",
                       (package / "default.nix").read_text())
    assert names and len(names) == len(set(names))
    manifest = []
    for name in names:
        data = (package / name).read_bytes()
        blocks = re.split(r"(?m)(?=^diff --git )", data.decode())
        delta = "".join(b for b in blocks if any(
            b.startswith(f"diff --git a/{REL / f} b/{REL / f}\n")
            for f in FILES))
        if delta:
            subprocess.run(["patch", "--batch", "--forward", "--fuzz=0", "-p1"],
                           input=delta, text=True, cwd=root, check=True,
                           capture_output=True)
            manifest.append({"path": name, "sha256": sha(data)})
    assert manifest, "No Type-C patches applied"
    return {f: (root / REL / f).read_text() for f in FILES}, manifest


def harness(texts):
    source = texts["qcom_pmic_typec.c"]
    header = texts["qcom_pmic_typec.h"]
    irq_type = re.search(r"struct pmic_typec_wake_irq \{.*?\n\};", header, re.S)
    assert irq_type, "Missing actual wake ownership type"
    actual = []
    for name in FUNCTIONS:
        found = re.findall(r"(?ms)^(?:static )?(?:int|void) " + name +
                           r"\([^;]*?\n\{.*?^\}", source)
        assert len(found) == 1, name
        actual.append(found[0])
    assert ".suspend = qcom_pmic_typec_suspend," in source
    assert ".complete = qcom_pmic_typec_complete," in source
    assert ".pm = pm_sleep_ptr(&qcom_pmic_typec_pm_ops)," in source
    probe = source[source.index("static int qcom_pmic_typec_probe("):]
    assert probe.index("qcom_pmic_typec_pdphy_probe(") < probe.index(
        "devm_add_action_or_reset(dev, qcom_pmic_typec_cleanup_wake_irqs, tcpm)")
    assert "devm_device_init_wakeup(dev)" in probe
    for f in FILES[2:]:
        body = texts[f][texts[f].index("int qcom_pmic_typec_"):]
        assert body.index("devm_request_threaded_irq(") < body.index(
            "qcom_pmic_typec_register_wake_irq(tcpm, irq)")
        assert re.search(r"qcom_pmic_typec_register_wake_irq\(tcpm, irq\);\n"
                         r"\s*if \(ret\)\n\s*return ret;", body)
    return (MOCKS.replace("/* @wake_irq_type@ */", irq_type.group()) +
            "\n".join(actual) + "\n" +
            (HERE / "qcom-pmic-typec-wake-cases.c").read_text())


def run_case(root, code, name):
    src = root / (name + ".c")
    binary = root / name
    src.write_text(code)
    command = shlex.split(os.environ.get("CC", "cc")) + [
        "-std=gnu11", "-Wall", "-Wextra", "-Werror", "-O2",
        "-fsanitize=undefined", str(src), "-o", str(binary)]
    subprocess.run(command, check=True)
    result = subprocess.run([str(binary)], capture_output=True, text=True)
    return {"exit_code": result.returncode, "output": result.stdout,
            "stderr": result.stderr, "harness_sha256": sha(code.encode())}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--kernel-source", required=True, type=Path)
    parser.add_argument("--report", type=Path)
    parser.add_argument("--scratch-dir", type=Path, default="/dev/shm")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="oneplus8-typec-wake-",
                                     dir=args.scratch_dir) as work:
        root = Path(work)
        texts, patches = reconstruct(args.kernel_source, root)
        code = harness(texts)
        baseline = run_case(root, code, "wake")
        mutations = {}
        changes = {
            "ignore_arming_failure": (
                "qcom_pmic_typec_cleanup_wake_irqs(tcpm);\n\t\t\treturn ret;",
                "qcom_pmic_typec_cleanup_wake_irqs(tcpm);\n\t\t\treturn 0;"),
            "forget_failed_cleanup": (
                "if (ret) {\n\t\t\tif (!error)",
                "if (ret) {\n\t\t\twake->enabled = false;\n\t\t\tif (!error)"),
            "ignore_wake_policy": (
                "if (ret || !device_may_wakeup(dev))", "if (ret)"),
        }
        for name, (old, new) in changes.items():
            assert code.count(old) == 1, name
            mutations[name] = run_case(root, code.replace(old, new), name)
        passed = baseline["exit_code"] == 0 and all(
            m["exit_code"] != 0 and "FAIL:" in m["output"]
            for m in mutations.values())
    print(baseline["output"], end="")
    print("Fault mutations rejected:", sum(m["exit_code"] != 0
                                           for m in mutations.values()))
    report = {"passed": passed, "baseline": baseline, "mutations": mutations,
              "patches": patches,
              "sources": {f: sha(s.encode()) for f, s in texts.items()},
              "scope": "Actual C with mocked IRQ ownership; no physical wake or kernel concurrency proof."}
    if args.report:
        args.report.write_text(json.dumps(report, indent=2) + "\n")
    return 0 if passed else 1


if __name__ == "__main__":
    raise SystemExit(main())
