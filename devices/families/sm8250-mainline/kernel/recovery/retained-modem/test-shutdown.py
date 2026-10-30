#!/usr/bin/env python3
"""Compose real shutdown/error callers and per-handler IRQ lifecycle."""
import argparse
import os
from pathlib import Path
import runpy
import shlex
import subprocess


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('source', type=Path)
    parser.add_argument('--workdir', type=Path, required=True)
    parser.add_argument('--sanitize', action='store_true')
    parser.add_argument('--case', nargs=2)
    args = parser.parse_args()
    directory = Path(__file__).resolve().parent
    function = runpy.run_path(str(directory / 'test-channels.py'))['function']
    functions = []
    for file, names in [('recovery-runtime.c', ['mhi_recovery_operation_get', 'mhi_recovery_operation_put']),
                        ('recovery-irq.c', ['mhi_recovery_irq_enable', 'mhi_recovery_irq_quiesce_locked', 'mhi_recovery_irq_quiesce']),
                        ('pm.c', ['mhi_pm_disable_transition', '__mhi_power_down',
                                  'mhi_power_down', 'mhi_sync_power_up'])]:
        source = (args.source / 'drivers/bus/mhi/host' / file).read_text()
        functions.extend(function(source, name) for name in names)
    fixture = (directory / 'shutdown-lifecycle.c').read_text()
    fixture = runpy.run_path(str(directory / 'test-irq-support.py'))['irq_fixture'](fixture, args.source)
    args.workdir.mkdir(parents=True, exist_ok=True)
    generated = args.workdir / 'shutdown.c'
    generated.write_text(fixture.replace('/* ACTUAL_FUNCTIONS */', '\n\n'.join(functions)))
    binary = args.workdir / 'shutdown'
    command = shlex.split(os.environ.get('HOST_CC', 'cc')) + [
        '-std=gnu11', '-g', '-Wall', '-Wextra', '-Werror',
        '-Wno-unused-parameter', '-Wno-unused-function', '-Wno-sign-compare',
        '-o', str(binary), str(generated)]
    if args.sanitize:
        command += ['-fsanitize=address,undefined', '-fno-sanitize-recover=all',
                    '-fno-omit-frame-pointer', '-fno-pie', '-no-pie']
    subprocess.run(command, check=True)
    env = dict(os.environ, ASAN_OPTIONS='detect_leaks=1:abort_on_error=1',
               UBSAN_OPTIONS='halt_on_error=1:print_stacktrace=1')
    cases = [args.case] if args.case else [(action, layout)
        for action in ['startup-timeout', 'power-down', 'worker-disable', 'repeated']
        for layout in ['shared', 'distinct']]
    for case in cases:
        subprocess.run([str(binary), *case], env=env, check=True, timeout=10)
    print(f'PASS: {len(cases)} actual-C composed shutdown/IRQ owner cases')


if __name__ == '__main__':
    main()
