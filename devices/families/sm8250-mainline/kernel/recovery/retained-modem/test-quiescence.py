#!/usr/bin/env python3
"""Execute actual MMIO/IRQ quiescence without joining unfenced cleanup."""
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
    function = runpy.run_path(str(directory / 'test-channels.py'))['function']
    functions = []
    for file, names in [('recovery-runtime.c', ['mhi_recovery_operation_get', 'mhi_recovery_operation_put']),
                        ('recovery-irq.c', ['mhi_recovery_irq_enable', 'mhi_recovery_irq_quiesce_locked', 'mhi_recovery_irq_quiesce']),
                        ('pci_generic.c', ['mhi_pci_recovery_quiesce'])]:
        source = (args.source / 'drivers/bus/mhi/host' / file).read_text()
        functions.extend(function(source, name) for name in names)
    fixture = (directory / 'quiescence.c').read_text()
    fixture = runpy.run_path(str(directory / 'test-irq-support.py'))['irq_fixture'](fixture, args.source)
    fixture = fixture.replace('/* ACTUAL_POLICY_HEADER */', body(args.source / 'include/linux/mhi-recovery.h'))
    fixture = fixture.replace('/* ACTUAL_POLICY */', body(args.source / 'drivers/bus/mhi/host/recovery.c'))
    fixture = fixture.replace('/* ACTUAL_FUNCTIONS */', '\n\n'.join(functions))
    args.workdir.mkdir(parents=True, exist_ok=True)
    generated = args.workdir / 'quiescence.c'
    generated.write_text(fixture)
    binary = args.workdir / 'quiescence'
    command = shlex.split(os.environ.get('HOST_CC', 'cc')) + [
        '-std=gnu11', '-g', '-Wall', '-Wextra', '-Werror', '-o', str(binary), str(generated)]
    if args.sanitize:
        command += ['-fsanitize=address,undefined', '-fno-sanitize-recover=all',
                    '-fno-omit-frame-pointer', '-fno-pie', '-no-pie']
    subprocess.run(command, check=True)
    env = dict(os.environ, ASAN_OPTIONS='detect_leaks=1:abort_on_error=1',
               UBSAN_OPTIONS='halt_on_error=1:print_stacktrace=1')
    cases = ['distinct', 'shared', 'repeat-before-effect', 'not-admitted',
             'domain-changed', 'unsupported-fbc', 'generic-loader']
    for case in cases:
        subprocess.run([str(binary), case], env=env, check=True, timeout=10)
    print(f'PASS: {len(cases)} actual-C device-facing quiescence cases')


if __name__ == '__main__':
    main()
