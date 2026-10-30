#!/usr/bin/env python3
"""Execute the old-worker/child/SRCU join after a generation's DMA fence."""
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
    for file, names in [
        ('recovery-runtime.c', ['mhi_recovery_blocked', 'mhi_recovery_child_retired',
                                'mhi_recovery_unretired_child',
                                'mhi_recovery_synchronize_users']),
        ('main.c', ['mhi_destroy_device']),
        ('init.c', ['mhi_recovery_drain_old_users']),
    ]:
        source = (args.source / 'drivers/bus/mhi/host' / file).read_text()
        functions.extend(function(source, name) for name in names)
    fixture = (directory / 'old-user-drain.c').read_text()
    for marker, name in [
        ('POLICY_HEADER', 'include/linux/mhi-recovery.h'),
        ('RUNTIME_HEADER', 'drivers/bus/mhi/host/recovery-internal.h'),
        ('POLICY', 'drivers/bus/mhi/host/recovery.c'),
    ]:
        fixture = fixture.replace(f'/* ACTUAL_{marker} */', body(args.source / name))
    fixture = fixture.replace('/* ACTUAL_FUNCTIONS */', '\n\n'.join(functions))
    args.workdir.mkdir(parents=True, exist_ok=True)
    generated = args.workdir / 'drain.c'
    generated.write_text(fixture)
    binary = args.workdir / 'drain'
    command = shlex.split(os.environ.get('HOST_CC', 'cc')) + [
        '-std=gnu11', '-g', '-Wall', '-Wextra', '-Werror', '-Wno-unused-parameter',
        '-o', str(binary), str(generated)]
    if args.sanitize:
        command += ['-fsanitize=address,undefined', '-fno-sanitize-recover=all',
                    '-fno-omit-frame-pointer', '-fno-pie', '-no-pie']
    subprocess.run(command, check=True)
    env = dict(os.environ, ASAN_OPTIONS='detect_leaks=1:abort_on_error=1',
               UBSAN_OPTIONS='halt_on_error=1:print_stacktrace=1')
    cases = ['disabled', 'before-fence', 'stale-generation', 'wrong-domain',
             'irqs-active', 'self-worker', 'pending-transition', 'worker-busy',
             'child-error', 'live-child', 'outstanding-wake', 'parent-wake',
             'pending-packets', 'bhi-inflight', 'late-domain-change', 'qualified', 'duplicate']
    for case in cases:
        result = subprocess.run([str(binary), case], env=env, timeout=10,
                                text=True, capture_output=True)
        if result.returncode:
            raise SystemExit(f'{case}: exit {result.returncode}\n{result.stdout}{result.stderr}')
    print(f'PASS: {len(cases)} actual-C old-worker/child/SRCU drain cases')


if __name__ == '__main__':
    main()
