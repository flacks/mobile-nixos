#!/usr/bin/env python3
"""Execute unsafe constructor and borrowed-probe variants; compilation is no proof."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import json
from pathlib import Path
import runpy
import shutil
import subprocess
import sys


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('source', type=Path)
    parser.add_argument('--workdir', type=Path, required=True)
    parser.add_argument('--sanitize', action='store_true')
    args = parser.parse_args()
    args.workdir.mkdir(parents=True, exist_ok=False)
    directory = Path(__file__).resolve().parent
    extract = runpy.run_path(str(directory / 'test-channels.py'))['function']
    mutations = [
        ('probe-recursively-owns-endpoint', 'mhi_pci_recovery_probe_frame_get',
         'f->root_locked = true;', 'f->root_locked = true;\n\tf->endpoint_locked = true;'),
        ('probe-accepts-existing-runtime', 'mhi_pci_recovery_probe_frame_get',
         'c->recovery || c->mhi_dev', 'c->mhi_dev'),
        ('probe-wraps-pm-depth', 'mhi_pci_recovery_probe_frame_get',
         'dev->power.disable_depth < 7', 'true'),
        ('probe-skips-domain-recheck', 'mhi_pci_recovery_probe_frame_get',
         'if (iommu_get_domain_for_dev(c->cntrl_dev) != f->domain)', 'if (false)'),
        ('null-runtime-fabricates-context', 'mhi_pci_recovery_frame_put',
         'context = r ? f->context_generation : 0;', 'context = r ? f->context_generation : 1;'),
        ('probe-skips-reservation', 'mhi_pci_recovery_probe',
         'ret = mhi_pci_recovery_owner_reserve(p, frame.root, frame.host);', 'ret = 0;'),
        ('probe-overwrites-original-owner', 'mhi_pci_recovery_probe',
         'if (pci_get_drvdata(pdev))', 'if (false)'),
        ('probe-accepts-null-request', 'mhi_pci_recovery_probe',
         '!pdev || !request ||', '!pdev ||'),
        ('probe-skips-runtime-init', 'mhi_pci_recovery_probe',
         'ret = mhi_recovery_runtime_init(c, &p->recovery_runtime, &pdev->dev,\n\t\t\t\t      frame.domain, request);', 'ret = 0;'),
        ('probe-registers-static-events', 'mhi_pci_recovery_probe',
         'mhi_register_controller(c, &p->recovery_resources.config)', 'mhi_register_controller(c, config)'),
        ('probe-powers-up-under-borrowed-lock', 'mhi_pci_recovery_probe',
         'ret = mhi_pci_recovery_owner_publish(p);', 'mhi_prepare_for_power_up(c);\n\tret = mhi_pci_recovery_owner_publish(p);'),
        ('probe-skips-pin-abort', 'mhi_pci_recovery_probe',
         'cleanup = mhi_pci_recovery_owner_abort_pin(p);', 'cleanup = 0;'),
        ('probe-skips-srcu-cleanup', 'mhi_pci_recovery_probe',
         'cleanup_srcu_struct(&r->users);', '(void)r;'),
        ('probe-returns-error-after-quarantine', 'mhi_pci_recovery_probe',
         '\treturn 0;\n}', '\treturn ret;\n}'),
        ('owner-publishes-without-keeper', 'mhi_pci_recovery_owner_publish',
         'ret = qcom_pcie_recovery_pin_publish(ep, cookie);', 'ret = 0;'),
        ('owner-opens-after-invalidation', 'mhi_pci_recovery_owner_publish',
         'ret = o->invalidated ? -ESHUTDOWN : mhi_recovery_publish_initial(c);',
         'ret = mhi_recovery_publish_initial(c);'),
        ('resource-construction-grants-master', 'mhi_pci_resources_claim',
         'pci_clear_master(pdev);', 'pci_set_master(pdev);'),
    ]

    def run(mutation):
        name, scope, old, new = mutation
        output = args.workdir / name
        source = output / 'source'
        shutil.copytree(args.source, source)
        path = source / 'drivers/bus/mhi/host/pci_generic.c'
        text = path.read_text();target = extract(text, scope)
        if target.count(old) != 1:
            raise ValueError('absent or ambiguous mutation: ' + name)
        path.write_text(text.replace(target, target.replace(old, new, 1), 1))
        work = output / 'test'
        runner = 'test-bootstrap-frame.py' if scope == 'mhi_pci_recovery_probe_frame_get' else 'test-private-probe.py'
        binary = 'bootstrap-frame' if runner == 'test-bootstrap-frame.py' else 'private-probe'
        command = [sys.executable, '-B', str(directory / runner), str(source), '--workdir', str(work)]
        if args.sanitize:
            command.append('--sanitize')
        result = subprocess.run(command, capture_output=True, text=True, timeout=60)
        log = result.stdout + result.stderr
        (output / 'output.log').write_text(log)
        compiled = (work / binary).is_file()
        rejected = compiled and result.returncode != 0 and 'failed:' in log.lower()
        return dict(mutation=name, command=command, compiled=compiled, exit=result.returncode,
                    behavioral_rejection=rejected, log=str(output / 'output.log'))

    with ThreadPoolExecutor(max_workers=4) as pool:
        results = list(pool.map(run, mutations))
    (args.workdir / 'results.json').write_text(json.dumps(results, indent=2) + '\n')
    for result in results:
        print(result['mutation'], result['compiled'], result['behavioral_rejection'])
    assert all(result['behavioral_rejection'] for result in results)
    print(f'PASS: {len(results)} compiled unsafe private-constructor variants fail behaviorally')


if __name__ == '__main__':
    main()
