"""Execute unsafe C mutations against the real transport fixtures; no devices."""
from pathlib import Path
import argparse
import hashlib
import json
import os
import resource
import shutil
import subprocess
import sys
import tempfile


def main():
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
    p = argparse.ArgumentParser()
    p.add_argument("source", type=Path)
    p.add_argument("--output", type=Path, required=True)
    args = p.parse_args()
    args.output.mkdir(parents=True, exist_ok=False)
    core = "drivers/bus/mhi/host/retained.c"
    init = "drivers/bus/mhi/host/init.c"
    pci = "drivers/bus/mhi/host/pci_generic.c"
    # Every variant compiles, executes and must fail a runtime assertion.
    mutations = [
        ("missing-quiet-confirmation", core, "if (!r->post_request_quiet) {", "if (false) {", "--core-only", "pre-request-gap"),
        ("early-m0", core, "\tr->stage = MHI_RETAINED_PUBLICATION;", "\tr->m0_requested = true;\n\tio->write(io->opaque, MHICTRL, 0x200);\n\tr->stage = MHI_RETAINED_PUBLICATION;", "--core-only", "success"),
        ("missing-address-half", core, "ret = mhi_retained_write_ack(io, registers[i].offset, registers[i].value);", "if (i == 1) continue;\n\t\tret = mhi_retained_write_ack(io, registers[i].offset, registers[i].value);", "--core-only", "success"),
        ("missing-readback", core, "ret = io->read(io->opaque, offset, &readback);", "readback = value; ret = 0;", "--core-only", "success"),
        ("early-free", init, "if (READ_ONCE(mhi_cntrl->diagnostic_context_retained))", "if (false)", "--core-only", "success"),
        ("ordinary-fence-bypass", pci, "if (mhi_pdev->retained_owned) {", "if (false) {", "--integration-only", "legacy-fences"),
        ("duplicate-grant", pci, "ret = mhi_pci_retained_bhi_transfer(p, firmware);", "ret = mhi_pci_retained_bhi_transfer(p, firmware);\n\tif (!ret) ret = qcom_pcie_retained_bhi_dma(endpoint, true);", "--integration-only", "success"),
        ("host-only-m0", core, "if (r->m0_event) {", "r->m0_event = true;\n\t\tif (r->m0_event) {", "--core-only", "status-only"),
        ("unbounded-polls", core, "while (r->polls < 200)", "while (r->polls < 400)", "--core-only", "status-only"),
        ("excess-credits", core, "63 * sizeof(struct mhi_ring_element)", "64 * sizeof(struct mhi_ring_element)", "--core-only", "producer-outside"),
        ("missing-payload-barrier", core, "\t\tdma_rmb();", "\t\t/* barrier removed */", "--core-only", "success"),
        ("normal-handler-activation", core, "\tr->stage = MHI_RETAINED_PRIME;", "\tenable_irq(0);\n\tr->stage = MHI_RETAINED_PRIME;", "--core-only", "success"),
        ("interrupt-capability-bypass", pci, "current != cap->task || in_interrupt() ||", "current != cap->task ||", "--integration-only", "cap-irq"),
        ("skip-revoke", pci, "if (p->retained_bhi_prepared) {", "if (false && p->retained_bhi_prepared) {", "--integration-only", "success"),
        ("skip-abort", pci, "p->retained_abort_result = qcom_pcie_retained_abort(endpoint);", "p->retained_abort_result = 0;", "--integration-only", "success"),
    ]
    records = []
    for name, file, before, after, mode, case in mutations:
        with tempfile.TemporaryDirectory(prefix="retained-mutant-", dir=os.environ.get("NIX_BUILD_TOP")) as d:
            root = Path(d) / "source"
            shutil.copytree(args.source, root)
            target = root / file
            original = target.read_text()
            assert before in original, (name, "mutation no longer applies")
            changed = original.replace(before, after)
            target.write_text(changed)
            cmd = [sys.executable, "-B", str(Path(__file__).with_name("test-transport.py")), str(root), mode, "--case", case]
            result = subprocess.run(cmd, text=True, capture_output=True, timeout=30)
            output = result.stdout + result.stderr
            (args.output / (name + ".log")).write_text(output)
            assert result.returncode != 0, (name, "unsafe mutation survived")
            assert "Assertion" in output and "failed" in output and " error:" not in output, (name, output[-2000:])
            records.append(dict(name=name, file=file, case=case, returncode=result.returncode,
                                mutated_source_sha256=hashlib.sha256(changed.encode()).hexdigest(),
                                runtime_rejected=True))
            print("PASS: runtime rejected", name)
    (args.output / "results.json").write_text(json.dumps(records, indent=2) + "\n")
    print(f"PASS: {len(records)} executed unsafe mutations rejected")


if __name__ == "__main__":
    main()
