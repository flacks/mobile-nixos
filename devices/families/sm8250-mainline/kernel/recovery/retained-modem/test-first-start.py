#!/usr/bin/env python3
"""Run initial PCI startup with actual frame, epoch and runtime admission code."""
import argparse
import os
from pathlib import Path
import runpy
import shlex
import subprocess
import sys


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('source', type=Path)
    parser.add_argument('--workdir', type=Path, required=True)
    parser.add_argument('--sanitize', action='store_true')
    args = parser.parse_args()
    directory = Path(__file__).resolve().parent
    extract = runpy.run_path(str(directory / 'test-channels.py'))['function']
    pci = (args.source / 'drivers/bus/mhi/host/pci_generic.c').read_text()
    first = extract(pci, 'mhi_pci_recovery_first_start')
    predicate = extract(pci, 'mhi_pci_recovery_first_empty')
    args.workdir.mkdir(parents=True, exist_ok=True)
    subprocess.run([sys.executable, '-B', str(directory / 'test-normal-start.py'),
                    str(args.source), '--workdir', str(args.workdir / 'restart-control')],
                   capture_output=True, text=True, check=True)
    template = (args.workdir / 'restart-control/normal-start.c').read_text()
    template = template[:template.index('/* Hardware register and ordinary allocation/start peers')]
    template = template.replace('void *mhi_ctxt, *fbc_image, *rddm_image;',
                                'void *mhi_ctxt, *fbc_image, *rddm_image, *sfr;')
    runtime = (args.source / 'drivers/bus/mhi/host/recovery-runtime.c').read_text()
    fixture = (directory / 'first-start.c').read_text()
    fixture = fixture.replace('/* ACTUAL_MHI_CONSTANTS */',
        runpy.run_path(str(directory / 'test-mhi-constants.py'))['constants'](args.source))
    for marker, names in [('OPERATION', ['mhi_recovery_operation_get', 'mhi_recovery_operation_put']),
                          ('REQUEST', ['mhi_recovery_request_generation']),
                          ('CLAIM', ['mhi_recovery_power_up_begin']),
                          ('MISSION', ['mhi_recovery_mission_ready'])]:
        fixture = fixture.replace('/* ACTUAL_' + marker + ' */',
                                  '\n'.join(extract(runtime, n) for n in names))
    fixture = fixture.replace('/* ACTUAL_LAUNCH */', extract(pci, 'mhi_pci_recovery_frame_launch'))
    fixture = fixture.replace('/* ACTUAL_FIRST_START */', predicate + '\n' + first)
    startup_helpers = '\n'.join(extract(pci, n) for n in ['mhi_pci_recovery_current_start', 'mhi_pci_recovery_record_start_failure'])
    fixture = fixture.replace('/* ACTUAL_START_FAILURE */', startup_helpers)
    generated = args.workdir / 'first-start.c'
    generated.write_text(template + fixture)
    binary = args.workdir / 'first-start'
    command = shlex.split(os.environ.get('HOST_CC', 'cc')) + [
        '-std=gnu11', '-g', '-Wall', '-Wextra', '-Werror', '-Wno-unused-function',
        '-o', str(binary), str(generated)]
    if args.sanitize:
        command += ['-fsanitize=address,undefined', '-fno-sanitize-recover=all',
                    '-fno-omit-frame-pointer', '-fno-pie', '-no-pie']
    subprocess.run(command, check=True)
    cases = ['success', 'repeat-completed', 'repeat-failed', 'disabled', 'stale-generation',
             'self-worker', 'atomic-context', 'lock-endpoint', 'unavailable', 'wrong-phase',
             'initializing', 'detached', 'not-registered', 'irqs-missing', 'irqs-on',
             'old-context', 'old-sfr', 'old-bhi', 'effect-consumed', 'powerup-consumed',
             'blocked', 'requested', 'owner-refuses', 'prior-pm-disable',
             'master-already-on', 'config-read-fails', 'config-all-ones',
             'pbl-refuses', 'late-request', 'prepare-fails', 'master-grant-ignored',
             'master-readback-fails', 'master-readback-ones', 'async-fails',
             'early-failure', 'early-ready', 'late-context', 'late-powerup', 'late-core-loss']
    env = dict(os.environ, ASAN_OPTIONS='detect_leaks=1:abort_on_error=1',
               UBSAN_OPTIONS='halt_on_error=1:print_stacktrace=1')
    for case in cases:
        result = subprocess.run([str(binary), case], env=env, timeout=10,
                                text=True, capture_output=True)
        if result.returncode:
            raise SystemExit(f'{case}: exit {result.returncode}\n{result.stdout}{result.stderr}')
    print(f'PASS: {len(cases)} actual-C initial PCI startup cases')


if __name__ == '__main__':
    main()
