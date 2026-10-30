#!/usr/bin/env python3
"""Run real preparation/destruction/MMIO owners and primary SFR DMA bodies."""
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
    root = args.source / 'drivers/bus/mhi/host'
    fixture = (directory / 'dma-transactions.c').read_text()
    for marker, path in [('POLICY_HEADER', args.source / 'include/linux/mhi-recovery.h'),
                         ('RUNTIME_HEADER', root / 'recovery-internal.h')]:
        fixture = fixture.replace(f'/* ACTUAL_{marker} */', body(path))
    internal = (root / 'internal.h').read_text()
    sfr_type = re.search(r'struct mhi_sfr \{.*?\n\};', internal, re.S)
    sfr_size = re.search(r'^#define MHI_SFR_LEN\s+[^\n]+', internal, re.M)
    if not sfr_type or not sfr_size:
        raise ValueError('missing production SFR shape')
    fixture = fixture.replace('/* ACTUAL_SFR_TYPE */', sfr_size.group() + '\n' + sfr_type.group())
    reference = (directory / 'sfr-reference.c').read_text()
    if (root / 'sfr.c').exists():
        primary = (root / 'sfr.c').read_text()
        for name in ['mhi_sfr_prepare', 'mhi_sfr_configure', 'mhi_sfr_free']:
            if extract(primary, name) != extract(reference, name):
                raise ValueError(f'production SFR reference changed: {name}')
        reference = primary
    fixture = fixture.replace('/* ACTUAL_SFR */', re.sub(r'^#include [^\n]+\n', '', reference, flags=re.M))
    runtime = (root / 'recovery-runtime.c').read_text()
    fixture = fixture.replace('/* ACTUAL_OPERATIONS */', '\n'.join(extract(runtime, name) for name in
        ['mhi_recovery_operation_get', 'mhi_recovery_operation_put', 'mhi_recovery_blocked']))
    source = (root / 'init.c').read_text()
    fixture = fixture.replace('/* ACTUAL_PREPARE */', extract(source, 'mhi_prepare_for_power_up'))
    fixture = fixture.replace('/* ACTUAL_DESTROY */', '\n'.join(extract(source, name) for name in
        ['mhi_recovery_orphaned_contexts', '__mhi_unprepare_after_power_down']))
    source = (root / 'pci_generic.c').read_text()
    fixture = fixture.replace('/* ACTUAL_MMIO */', '\n'.join(extract(source, name) for name in
        ['mhi_pci_read_reg', 'mhi_pci_write_reg']))
    args.workdir.mkdir(parents=True, exist_ok=True)
    generated = args.workdir / 'dma-transactions.c'
    generated.write_text(fixture)
    binary = args.workdir / 'dma-transactions'
    command = shlex.split(os.environ.get('HOST_CC', 'cc')) + [
        '-std=gnu11', '-g', '-Wall', '-Wextra', '-Werror', '-o', str(binary), str(generated)]
    if args.sanitize:
        command += ['-fsanitize=address,undefined', '-fno-sanitize-recover=all',
                    '-fno-omit-frame-pointer', '-fno-pie', '-no-pie']
    subprocess.run(command, check=True)
    cases = ['prepare', 'legacy-prepare', 'detached-prepare', 'blocked-prepare',
             'existing-context', 'diagnostic', 'ctx-allocation-fails', 'sfr-allocation-fails',
             'bad-offset', 'read-error', 'detach-on-read', 'unsupported-fbc',
             'unsupported-rddm', 'unsupported-seg', 'destroy', 'detached-destroy',
             'read', 'write', 'legacy-read', 'legacy-write', 'blocked-read',
             'blocked-write', 'detached-read', 'detached-write', 'owned-read',
             'owned-write', 'close-in-mmio', 'empty-destroy', 'orphan-sfr-destroy',
             'orphan-fbc-destroy', 'orphan-rddm-destroy', 'orphan-bhi-destroy',
             'orphan-inflight-destroy']
    env = dict(os.environ, ASAN_OPTIONS='detect_leaks=1:abort_on_error=1',
               UBSAN_OPTIONS='halt_on_error=1:print_stacktrace=1')
    for case in cases:
        run = subprocess.run([str(binary), case], env=env, capture_output=True, text=True, timeout=10)
        if run.returncode:
            raise SystemExit(f'{case}: exit {run.returncode}\n{run.stdout}{run.stderr}')
    print(f'PASS: {len(cases)} actual-C DMA transaction/MMIO and primary SFR cases')


if __name__ == '__main__':
    main()
