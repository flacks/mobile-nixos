#!/usr/bin/env python3
"""Require compiled behavioral rejection of late producers and early teardown."""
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
    mutations = []
    for scope in ['mhi_pci_is_alive', 'mhi_pci_poll_start', 'mhi_pci_poll_worker',
                  'health_check', 'mhi_pci_status_cb']:
        mutations += [
            (scope + '-no-lease', scope,
             'token = mhi_recovery_operation_get(mhi_cntrl);', 'token = 0;'),
            (scope + '-no-block', scope,
             'mhi_recovery_blocked(mhi_cntrl)', 'false'),
            (scope + '-put-before-body', scope,
             '\tif (mhi_recovery_blocked(mhi_cntrl)',
             '\tmhi_recovery_operation_put(mhi_cntrl, token);\n\ttoken = 0;\n'
             '\tif (mhi_recovery_blocked(mhi_cntrl)'),
        ]
    mutations += [
        ('quiesce-without-producer-join', 'mhi_pci_recovery_quiesce',
         'synchronize_srcu(&r->operations);', '(void)r;'),
        ('status-null-drvdata', 'mhi_pci_status_cb',
         '!mhi_pdev || READ_ONCE(mhi_pdev->retained_owned)',
         'READ_ONCE(mhi_pdev->retained_owned)'),
        ('close-without-join', 'mhi_pci_recovery_close',
         'ret = mhi_recovery_detach(c);',
         'WRITE_ONCE(r->detached, true);\n\tWRITE_ONCE(r->blocked, true);\n\tret = 0;'),
        ('close-rearmable-timer', 'mhi_pci_recovery_close',
         'timer_shutdown_sync(&mhi_pdev->health_check_timer);',
         '(void)mhi_pdev;'),
        ('close-recovery-before-timer', 'mhi_pci_recovery_close',
         'timer_shutdown_sync(&mhi_pdev->health_check_timer);',
         'cancel_work_sync(&mhi_pdev->recovery_work);\n'
         '\ttimer_shutdown_sync(&mhi_pdev->health_check_timer);'),
        ('close-without-poll-cancel', 'mhi_pci_recovery_close',
         'mhi_pci_poll_stop(mhi_pdev);', '(void)mhi_pdev;'),
        ('close-from-poll-worker', 'mhi_pci_recovery_close',
         'current_work() == &mhi_pdev->poll_work.work ||', 'false ||'),
        ('close-from-recovery-worker', 'mhi_pci_recovery_close',
         'current_work() == &mhi_pdev->recovery_work)', 'false)'),
        ('remove-with-legacy-release', 'mhi_pci_remove',
         'if (mhi_cntrl->recovery || mhi_pdev->recovery_private)', 'if (false)'),
        ('remove-without-cpu-close', 'mhi_pci_remove',
         'if (mhi_pci_recovery_close(mhi_pdev))', 'if (false)'),
        ('shutdown-unqualified-power-change', 'mhi_pci_shutdown',
         'if (mhi_pdev->mhi_cntrl.recovery || mhi_pdev->recovery_private)', 'if (false)'),
        ('remove-private-without-runtime', 'mhi_pci_remove',
         ' || mhi_pdev->recovery_private', ''),
        ('shutdown-private-without-runtime', 'mhi_pci_shutdown',
         ' || mhi_pdev->recovery_private', ''),
        ('remove-null-drvdata', 'mhi_pci_remove',
         'if (!mhi_pdev)', 'if (false && !mhi_pdev)'),
        ('shutdown-null-drvdata', 'mhi_pci_shutdown',
         'if (!mhi_pdev)', 'if (false && !mhi_pdev)'),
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
            raise ValueError(f'absent or ambiguous mutation: {name}')
        path.write_text(text.replace(target, target.replace(old, new, 1), 1))
        work = output / 'test'
        runner = 'test-driver-teardown.py' if scope in ['mhi_pci_remove', 'mhi_pci_shutdown'] else 'test-producers.py'
        command = [sys.executable, '-B', str(directory / runner),
                   str(source), '--workdir', str(work)]
        if args.sanitize:
            command.append('--sanitize')
        run = subprocess.run(command, capture_output=True, text=True, timeout=60)
        log = run.stdout + run.stderr
        (output / 'output.log').write_text(log)
        compiled = (work / 'producers').is_file()
        # Sanitizer evidence of the injected NULL dereference is behavioral too.
        rejected = compiled and run.returncode != 0 and (
            'failed:' in log.lower() or 'exit -11' in log or
            'runtime error: member access within null pointer' in log)
        return dict(mutation=name, command=command, compiled=compiled,
                    exit=run.returncode, behavioral_rejection=rejected,
                    log=str(output / 'output.log'))

    with ThreadPoolExecutor(max_workers=4) as pool:
        results = list(pool.map(run, mutations))
    (args.workdir / 'results.json').write_text(json.dumps(results, indent=2) + '\n')
    for result in results:
        print(result['mutation'], result['compiled'], result['behavioral_rejection'])
    assert all(result['behavioral_rejection'] for result in results)
    print(f'PASS: {len(results)} compiled unsafe producer mutations fail behaviorally')


if __name__ == '__main__':
    main()
