#!/usr/bin/env python3
"""Run the complete actual Mission transition and generation-ready boundary."""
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
    runtime = (args.source / 'drivers/bus/mhi/host/recovery-runtime.c').read_text()
    fixture = (directory / 'mission-ready.c').read_text()
    constants = runpy.run_path(str(directory / 'test-mhi-constants.py'))['constants']
    fixture = fixture.replace('/* ACTUAL_MHI_CONSTANTS */', constants(args.source))
    for marker, path in [('POLICY_HEADER', 'include/linux/mhi-recovery.h'),
                         ('RUNTIME_HEADER', 'drivers/bus/mhi/host/recovery-internal.h'),
                         ('POLICY', 'drivers/bus/mhi/host/recovery.c')]:
        fixture = fixture.replace(f'/* ACTUAL_{marker} */', body(args.source / path))
    fixture = fixture.replace('/* ACTUAL_RUNTIME */', '\n'.join(extract(runtime, name)
        for name in ['mhi_recovery_context_generation', 'mhi_recovery_request_generation',
                     'mhi_recovery_mission_ready']))
    fixture = fixture.replace('/* ACTUAL_MISSION */', extract(
        (args.source / 'drivers/bus/mhi/host/pm.c').read_text(), 'mhi_pm_mission_mode_transition'))
    fixture=fixture.replace('/* ACTUAL_OPERATION */','\n'.join(extract(runtime,n) for n in ['mhi_recovery_operation_get','mhi_recovery_operation_put']))
    args.workdir.mkdir(parents=True, exist_ok=True)
    generated = args.workdir / 'mission-ready.c'; generated.write_text(fixture)
    binary = args.workdir / 'mission-ready'
    command = shlex.split(os.environ.get('HOST_CC', 'cc')) + [
        '-std=gnu11', '-g', '-Wall', '-Wextra', '-Werror',
        '-Wno-sign-compare',  # The unchanged upstream Mission loops use signed indices.
        '-o', str(binary), str(generated)]
    if args.sanitize:
        command += ['-fsanitize=address,undefined', '-fno-sanitize-recover=all',
                    '-fno-omit-frame-pointer', '-fno-pie', '-no-pie']
    subprocess.run(command, check=True)
    env = dict(os.environ, ASAN_OPTIONS='detect_leaks=1:abort_on_error=1',
               UBSAN_OPTIONS='halt_on_error=1:print_stacktrace=1')
    cases = ['success', 'duplicate', 'generic', 'bad-hardware-ee', 'initial-pm-error',
             'wake-fails', 'chdb-read-fails', 'erdb-read-fails', 'chdb-outside',
             'erdb-outside', 'client-late-error', 'client-late-block', 'client-late-generation']
    for case in cases:
        run = subprocess.run([str(binary), case], env=env, text=True,
                             capture_output=True, timeout=10)
        if run.returncode:
            raise SystemExit(f'{case}: exit {run.returncode}\n{run.stdout}{run.stderr}')
    print(f'PASS: {len(cases)} actual-C full Mission transition cases')


if __name__ == '__main__':
    main()
