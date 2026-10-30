#!/usr/bin/env python3
"""Execute actual topology/PM ownership acquisition, retention and adoption."""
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
    parser.add_argument('--case')
    args = parser.parse_args()
    directory = Path(__file__).resolve().parent
    extract = runpy.run_path(str(directory / 'test-channels.py'))['function']
    source = (args.source / 'drivers/bus/mhi/host/pci_generic.c').read_text()
    functions = '\n\n'.join(extract(source, name) for name in [
        'mhi_pci_recovery_frame_put', 'mhi_pci_recovery_frame_get'])
    start = source.index('struct mhi_pci_recovery_frame {')
    frame = source[start:source.index('\n};', start) + 3]
    fixture = (directory / 'owner-frame.c').read_text()
    for marker, name in [
        ('POLICY_HEADER', 'include/linux/mhi-recovery.h'),
        ('RUNTIME_HEADER', 'drivers/bus/mhi/host/recovery-internal.h'),
    ]:
        fixture = fixture.replace(f'/* ACTUAL_{marker} */', body(args.source / name))
    fixture = fixture.replace('/* ACTUAL_FRAME */', frame)
    fixture = fixture.replace('/* ACTUAL_FUNCTIONS */', functions)
    args.workdir.mkdir(parents=True, exist_ok=True)
    generated = args.workdir / 'owner-frame.c'
    generated.write_text(fixture)
    binary = args.workdir / 'owner-frame'
    command = shlex.split(os.environ.get('HOST_CC', 'cc')) + [
        '-std=gnu11', '-g', '-Wall', '-Wextra', '-Werror',
        '-o', str(binary), str(generated)]
    if args.sanitize:
        command += ['-fsanitize=address,undefined', '-fno-sanitize-recover=all',
                    '-fno-omit-frame-pointer', '-fno-pie', '-no-pie']
    subprocess.run(command, check=True)
    env = dict(os.environ, ASAN_OPTIONS='detect_leaks=1:abort_on_error=1',
               UBSAN_OPTIONS='halt_on_error=1:print_stacktrace=1')
    cases = ['success', 'duplicate-release', 'atomic-context', 'irqs-disabled', 'disabled', 'detached', 'late-detach', 'diagnostic', 'wrong-board', 'wrong-device',
             'wrong-subsystem', 'vf', 'bad-profile', 'missing-baseline',
             'wrong-host', 'removed', 'wrong-rc', 'extra-endpoint',
             'foreign-pci-owner', 'foreign-driver', 'managed-dma',
             'domain-null', 'domain-type', 'domain-change', 'stale-context']
    cases += ['lock-' + name for name in ['serial', 'sleep', 'host', 'rescan', 'root', 'endpoint']]
    cases += [state + '-' + dev for state in ['inactive', 'error', 'idle', 'pending']
              for dev in ['host', 'root', 'endpoint']]
    cases += ['retain', 'duplicate-retain', 'forced-retain', 'adopt-context', 'adopt-domain',
              'adopt-device', 'adopt-inactive', 'partial-retained-record']
    if args.case:
        cases = [args.case]
    for case in cases:
        run = subprocess.run([str(binary), case], env=env, text=True,
                             capture_output=True, timeout=10)
        if run.returncode:
            raise SystemExit(f'{case}: exit {run.returncode}\n{run.stdout}{run.stderr}')
    print(f'PASS: {len(cases)} actual-C topology/PM owner-frame cases')


if __name__ == '__main__':
    main()
