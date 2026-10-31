#!/usr/bin/env python3
"""Reject lost, borrowed or duplicated PM ownership during frame adoption."""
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
        ('reject-post-launch-owner',
         'p->recovery_pm_disabled > p->recovery_pm_held',
         'p->recovery_pm_disabled != p->recovery_pm_held'),
        ('lose-reacquired-disable-votes', 'if (i >= f->disabled)', 'if (!f->adopted)'),
        ('borrow-missing-disable-vote',
         '(i >= f->disabled || dev->power.disable_depth > 0)', 'true'),
        ('forget-owned-disable-prefix',
         'f->disabled = p->recovery_pm_disabled;', 'f->disabled = 0;'),
        ('duplicate-adopted-usage-reference',
         'if (!f->adopted)\n\t\t\tpm_runtime_get_noresume(dev);',
         'if (true)\n\t\t\tpm_runtime_get_noresume(dev);'),
        ('disable-depth-wrapped',
         '(i < f->disabled || dev->power.disable_depth < 7)', 'true'),
    ]

    def run(mutation):
        name, old, new = mutation
        output = args.workdir / name
        source = output / 'source'
        shutil.copytree(args.source, source)
        path = source / 'drivers/bus/mhi/host/pci_generic.c'
        text = path.read_text()
        target = extract(text, 'mhi_pci_recovery_frame_get_mode')
        if target.count(old) != 1:
            raise ValueError(f'absent or ambiguous mutation: {name}')
        path.write_text(text.replace(target, target.replace(old, new, 1), 1))
        work = output / 'test'
        command = [sys.executable, '-B', str(directory / 'test-owner-frame.py'),
                   str(source), '--workdir', str(work)]
        if args.sanitize:
            command.append('--sanitize')
        run = subprocess.run(command, capture_output=True, text=True, timeout=60)
        log = run.stdout + run.stderr
        (output / 'output.log').write_text(log)
        compiled = (work / 'owner-frame').is_file()
        rejected = compiled and run.returncode != 0 and 'failed:' in log.lower()
        return dict(mutation=name, command=command, compiled=compiled,
                    exit=run.returncode, behavioral_rejection=rejected,
                    log=str(output / 'output.log'))

    with ThreadPoolExecutor(max_workers=4) as pool:
        results = list(pool.map(run, mutations))
    (args.workdir / 'results.json').write_text(json.dumps(results, indent=2) + '\n')
    for result in results:
        print(result['mutation'], result['compiled'], result['behavioral_rejection'])
    assert all(result['behavioral_rejection'] for result in results)
    print(f'PASS: {len(results)} compiled unsafe PM-adoption mutations fail behaviorally')


if __name__ == '__main__':
    main()
