#!/usr/bin/env python3
"""Execute actual recovery policy/runtime C with concurrent SRCU/wait peers."""
import argparse
import os
from pathlib import Path
import re
import runpy
import subprocess
import shlex


def body(path):
    return re.sub(r'^#include [^\n]+\n', '', path.read_text(), flags=re.M)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('source', type=Path)
    parser.add_argument('--workdir', type=Path, required=True)
    parser.add_argument('--sanitize', action='store_true')
    parser.add_argument('--case')
    args = parser.parse_args()
    source = args.source
    fixture = Path(__file__).with_name('runtime-lifetime.c').read_text()
    constants = runpy.run_path(str(Path(__file__).with_name('test-mhi-constants.py')))['constants']
    fixture = fixture.replace('/* ACTUAL_MHI_CONSTANTS */', constants(source))
    for marker, name in [
        ('POLICY_HEADER', 'include/linux/mhi-recovery.h'),
        ('RUNTIME_HEADER', 'drivers/bus/mhi/host/recovery-internal.h'),
        ('POLICY', 'drivers/bus/mhi/host/recovery.c'),
        ('RUNTIME', 'drivers/bus/mhi/host/recovery-runtime.c'),
    ]:
        fixture = fixture.replace(f'/* ACTUAL_{marker} */', body(source / name))
    args.workdir.mkdir(parents=True, exist_ok=True)
    generated = args.workdir / 'runtime.c'
    generated.write_text(fixture)
    binary = args.workdir / 'runtime'
    command = shlex.split(os.environ.get('HOST_CC', os.environ.get('CC', 'cc'))) + ['-std=gnu11', '-pthread', '-g',
               '-Wall', '-Wextra', '-Werror', '-Wno-unused-parameter',
               '-o', str(binary), str(generated)]
    if args.sanitize:
        command[1:1] = ['-fsanitize=address,undefined', '-fno-omit-frame-pointer',
                        '-fno-pie', '-no-pie']
    subprocess.run(command, check=True)
    env = dict(os.environ, ASAN_OPTIONS='detect_leaks=1:abort_on_error=1',
               UBSAN_OPTIONS='halt_on_error=1:print_stacktrace=1')
    cases = [args.case] if args.case else ['legacy', 'unpublished-runtime', 'active-reader',
        'blocked-new-use', 'blocked-cleanup', 'retired-child', 'stale-child',
        'fence-wait', 'bad-witness', 'failed-fence-retained', 'reader-drain',
        'next-generation', 'early-reopen', 'live-child-refusal',
        'retirement-not-fence', 'completed-buffer-fence', 'premature-retire', 'stale-request', 'worker-not-joined',
        'start-without-worker-receipt', 'first-srcu-fails', 'second-srcu-fails',
        'operation-reader', 'blocked-operation', 'detach-operation', 'detach-notification',
        'detached-users', 'detached-next', 'detached-start', 'detached-mission',
        *['initial-' + name for name in ['success', 'duplicate', 'no-core', 'no-irqs',
            'no-root', 'enabled', 'context', 'sfr', 'fbc', 'rddm', 'bhi', 'inflight',
            'requested', 'draining', 'generation', 'phase', 'endpoint', 'domain', 'detached']]]
    for case in cases:
        subprocess.run([str(binary), case], env=env, timeout=10, check=True)
    print(f'PASS: {len(cases)} actual-C concurrent runtime lifetime cases')


if __name__ == '__main__':
    main()
