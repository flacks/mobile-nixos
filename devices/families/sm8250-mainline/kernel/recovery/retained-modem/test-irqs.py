#!/usr/bin/env python3
"""Execute actual per-handler enable/quiesce accounting, including shared IRQs."""
import argparse
import os
from pathlib import Path
import runpy
import subprocess
import shlex


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('source', type=Path)
    parser.add_argument('--workdir', type=Path, required=True)
    parser.add_argument('--sanitize', action='store_true')
    args = parser.parse_args()
    function = runpy.run_path(str(Path(__file__).with_name('test-channels.py')))['function']
    source = (args.source / 'drivers/bus/mhi/host/recovery-irq.c').read_text()
    functions = '\n\n'.join(function(source, name) for name in [
        'mhi_recovery_irq_enable', 'mhi_recovery_irq_quiesce_locked', 'mhi_recovery_irq_quiesce'])
    runtime = (args.source / 'drivers/bus/mhi/host/recovery-runtime.c').read_text()
    functions = '\n\n'.join(function(runtime, name) for name in
        ['mhi_recovery_operation_get', 'mhi_recovery_operation_put']) + '\n\n' + functions
    fixture = Path(__file__).with_name('irq-lifecycle.c').read_text()
    fixture = runpy.run_path(str(Path(__file__).with_name('test-irq-support.py')))['irq_fixture'](fixture, args.source)
    args.workdir.mkdir(parents=True, exist_ok=True)
    generated = args.workdir / 'irqs.c'
    generated.write_text(fixture.replace('/* ACTUAL_FUNCTIONS */', functions))
    binary = args.workdir / 'irqs'
    command = shlex.split(os.environ.get('HOST_CC', os.environ.get('CC', 'cc'))) + ['-std=gnu11', '-g', '-Wall', '-Wextra',
               '-Werror', '-o', str(binary), str(generated)]
    if args.sanitize:
        command[1:1] = ['-fsanitize=address,undefined', '-fno-omit-frame-pointer',
                        '-fno-pie', '-no-pie']
    subprocess.run(command, check=True)
    env = dict(os.environ, ASAN_OPTIONS='detect_leaks=1:abort_on_error=1',
               UBSAN_OPTIONS='halt_on_error=1:print_stacktrace=1')
    cases = ['distinct', 'shared', 'offload', 'three-cycles', 'double-enable',
             'quiesce-before-start', 'blocked-start']
    for case in cases:
        subprocess.run([str(binary), case], env=env, check=True, timeout=10)
    print(f'PASS: {len(cases)} actual-C IRQ lifecycle cases')


if __name__ == '__main__':
    main()
