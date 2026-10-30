#!/usr/bin/env python3
"""Execute real state enqueue and detach against concurrent SRCU/work peers."""
import argparse
import os
from pathlib import Path
import re
import runpy
import shlex
import subprocess


def body(path):
    return re.sub(r'^#include [^\n]+\n', '', path.read_text(), flags=re.M)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('source', type=Path)
    parser.add_argument('--workdir', type=Path, required=True)
    parser.add_argument('--sanitize', action='store_true')
    args = parser.parse_args()
    directory = Path(__file__).resolve().parent
    extract = runpy.run_path(str(directory / 'test-channels.py'))['function']
    prefix = (directory / 'runtime-lifetime.c').read_text().split('/* ACTUAL_MHI_CONSTANTS */')[0]
    prefix = prefix.replace('struct mhi_controller {',
                            'struct work_struct { int unused; };\nstruct list_head { struct list_head *next; };\nstruct mhi_controller {')
    prefix = prefix.replace('void *mhi_ctxt;', 'void *mhi_ctxt;\n\tspinlock_t transition_lock;\n\tstruct list_head transition_list;\n\tvoid *hiprio_wq;\n\tstruct work_struct st_worker;')
    root = args.source / 'drivers/bus/mhi/host'
    fixture = prefix + (directory / 'state-queue.c').read_text()
    for marker, path in [('POLICY_HEADER', args.source / 'include/linux/mhi-recovery.h'),
                         ('RUNTIME_HEADER', root / 'recovery-internal.h')]:
        fixture = fixture.replace(f'/* ACTUAL_{marker} */', body(path))
    internal = (root / 'internal.h').read_text()
    declarations = []
    for name in ['enum dev_st_transition', 'struct state_transition']:
        match = re.search(re.escape(name) + r' \{.*?\n\};', internal, re.S)
        if not match:
            raise ValueError(f'missing production declaration: {name}')
        declarations.append(match.group())
    api = re.search(r'^int mhi_queue_state_transition\([^;]+;', internal, re.M)
    if not api:
        raise ValueError('missing production enqueue declaration')
    fixture = fixture.replace('/* ACTUAL_QUEUE_TYPES */', '\n'.join(declarations) + '\n' + api.group())
    runtime = (root / 'recovery-runtime.c').read_text()
    fixture = fixture.replace('/* ACTUAL_OPERATIONS */', '\n'.join(extract(runtime, name) for name in
        ['mhi_recovery_operation_get', 'mhi_recovery_operation_put', 'mhi_recovery_detach', 'mhi_recovery_blocked']))
    fixture = fixture.replace('/* ACTUAL_ENQUEUE */', extract((root / 'pm.c').read_text(), 'mhi_queue_state_transition'))
    args.workdir.mkdir(parents=True, exist_ok=True)
    generated = args.workdir / 'state-queue.c'
    generated.write_text(fixture)
    binary = args.workdir / 'state-queue'
    command = shlex.split(os.environ.get('HOST_CC', 'cc')) + [
        '-std=gnu11', '-pthread', '-g', '-Wall', '-Wextra', '-Werror',
        '-Wno-unused-parameter', '-Wno-unused-function', '-Wno-unused-variable',
        '-o', str(binary), str(generated)]
    if args.sanitize:
        command += ['-fsanitize=address,undefined', '-fno-sanitize-recover=all',
                    '-fno-omit-frame-pointer', '-fno-pie', '-no-pie']
    subprocess.run(command, check=True)
    env = dict(os.environ, ASAN_OPTIONS='detect_leaks=1:abort_on_error=1',
               UBSAN_OPTIONS='halt_on_error=1:print_stacktrace=1')
    cases = ['live', 'legacy', 'blocked', 'detached', 'allocation-fails',
             'close-during-allocation', 'held-enqueue']
    for case in cases:
        run = subprocess.run([str(binary), case], env=env, capture_output=True, text=True, timeout=10)
        if run.returncode:
            raise SystemExit(f'{case}: exit {run.returncode}\n{run.stdout}{run.stderr}')
    print(f'PASS: {len(cases)} actual-C concurrent state-queue lifetime cases')


if __name__ == '__main__':
    main()
