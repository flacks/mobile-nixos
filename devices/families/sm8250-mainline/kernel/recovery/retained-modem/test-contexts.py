#!/usr/bin/env python3
"""Execute actual qualified shared-context destruction and generation receipt."""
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
    for file, names in [('recovery-runtime.c', ['mhi_recovery_operation_get', 'mhi_recovery_operation_put', 'mhi_recovery_mark_retired']),
                        ('init.c', ['mhi_recovery_orphaned_contexts', '__mhi_unprepare_after_power_down',
                                    'mhi_unprepare_after_power_down',
                                    'mhi_recovery_retire_contexts'])]:
        source = (args.source / 'drivers/bus/mhi/host' / file).read_text()
        functions.extend(function(source, name) for name in names)
    fixture = (directory / 'context-retirement.c').read_text()
    fixture = fixture.replace('/* ACTUAL_POLICY_HEADER */', body(args.source / 'include/linux/mhi-recovery.h'))
    fixture = fixture.replace('/* ACTUAL_RUNTIME_HEADER */', body(args.source / 'drivers/bus/mhi/host/recovery-internal.h'))
    fixture = fixture.replace('/* ACTUAL_POLICY */', body(args.source / 'drivers/bus/mhi/host/recovery.c'))
    fixture = fixture.replace('/* ACTUAL_FUNCTIONS */', '\n\n'.join(functions))
    args.workdir.mkdir(parents=True, exist_ok=True)
    generated = args.workdir / 'contexts.c'
    generated.write_text(fixture)
    binary = args.workdir / 'contexts'
    command = shlex.split(os.environ.get('HOST_CC', 'cc')) + [
        '-std=gnu11', '-g', '-Wall', '-Wextra', '-Werror', '-o', str(binary), str(generated)]
    if args.sanitize:
        command += ['-fsanitize=address,undefined', '-fno-sanitize-recover=all',
                    '-fno-omit-frame-pointer', '-fno-pie', '-no-pie']
    subprocess.run(command, check=True)
    env = dict(os.environ, ASAN_OPTIONS='detect_leaks=1:abort_on_error=1',
               UBSAN_OPTIONS='halt_on_error=1:print_stacktrace=1')
    cases = ['legacy', 'public-owner-only', 'before-fence', 'buffer-fence-only',
             'irqs-active', 'unjoined-readers', 'wrong-domain', 'stale-generation',
              'qualified', 'duplicate', 'bhi-refuses', 'unjoined-worker', 'detached', 'late-detach',
              'empty-qualified', 'empty-duplicate', 'empty-before-fence',
              'orphan-sfr', 'orphan-fbc', 'orphan-rddm', 'orphan-bhi', 'orphan-inflight']
    for case in cases:
        subprocess.run([str(binary), case], env=env, check=True, timeout=10)
    print(f'PASS: {len(cases)} actual-C shared-context retirement cases')


if __name__ == '__main__':
    main()
