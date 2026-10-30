#!/usr/bin/env python3
"""Run actual PCI error/reset callbacks against their generation owner."""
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
    fixture = (directory / 'pci-errors.c').read_text()
    for marker, path in [('POLICY_HEADER', 'include/linux/mhi-recovery.h'),
                         ('RUNTIME_HEADER', 'drivers/bus/mhi/host/recovery-internal.h')]:
        fixture = fixture.replace(f'/* ACTUAL_{marker} */', body(args.source / path))
    runtime = (args.source / 'drivers/bus/mhi/host/recovery-runtime.c').read_text()
    source = (args.source / 'drivers/bus/mhi/host/pci_generic.c').read_text()
    fixture = fixture.replace('/* ACTUAL_REQUEST */', '\n'.join(extract(runtime, name) for name in
        ['mhi_recovery_context_generation', 'mhi_recovery_request_generation', 'mhi_recovery_request']))
    fixture = fixture.replace('/* ACTUAL_CALLBACKS */', '\n'.join(extract(source, name) for name in
        ['mhi_pci_error_detected', 'mhi_pci_slot_reset', 'mhi_pci_reset_prepare', 'mhi_pci_reset_done']))
    fixture=fixture.replace('/* ACTUAL_OPERATION */','\n'.join(extract(runtime,n) for n in ['mhi_recovery_operation_get','mhi_recovery_operation_put']))
    args.workdir.mkdir(parents=True, exist_ok=True)
    generated=args.workdir/'pci-errors.c'; generated.write_text(fixture)
    binary=args.workdir/'pci-errors'
    command=shlex.split(os.environ.get('HOST_CC','cc'))+[
        '-std=gnu11','-g','-Wall','-Wextra','-Werror','-o',str(binary),str(generated)]
    if args.sanitize:
        command+=['-fsanitize=address,undefined','-fno-sanitize-recover=all',
                  '-fno-omit-frame-pointer','-fno-pie','-no-pie']
    subprocess.run(command,check=True)
    env=dict(os.environ,ASAN_OPTIONS='detect_leaks=1:abort_on_error=1',
             UBSAN_OPTIONS='halt_on_error=1:print_stacktrace=1')
    cases=['aer','aer-permanent','slot','prepare','done','aer-owned','repeat-aer',
           'retired-request','legacy-aer','legacy-slot','legacy-prepare','legacy-done']
    for case in cases:
        run=subprocess.run([str(binary),case],capture_output=True,text=True,timeout=10,env=env)
        if run.returncode:raise SystemExit(f'{case}: exit {run.returncode}\n{run.stdout}{run.stderr}')
    print(f'PASS: {len(cases)} actual-C PCI error/reset ownership cases')


if __name__=='__main__':main()
