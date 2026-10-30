#!/usr/bin/env python3
"""Require compiled, behaviorally rejected queue/context/IRQ lifetime defects."""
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
        ('queue-no-lease', 'pm.c', 'mhi_queue_state_transition',
         'token = mhi_recovery_operation_get(mhi_cntrl);', 'token = 0;', 'state-queue'),
        ('queue-lease-ends-before-enqueue', 'pm.c', 'mhi_queue_state_transition',
         '\tqueue_work(mhi_cntrl->hiprio_wq, &mhi_cntrl->st_worker);',
         '\tmhi_recovery_operation_put(mhi_cntrl, token);\n\ttoken = 0;\n\tqueue_work(mhi_cntrl->hiprio_wq, &mhi_cntrl->st_worker);', 'state-queue'),
        ('empty-context-destructor', 'init.c', '__mhi_unprepare_after_power_down',
         'if (mhi_cntrl->mhi_ctxt)\n\t\tmhi_deinit_dev_ctxt(mhi_cntrl);',
         'mhi_deinit_dev_ctxt(mhi_cntrl);', 'contexts'),
        ('orphan-owners-hidden', 'init.c', 'mhi_recovery_orphaned_contexts',
         'return r && !mhi_cntrl->mhi_ctxt &&', 'return r && false && !mhi_cntrl->mhi_ctxt &&', 'contexts'),
        ('orphan-released-before-check', 'init.c', 'mhi_recovery_retire_contexts',
         '} else if (mhi_recovery_orphaned_contexts(mhi_cntrl)) {',
         '} else if (false && mhi_recovery_orphaned_contexts(mhi_cntrl)) {', 'contexts'),
        ('irq-setup-no-lease', 'init.c', 'mhi_init_irq_setup',
         'token = mhi_recovery_operation_get(mhi_cntrl);', 'token = 0;', 'irq-registration'),
        ('irq-registration-not-recorded', 'init.c', 'mhi_init_irq_setup',
         'WRITE_ONCE(r->irqs_registered, true);', 'WRITE_ONCE(r->irqs_registered, false);', 'irq-registration'),
        ('irq-constructor-claims-failed-setup', 'init.c', 'mhi_init_irq_setup',
         '\t/* Setup BHI_INTVEC IRQ */',
         '\tif (r)\n\t\tr->irqs_registered = true;\n\t/* Setup BHI_INTVEC IRQ */', 'irq-registration'),
        ('irq-enable-no-lease', 'recovery-irq.c', 'mhi_recovery_irq_enable',
         'token = mhi_recovery_operation_get(mhi_cntrl);', 'token = 0;', 'irq-registration'),
        ('irq-detach-no-operation-join', 'recovery-runtime.c', 'mhi_recovery_detach',
         'synchronize_srcu(&r->operations);', '(void)r;', 'irq-registration'),
        ('irq-double-handler-free', 'recovery-irq.c', 'mhi_recovery_irq_detach',
         'WRITE_ONCE(r->irqs_registered, false);', 'WRITE_ONCE(r->irqs_registered, true);', 'irq-registration'),
    ]

    def run(mutation):
        name, relative, scope, old, new, suite = mutation
        output = args.workdir / name
        source = output / 'source'
        shutil.copytree(args.source, source)
        path = source / 'drivers/bus/mhi/host' / relative
        text = path.read_text()
        target = extract(text, scope)
        if target.count(old) != 1:
            raise ValueError(f'absent or ambiguous mutation: {name}')
        path.write_text(text.replace(target, target.replace(old, new, 1), 1))
        work = output / 'test'
        command = [sys.executable, '-B', str(directory / f'test-{suite}.py'),
                   str(source), '--workdir', str(work)]
        if args.sanitize:
            command.append('--sanitize')
        result = subprocess.run(command, capture_output=True, text=True, timeout=60)
        log = result.stdout + result.stderr
        (output / 'output.log').write_text(log)
        binary = work / {'contexts': 'contexts', 'state-queue': 'state-queue',
                         'irq-registration': 'irq-registration'}[suite]
        caught = result.returncode != 0 and binary.is_file() and 'failed:' in log and (
            'exit -6' in log or 'exit 86' in log or 'exit status 86' in log)
        return dict(mutation=name, command=command, compiled=binary.is_file(),
                    exit=result.returncode, behavioral_rejection=caught,
                    log=str(output / 'output.log'))

    with ThreadPoolExecutor(max_workers=4) as pool:
        results = list(pool.map(run, mutations))
    (args.workdir / 'results.json').write_text(json.dumps(results, indent=2) + '\n')
    for result in results:
        print(result['mutation'], result['compiled'], result['behavioral_rejection'])
    assert all(result['behavioral_rejection'] for result in results)
    print(f'PASS: {len(results)} compiled unsafe mutations fail behaviorally')


if __name__ == '__main__':
    main()
