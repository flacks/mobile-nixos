#!/usr/bin/env python3
"""Execute unsafe first-grant and pre-start PM variants; compilation is no proof."""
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
        ('first-without-owner-check', 'mhi_pci_recovery_first_start',
         'ret = mhi_pci_recovery_owner_check(p);', 'ret = 0;'),
        ('first-without-producer-join', 'mhi_pci_recovery_first_start',
         'synchronize_srcu(&r->operations);', '(void)r;'),
        ('first-accepts-old-context', 'mhi_pci_recovery_first_empty', '!c->mhi_ctxt', 'true'),
        ('first-accepts-consumed-powerup', 'mhi_pci_recovery_first_empty', '!r->power_up_generation', 'true'),
        ('first-accepts-missing-core', 'mhi_pci_recovery_first_empty', 'r->core_registered &&', 'true &&'),
        ('first-without-pbl-check', 'mhi_pci_recovery_first_start',
         'ret = mhi_pci_recovery_fresh_pbl(p);', 'ret = 0;'),
        ('first-without-master-off-check', 'mhi_pci_recovery_first_start',
         'if (ret || command == (u16)~0 || (command & PCI_COMMAND_MASTER))',
         'if (false && (ret || command == (u16)~0 || (command & PCI_COMMAND_MASTER)))'),
        ('first-without-grant-readback', 'mhi_pci_recovery_first_start',
         'if (ret || command == (u16)~0 || !(command & PCI_COMMAND_MASTER))',
         'if (false && (ret || command == (u16)~0 || !(command & PCI_COMMAND_MASTER)))'),
        ('first-without-outer-lease', 'mhi_pci_recovery_first_start',
         'token = mhi_recovery_operation_get(c);', 'token = 0;'),
        ('first-releases-before-grant', 'mhi_pci_recovery_first_start',
         'pci_set_master(frame.endpoint);',
         'mhi_recovery_operation_put(c, token);\n\ttoken = 0;\n\tpci_set_master(frame.endpoint);'),
        ('first-does-not-record-consumption', 'mhi_pci_recovery_first_start',
         'p->recovery_start_generation = 1;', 'p->recovery_start_generation = 0;'),
        ('first-omits-worker-launch', 'mhi_pci_recovery_first_start',
         'mhi_pci_recovery_frame_launch(&frame);', '(void)frame;'),
        ('pm-allows-unconsumed-first-start', 'mhi_pci_recovery_pm_ready',
         'r->power_up_generation == r->context_generation', 'true'),
        ('restart-without-outer-lease', 'mhi_pci_recovery_start',
         'token = mhi_recovery_operation_get(c);', 'token = 0;'),
        ('restart-releases-before-grant', 'mhi_pci_recovery_start',
         'pci_set_master(frame.endpoint);',
         'mhi_recovery_operation_put(c, token);\n\ttoken = 0;\n\tpci_set_master(frame.endpoint);'),
        ('owner-skips-current-keeper-check', 'mhi_pci_recovery_owner_check',
         'return qcom_pcie_recovery_pin_check(ep, domain, cookie);',
         '(void)domain;\n\t(void)cookie;\n\treturn 0;'),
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
        runner = 'test-normal-start.py' if scope == 'mhi_pci_recovery_start' else (
                 'test-pm-callbacks.py' if scope == 'mhi_pci_recovery_pm_ready' else (
                 'test-owner-invalidation.py' if scope == 'mhi_pci_recovery_owner_check' else 'test-first-start.py')
                 )
        binary = 'normal-start' if runner == 'test-normal-start.py' else (
                 'pm-callbacks' if runner == 'test-pm-callbacks.py' else (
                 'owner-invalidation' if runner == 'test-owner-invalidation.py' else 'first-start')
                 )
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
    print(f'PASS: {len(results)} compiled unsafe initial-start variants fail behaviorally')


if __name__ == '__main__':
    main()
