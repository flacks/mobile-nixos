#!/usr/bin/env python3
"""Execute current-context recovery, non-replay and cached-result regressions; compilation is no proof."""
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
        ('current-without-opened-context', 'pci_generic.c', 'mhi_pci_recovery_current_start',
         'r->context_generation != generation ||', 'false ||', 'current-start'),
        ('current-without-start-decision', 'pci_generic.c', 'mhi_pci_recovery_current_start',
         'p->recovery_start_generation != generation ||', 'false ||', 'current-start'),
        ('current-without-old-destructor', 'pci_generic.c', 'mhi_pci_recovery_current_start',
         'r->retired_generation == generation - 1 &&', 'true &&', 'current-start'),
        ('current-without-handoff', 'pci_generic.c', 'mhi_pci_recovery_current_start',
         'p->recovery_handoff_generation == generation)', 'true)', 'current-start'),
        ('current-without-callback-receipt', 'pci_generic.c', 'mhi_pci_recovery_current_start',
         'w->callbacks_drained;', 'true;', 'current-start'),
        ('current-with-future-powerup', 'pci_generic.c', 'mhi_pci_recovery_current_start',
         'r->power_up_generation > generation ||', 'false ||', 'current-start'),
        ('current-with-stale-bhi', 'pci_generic.c', 'mhi_pci_recovery_current_start',
         '(r->bhi.image && r->bhi.generation != generation)', 'false', 'current-start'),
        ('retry-after-controller-attempt', 'pci_generic.c', 'mhi_pci_recovery_current_start',
         '!p->recovery_attempted &&', 'true &&', 'current-start'),
        ('retry-while-in-progress', 'pci_generic.c', 'mhi_pci_recovery_current_start',
         'p->recovery_result != -EINPROGRESS &&', 'true &&', 'current-start'),
        ('retry-with-unknown-abort', 'pci_generic.c', 'mhi_pci_recovery_current_start',
         'p->recovery_abort_result == -ENODATA;', 'true;', 'current-start'),
        ('failure-poisons-later-context', 'pci_generic.c', 'mhi_pci_recovery_record_start_failure',
         'if (r->epoch.generation == generation && p->recovery_start_generation == generation)',
         'if (true)', 'current-start'),
        ('failure-loses-original-result', 'pci_generic.c', 'mhi_pci_recovery_record_start_failure',
         'p->recovery_start_result = result;', 'p->recovery_start_result = 0; (void)result;', 'current-start'),
        ('failure-terminalizes-current-context', 'pci_generic.c', 'mhi_pci_recovery_record_start_failure',
         'mhi_recovery_start_failed(&r->epoch, generation)', '1', 'current-start'),
        ('action-omits-original-keeper', 'pci_generic.c', 'mhi_pci_recovery_run_mode',
         'ret = mhi_pci_recovery_owner_check(p);', 'ret = 0;', 'recovery-action'),
        ('policy-accepts-missing-retirement', 'recovery.c', 'mhi_recovery_start_context_valid',
         'epoch->retirement_verified && epoch->old_retired;', 'true;', 'epoch'),
        ('policy-reuses-wrong-pre-effect-source', 'recovery.c', 'mhi_recovery_start_context_valid',
         'epoch->source_generation == epoch->generation &&', 'true &&', 'epoch'),
        ('policy-reuses-wrong-pre-effect-origin', 'recovery.c', 'mhi_recovery_start_context_valid',
         'epoch->origin_phase == epoch->phase &&', 'true &&', 'epoch'),
    ]

    def run(mutation):
        name, file, scope, old, new, suite = mutation
        output = args.workdir / name
        source = output / 'source'
        shutil.copytree(args.source, source)
        path = source / 'drivers/bus/mhi/host' / file
        text = path.read_text();target = extract(text, scope)
        if target.count(old) != 1:
            raise ValueError('absent or ambiguous mutation: ' + name)
        path.write_text(text.replace(target, target.replace(old, new, 1), 1))
        work = output / 'test'
        runner = 'test.py' if suite == 'epoch' else 'test-' + suite + '.py'
        binary = suite
        command = [sys.executable, '-B', str(directory / runner), str(source), '--workdir', str(work)]
        if args.sanitize:
            command.append('--sanitize')
        result = subprocess.run(command, capture_output=True, text=True, timeout=60)
        log = result.stdout + result.stderr
        (output / 'output.log').write_text(log)
        compiled = (work / binary).is_file()
        rejected = compiled and result.returncode != 0 and ('failed:' in log.lower() or 'assertion' in log.lower())
        return dict(mutation=name, command=command, compiled=compiled, exit=result.returncode,
                    behavioral_rejection=rejected, log=str(output / 'output.log'))

    with ThreadPoolExecutor(max_workers=4) as pool:
        results = list(pool.map(run, mutations))
    (args.workdir / 'results.json').write_text(json.dumps(results, indent=2) + '\n')
    for result in results:
        print(result['mutation'], result['compiled'], result['behavioral_rejection'])
    assert all(result['behavioral_rejection'] for result in results)
    print(f'PASS: {len(results)} compiled missing current-context/recovery variants fail behaviorally')


if __name__ == '__main__':
    main()
