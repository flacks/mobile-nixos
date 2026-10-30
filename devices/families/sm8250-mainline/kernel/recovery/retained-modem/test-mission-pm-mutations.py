#!/usr/bin/env python3
"""Execute Mission suspend and loader accounting regressions; compilation is no proof."""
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
        ('suspend-without-mission-receipt', 'mhi_pci_recovery_suspend_ready',
         'r->epoch.phase == MHI_RECOVERY_TRANSPORT_READY', 'true'),
        ('suspend-with-stale-epoch', 'mhi_pci_recovery_suspend_ready',
         'r->epoch.generation == r->context_generation &&', 'true &&'),
        ('runtime-suspend-omits-guard', 'mhi_pci_runtime_suspend',
         'if (!mhi_pci_recovery_suspend_ready(mhi_cntrl))', 'if (false)'),
        ('runtime-refusal-leaks-operation', 'mhi_pci_runtime_suspend',
         'if (!mhi_pci_recovery_suspend_ready(mhi_cntrl)) {\n\t\terr = -EBUSY;\n\t\tgoto out;',
         'if (!mhi_pci_recovery_suspend_ready(mhi_cntrl)) {\n\t\treturn -EBUSY;'),
        ('system-refusal-leaks-operation', 'mhi_pci_suspend',
         'if (!mhi_pci_recovery_suspend_ready(&mhi_pdev->mhi_cntrl)) {\n\t\tmhi_recovery_operation_put(&mhi_pdev->mhi_cntrl, token);',
         'if (!mhi_pci_recovery_suspend_ready(&mhi_pdev->mhi_cntrl)) {'),
        ('loader-get-put-requires-mission', 'mhi_pci_recovery_pm_ready',
         'r->power_up_generation == r->context_generation;',
         'r->power_up_generation == r->context_generation &&\n\t\tr->epoch.phase == MHI_RECOVERY_TRANSPORT_READY;'),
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
        runner = 'test-pm-callbacks.py'
        binary = 'pm-callbacks'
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
    print(f'PASS: {len(results)} compiled missing Mission/PM-lifetime variants fail behaviorally')


if __name__ == '__main__':
    main()
