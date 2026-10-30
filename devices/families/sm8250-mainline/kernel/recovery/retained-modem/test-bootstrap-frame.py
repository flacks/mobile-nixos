#!/usr/bin/env python3
"""Execute actual pre-runtime bootstrap while borrowing the PCI probe lock."""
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
    pm_header = args.source / 'include/linux/pm.h'
    if pm_header.is_file():
        width = re.search(r'\bdisable_depth\s*:\s*(\d+)', pm_header.read_text())
        if not width or width[1] != '3':
            raise ValueError('runtime PM disable-depth width changed; review the frame bound')
    functions = '\n\n'.join(extract(source, name) for name in [
        'mhi_pci_recovery_frame_put', 'mhi_pci_recovery_probe_frame_get'])
    start = source.index('struct mhi_pci_recovery_frame {')
    frame = source[start:source.index('\n};', start) + 3]
    fixture = (directory / 'owner-frame.c').read_text().split('/* ACTUAL_FRAME */')[0] + (directory / 'bootstrap-frame.c').read_text()
    for marker, name in [
        ('POLICY_HEADER', 'include/linux/mhi-recovery.h'),
        ('RUNTIME_HEADER', 'drivers/bus/mhi/host/recovery-internal.h'),
    ]:
        fixture = fixture.replace(f'/* ACTUAL_{marker} */', body(args.source / name))
    fixture = fixture.replace('/* ACTUAL_FRAME */', frame)
    fixture = fixture.replace('/* ACTUAL_FUNCTIONS */', functions)
    args.workdir.mkdir(parents=True, exist_ok=True)
    generated = args.workdir / 'bootstrap-frame.c'
    generated.write_text(fixture)
    binary = args.workdir / 'bootstrap-frame'
    command = shlex.split(os.environ.get('HOST_CC', 'cc')) + [
        '-std=gnu11', '-g', '-Wall', '-Wextra', '-Werror',
        '-Wno-unused-function', '-Wno-unused-variable', '-o', str(binary), str(generated)]
    if args.sanitize:
        command += ['-fsanitize=address,undefined', '-fno-sanitize-recover=all',
                    '-fno-omit-frame-pointer', '-fno-pie', '-no-pie']
    subprocess.run(command, check=True)
    env = dict(os.environ, ASAN_OPTIONS='detect_leaks=1:abort_on_error=1',
               UBSAN_OPTIONS='halt_on_error=1:print_stacktrace=1')
    cases = ['success', 'park-pre-runtime', 'atomic-context', 'irqs-disabled',
             'registration-not-ready', 'not-private', 'not-closed', 'has-runtime',
             'has-mhi-device', 'has-saved-state', 'has-retained-votes', 'diagnostic',
             'wrong-board', 'wrong-device', 'wrong-subsystem', 'vf', 'bad-profile',
             'wrong-host', 'removed', 'wrong-rc', 'extra-endpoint', 'foreign-pci-owner',
             'foreign-driver', 'managed-dma', 'domain-null', 'domain-type', 'domain-change']
    cases += ['lock-' + name for name in ['serial', 'sleep', 'host', 'rescan', 'root']]
    cases += [state + '-' + dev for state in ['inactive', 'error', 'idle', 'pending', 'depth-full']
              for dev in ['host', 'root', 'endpoint']]
    if args.case:
        cases = [args.case]
    for case in cases:
        run = subprocess.run([str(binary), case], env=env, text=True,
                             capture_output=True, timeout=10)
        if run.returncode:
            raise SystemExit(f'{case}: exit {run.returncode}\n{run.stdout}{run.stderr}')
    print(f'PASS: {len(cases)} actual-C borrowed-endpoint bootstrap cases')


if __name__ == '__main__':
    main()
