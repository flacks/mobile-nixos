#!/usr/bin/env python3
"""Reject compiled violations of PM admission, reference and vote ownership."""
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
        ('pm-without-lease', 'mhi_pci_pm_operation_get',
         'token = mhi_recovery_operation_get(c);', 'token = 0;'),
        ('pm-ignores-blocked', 'mhi_pci_pm_operation_get',
         'mhi_recovery_blocked(c)', 'false'),
        ('pm-ignores-retained-owner', 'mhi_pci_pm_operation_get',
         'READ_ONCE(p->retained_owned)', 'false'),
        ('get-without-lease', 'mhi_pci_runtime_get',
         'token = mhi_recovery_operation_get(mhi_cntrl);', 'token = 0;'),
        ('get-loses-reference-after-close', 'mhi_pci_runtime_get',
         'pm_runtime_get_noresume(mhi_cntrl->cntrl_dev);\n\t\treturn 0;', 'return 0;'),
        ('get-resumes-blocked-hardware', 'mhi_pci_runtime_get',
         'pm_runtime_get_noresume(mhi_cntrl->cntrl_dev);\n\t\tret = 0;',
         'ret = pm_runtime_get(mhi_cntrl->cntrl_dev);'),
        ('put-without-lease', 'mhi_pci_runtime_put',
         'token = mhi_recovery_operation_get(mhi_cntrl);', 'token = 0;'),
        ('put-loses-reference-after-close', 'mhi_pci_runtime_put',
         'pm_runtime_put_noidle(mhi_cntrl->cntrl_dev);\n\t\treturn;', 'return;'),
        ('put-schedules-blocked-hardware', 'mhi_pci_runtime_put',
         'pm_runtime_put_noidle(mhi_cntrl->cntrl_dev);\n\telse',
         'pm_runtime_put(mhi_cntrl->cntrl_dev);\n\telse'),
        ('suspend-loses-operation-put', 'mhi_pci_runtime_suspend',
         'mhi_recovery_operation_put(mhi_cntrl, token);', '(void)token;'),
        ('resume-loses-operation-put', 'mhi_pci_runtime_resume',
         'mhi_recovery_operation_put(mhi_cntrl, token);', '(void)token;'),
        ('system-suspend-releases-before-callback', 'mhi_pci_suspend',
         'pm_runtime_disable(dev);',
         'mhi_recovery_operation_put(&mhi_pdev->mhi_cntrl, token);\n\ttoken = 0;\n\tpm_runtime_disable(dev);'),
        ('system-resume-releases-before-callback', 'mhi_pci_resume',
         'if (mhi_pdev->fast_state.active)',
         'mhi_recovery_operation_put(&mhi_pdev->mhi_cntrl, token);\n\ttoken = 0;\n\tif (mhi_pdev->fast_state.active)'),
        ('freeze-uses-legacy-destructor', 'mhi_pci_freeze',
         'if (mhi_cntrl->recovery)', 'if (false)'),
        ('restore-restarts-legacy-worker', 'mhi_pci_restore',
         'if (mhi_pdev->mhi_cntrl.recovery)', 'if (false)'),
        ('system-suspend-does-not-own-vote', 'mhi_pci_suspend',
         'test_and_set_bit(MHI_PCI_DEV_SYSTEM_PM_DISABLED, &mhi_pdev->status)',
         'test_bit(MHI_PCI_DEV_SYSTEM_PM_DISABLED, &mhi_pdev->status)'),
        ('system-resume-drops-vote-twice', 'mhi_pci_system_pm_put',
         'test_and_clear_bit(MHI_PCI_DEV_SYSTEM_PM_DISABLED, &p->status)',
         'test_bit(MHI_PCI_DEV_SYSTEM_PM_DISABLED, &p->status)'),
        ('blocked-resume-leaves-disable-vote', 'mhi_pci_resume',
         'if (mhi_pdev && mhi_pdev->mhi_cntrl.recovery)', 'if (false)'),
    ]

    def run(mutation):
        name, scope, old, new = mutation
        output = args.workdir / name
        source = output / 'source'
        shutil.copytree(args.source, source)
        path = source / 'drivers/bus/mhi/host/pci_generic.c'
        text = path.read_text()
        target = extract(text, scope)
        if target.count(old) != 1:
            raise ValueError('absent or ambiguous mutation: ' + name)
        path.write_text(text.replace(target, target.replace(old, new, 1), 1))
        work = output / 'test'
        command = [sys.executable, '-B', str(directory / 'test-pm-callbacks.py'),
                   str(source), '--workdir', str(work)]
        if args.sanitize:
            command.append('--sanitize')
        result = subprocess.run(command, capture_output=True, text=True, timeout=60)
        log = result.stdout + result.stderr
        (output / 'output.log').write_text(log)
        compiled = (work / 'pm-callbacks').is_file()
        rejected = compiled and result.returncode != 0 and 'failed:' in log.lower()
        return dict(mutation=name, command=command, compiled=compiled,
                    exit=result.returncode, behavioral_rejection=rejected,
                    log=str(output / 'output.log'))

    with ThreadPoolExecutor(max_workers=4) as pool:
        results = list(pool.map(run, mutations))
    (args.workdir / 'results.json').write_text(json.dumps(results, indent=2) + '\n')
    for result in results:
        print(result['mutation'], result['compiled'], result['behavioral_rejection'])
    assert all(result['behavioral_rejection'] for result in results)
    print(f'PASS: {len(results)} compiled unsafe PM mutations fail behaviorally')


if __name__ == '__main__':
    main()
